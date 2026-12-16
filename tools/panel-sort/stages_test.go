//go:build windows && amd64

package main

import (
	"crypto/sha256"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

// Drive the real folder job through the application's post boundary. No
// change to the renderer, the sort worker, or either side of persistence.
func TestPanelSortBoundary(t *testing.T) {
	for _, n := range []int{2, 128} {
		for _, desc := range []bool{true, false} {
			for _, stage := range []string{"control", "pending", "published", "drawn", "settled"} {
				t.Run(fmt.Sprintf("n%d/descending=%t/%s", n, desc, stage), func(t *testing.T) {
					runPanelBoundary(t, n, desc, stage)
				})
			}
		}
	}
}

type panelView84 struct {
	top      string
	next     string
	selected string
	height   float32
	count    int
	digest   [32]byte
}

func readPanelView84(t *testing.T, v *ui.Tester, b *filePanel, label string) panelView84 {
	t.Helper()
	var r panelView84
	var items []ui.AccessInfo
	for _, x := range v.AccessAll() {
		if x.Role != ui.RoleListItem || !strings.HasPrefix(x.Name, "ファイル ") {
			continue
		}
		x.Name = strings.TrimPrefix(x.Name, "ファイル ")
		if x.Selected {
			if r.selected != "" {
				t.Fatalf("unexpected batch selection %q and %q", r.selected, x.Name)
			}
			r.selected = x.Name
		}
		if !x.Offscreen && x.Bounds.H > 0 {
			items = append(items, x)
		}
	}
	slices.SortFunc(items, func(a, c ui.AccessInfo) int {
		if a.Bounds.Y < c.Bounds.Y {
			return -1
		}
		if a.Bounds.Y > c.Bounds.Y {
			return 1
		}
		return 0
	})
	if len(items) < 2 {
		t.Fatalf("%s: too few items (%d)", label, len(items))
	}
	r.top, r.next, r.height, r.count = items[0].Name, items[1].Name, items[0].Bounds.H, len(items)
	r.digest = sha256.Sum256(v.Image().Pix)
	t.Logf("%s top=%s next=%s firstHeight=%.1f visible=%d selected=%q modelChoice=%q modelFirst=%s pending=%t sortIndicator=%t pixels=%x",
		label, r.top, r.next, r.height, r.count, r.selected, slices.Collect(b.list.selected.All()), b.rows[0].name, b.pending != nil, v.HasText("並べ替え中"), r.digest[:8])
	return r
}

func runPanelBoundary(t *testing.T, n int, desc bool, stage string) {
	dir, base := t.TempDir(), t.TempDir()
	for i := range n {
		name := fmt.Sprintf("%03d.mp4", i)
		if n == 2 {
			name = []string{"合成 動画.comments.json", "合成 動画.mp4"}[i]
		}
		if err := os.WriteFile(filepath.Join(dir, name), make([]byte, i+1), 0600); err != nil {
			t.Fatal(err)
		}
	}
	rows, err := readFolder(t.Context(), dir, openLocalFolder)
	if err != nil {
		t.Fatal(err)
	}
	(folderOrder{descending: desc}).sort(rows)
	ids := map[string]string{}
	for _, r := range rows {
		ids[r.name] = panelItemID(r)
		if ids[r.name] == "" {
			t.Fatal("NTFS IDs required")
		}
	}
	var seed = panelState{Version: 1, Visible: true, Width: 260, Descending: desc, folderPlace: folderPlace{Folder: dir}}
	item := func(i int) panelItem { return panelItem{Name: rows[i].name, ID: ids[rows[i].name]} }
	if n == 2 {
		seed.Top = item(0)
	} else {
		seed.Top, seed.Selected = item(43), item(47)
	}
	a, _ := panelSession(t, base)
	if err := a.panel.memory.save(seed); err != nil {
		t.Fatal(err)
	}
	closePanelSession(t, a)
	open := func() (*application, *ui.Tester, <-chan func()) {
		a, q := panelSession(t, base)
		v := ui.NewTester(a.draw, 1060, 720)
		a.showPanelFolder()
		waitFor(t, q)()
		v.Frame()
		return a, v, q
	}
	a, v, q := open()
	b := &a.panel
	before := readPanelView84(t, v, b, "before")
	if before.top != seed.Top.Name || before.selected != seed.Selected.Name {
		t.Fatalf("invalid fixture %+v", before)
	}
	checkSelection := func(b *filePanel) {
		t.Helper()
		l := b.list
		if n == 2 {
			if l.selected.Len() != 0 {
				t.Fatal("unexpected selection")
			}
		} else if l.selected.Len() != 1 || !l.selected.Has(filepath.Join(dir, seed.Selected.Name)) {
			t.Fatalf("lost selection %s", seed.Selected.Name)
		}
	}
	checkSelection(b)
	order := desc
	var late func()
	if stage != "control" {
		order = !order
		label := "昇順"
		if desc {
			label = "降順"
		}
		click(t, v, label)
		apply := waitFor(t, q)
		clicked := readPanelView84(t, v, b, "clicked")
		if b.order.descending != order || b.pending == nil || clicked.top != before.top || clicked.selected != before.selected || !v.HasText("並べ替え中") {
			t.Fatal("sort in progress was not independently observable")
		}
		if stage == "pending" {
			late = apply
		} else {
			apply()
			if b.pending != nil || b.rows[0].name != rows[n-1].name {
				t.Fatal("sort result missing")
			}
			published := readPanelView84(t, v, b, "applied before frame")
			if published != clicked {
				t.Fatal("published rows unexpectedly changed the previous frame")
			}
			if stage == "drawn" || stage == "settled" {
				v.Frame()
			}
			if stage == "settled" {
				v.Advance(750 * time.Millisecond)
				v.Frame()
			}
		}
	}
	final := readPanelView84(t, v, b, "closing")
	checkSelection(b)
	if stage == "drawn" || stage == "settled" {
		if final.top == before.top || final.selected != before.selected || (final.top > final.next) != order {
			t.Fatal("did not observe the re-ordered viewport and selection")
		}
	} else if final.top != before.top || final.selected != before.selected {
		t.Fatal("changed pre-sort viewport")
	}
	closePanelSession(t, a)
	if late != nil {
		late()
	}
	saved := savedPanel(t, base)
	if saved.Descending != order || saved.Column != 0 || saved.Width != 260 || !saved.Visible || saved.Folder != dir || saved.Top.Name != final.top || saved.Top.ID != ids[final.top] || saved.Selected != seed.Selected {
		t.Fatal("snapshot differs from the actual final view")
	}
	a, v, _ = open()
	restart := readPanelView84(t, v, &a.panel, "first restart")
	checkSelection(&a.panel)
	expected := final.top
	if n == 2 {
		expected = a.panel.rows[0].name
	}
	if restart.top != expected || (restart.top > restart.next) != order {
		t.Fatal("unexpected restart viewport")
	}
	if n == 2 && (restart.count != 2 || restart.height != before.height) {
		t.Fatal("expected both rows visible")
	}
	closePanelSession(t, a)
	next := savedPanel(t, base)
	if next.Top.Name != expected || next.Top.ID != ids[expected] || next.Selected != seed.Selected {
		t.Fatal("second close differs from restart view")
	}
	t.Logf("BOUNDARY n=%d down=%v phase=%s before=%s close=%s saved=%s firstRestart=%s nextSave=%s choice=%q ids=OK", n, desc, stage, before.top, final.top, saved.Top.Name, restart.top, next.Top.Name, seed.Selected.Name)
}

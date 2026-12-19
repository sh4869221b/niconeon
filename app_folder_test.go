package main

import (
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func folderPlayer(t *testing.T, dir string) (*application, <-chan func()) {
	t.Helper()
	a := newApplication()
	t.Cleanup(a.close)
	a.panel.openDir = os.Open
	updates := make(chan func(), 8)
	a.post = func(fn func()) { updates <- fn }
	a.settings.values.PlaybackRatePercent = 200
	a.volume, a.muted = 0.37, true
	a.replace(testStream(t), filepath.Join(dir, "映像.mp4"), true)
	return a, updates
}

func TestFilePanelFolderNavigation(t *testing.T) {
	dir := folderFixture(t)
	prefix, suffix := strings.Repeat("長い名前", 9), strings.Repeat("日本語", 11)
	first, second := prefix+"一"+suffix, prefix+"二"+suffix
	for _, name := range []string{first, second} {
		if err := os.Mkdir(filepath.Join(dir, name), 0700); err != nil {
			t.Fatal(err)
		}
	}
	child := filepath.Join(dir, second)
	file := prefix + " #01 " + suffix + ".mp4"
	if err := os.WriteFile(filepath.Join(child, file), []byte("demo"), 0600); err != nil {
		t.Fatal(err)
	}
	a, updates := folderPlayer(t, dir)
	p := a.current
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	finish := func(path string) {
		t.Helper()
		waitFor(t, updates)()
		v.Frame()
		if _, ok := v.Access("現在のフォルダー " + path); !ok || a.panel.dir != path || a.panel.pending != nil {
			t.Fatalf("expected current directory %q, got %q", path, v.Texts())
		}
	}
	finish(dir)
	if err := os.Remove(filepath.Join(dir, first)); err != nil {
		t.Fatal(err)
	}
	click(t, v, "フォルダー "+first)
	if len(a.panel.rows) != 0 || !v.HasText("読み込み中") {
		t.Fatal("previous folder survived a move")
	}
	finish(filepath.Join(dir, first))
	if !v.HasText("フォルダーが見つかりません") || a.message != "" || len(a.panel.rows) != 0 {
		t.Fatalf("missing folder did not show an isolated reason: %q", v.Texts())
	}
	click(t, v, "親フォルダーへ")
	finish(dir)
	click(t, v, "フォルダー "+second)
	finish(child)
	if len(a.panel.rows) != 1 || a.panel.rows[0].path != filepath.Join(child, file) || a.panel.message != "" {
		t.Fatal("did not navigate by the full path")
	}
	a.panel.width = 164
	v.SetSize(620, 360)
	v.SetScale(1.5)
	d := fileDivider(t, v)
	for _, name := range []string{"親フォルダーへ", "フォルダーを選ぶ", "フォルダーを再読み込み", "並べ替え", "昇順", "ファイル " + file, "ファイルパネルを隠す"} {
		item, ok := v.Access(name)
		r := item.Bounds
		if !ok || item.Offscreen || r.W < 30 || r.H < 12 || r.X < 0 || r.X+r.W > d.Bounds.X || r.Y+r.H > 360 {
			t.Fatalf("unusable %q at narrow width: %+v; divider %+v", name, item, d)
		}
	}
	item, _ := v.Access("ファイル " + file)
	r := item.Bounds
	v.Move(r.X+r.W/2, r.Y+r.H/2)
	v.Advance(time.Second)
	v.Frame()
	if _, ok := v.AccessByRole(ui.RoleTooltip, file); !ok {
		t.Fatalf("no full name on hover: %q", v.Texts())
	}
	v.ClickAt(r.X+r.W/2, r.Y+r.H/2)
	if a.current != p || !p.stream.Playing() || p.stream.Position() != 2*time.Second ||
		p.stream.Volume() != 0.37 || !p.stream.Muted() || !p.visible || p.danmaku.Last != 2000 ||
		p.stream.Rate() != 2 || a.settings.queue != nil || a.candidate != nil {
		t.Fatal("navigation, error or file click changed player or settings")
	}
	click(t, v, "ファイルパネルを隠す")
	chooseMenu(t, v, "ファイルパネル")
	finish(child)
	if fileDivider(t, v).Now != d.Now {
		t.Fatal("panel lost its width")
	}
}

func TestFilePanelQueuedResults(t *testing.T) {
	dir := folderFixture(t)
	a, updates := folderPlayer(t, dir)
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	lateRead := waitFor(t, updates)
	a.visitFolder(filepath.Join(dir, "消えた"))
	lateFailure := waitFor(t, updates)
	a.visitFolder(dir)
	lateRead() // Same path as the new request, but a different visit.
	if a.panel.pending == nil || len(a.panel.rows) != 0 {
		t.Fatal("a previous visit to the same directory was accepted")
	}
	waitFor(t, updates)()
	v.Frame()
	click(t, v, "昇順")
	lateSort := waitFor(t, updates)
	empty := t.TempDir()
	a.visitFolder(empty)
	lateFailure()
	if a.panel.pending == nil || a.panel.message != "" || len(a.panel.rows) != 0 {
		t.Fatal("an older result replaced the latest pending visit")
	}
	waitFor(t, updates)()
	lateSort()
	v.Frame()
	if a.panel.dir != empty || !v.HasText("このフォルダーは空です") || len(a.panel.rows) != 0 {
		t.Fatalf("stale rows in an empty folder: %q", v.Texts())
	}
	a.panel.openDir = func(path string) (*os.File, error) {
		return nil, &os.PathError{Op: "open", Path: path, Err: os.ErrPermission}
	}
	click(t, v, "フォルダーを再読み込み")
	waitFor(t, updates)()
	v.Frame()
	if !v.HasText("アクセス権") || v.HasText("空です") || a.message != "" {
		t.Fatalf("no permission reason: %q", v.Texts())
	}
	a.panel.openDir = os.Open
	a.visitFolder(dir)
	late := waitFor(t, updates)
	a.close()
	late()
	if a.panel.pending != nil || len(a.panel.rows) != 0 {
		t.Fatal("closed player accepted queued results")
	}
}

func TestFilePanelSortDuringRead(t *testing.T) {
	dir := folderFixture(t)
	a, updates := folderPlayer(t, dir)
	started, resume := make(chan struct{}), make(chan struct{})
	a.panel.openDir = func(path string) (*os.File, error) {
		close(started)
		select {
		case <-resume:
			return os.Open(path)
		case <-t.Context().Done():
			return nil, t.Context().Err()
		}
	}
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	waitFor(t, started)
	click(t, v, "並べ替え")
	click(t, v, "更新日時")
	click(t, v, "昇順")
	v.Advance(time.Second)
	v.Frame()
	if !v.HasText("読み込み中") || a.current.stream.Position() != 2*time.Second || a.current.danmaku.Last != 2000 {
		t.Fatalf("during folder I/O: media=%v overlay=%d visible=%q", a.current.stream.Position(), a.current.danmaku.Last, v.Texts())
	}
	close(resume)
	waitFor(t, updates)()
	if len(a.panel.rows) != 0 || a.panel.pending == nil {
		t.Fatal("published the superseded sort")
	}
	waitFor(t, updates)()
	v.Frame()
	original := a.panel.rows
	checkFolderNames(t, original, "a 春.MP4", "秋 #01.m4v", "B 夏.mov")
	click(t, v, "並べ替え")
	click(t, v, "サイズ")
	waitFor(t, updates)()
	checkFolderNames(t, a.panel.rows, "B 夏.mov", "a 春.MP4", "秋 #01.m4v")
	checkFolderNames(t, original, "a 春.MP4", "秋 #01.m4v", "B 夏.mov")
}

func TestFilePanelVirtualRows(t *testing.T) {
	a := newApplication()
	defer a.close()
	b := &a.panel
	b.open = true
	b.rows = make([]folderEntry, 50000)
	for i := range b.rows {
		name := fmt.Sprintf("映像 %05d.mov", i)
		b.rows[i] = folderEntry{name: name, path: filepath.Join("録画", name)}
	}
	v := ui.NewTester(a.draw, 1060, 720)
	list, ok := v.Access("フォルダーの内容")
	if !ok || !v.HasText("映像 00000.mov") || len(v.AccessAll()) > 200 {
		t.Fatalf("not showing just the visible rows: %d nodes", len(v.AccessAll()))
	}
	r := list.Bounds
	v.Scroll(r.X+10, r.Y+10, 0, 1200)
	v.Frame()
	if slices.Contains(v.Texts(), "映像 00000.mov") || !v.HasText("映像 00") || len(v.AccessAll()) > 200 {
		t.Fatalf("list did not scroll: %q", v.Texts())
	}
}

func TestFilePanelFullNameInShortWindow(t *testing.T) {
	a := newApplication()
	defer a.close()
	name := strings.Repeat("あ", 251) + ".mp4"
	a.panel.open, a.panel.width = true, 164
	a.panel.rows = []folderEntry{{name: "A.mp4", path: "A.mp4"}, {name: name, path: name}}
	var wrap, height float32
	v := ui.NewTester(func(c *ui.Context) {
		a.draw(c)
		if wrap > 0 {
			_, height = c.MeasureText(wrap, ui.Span{Text: name, Size: 13})
		}
	}, 620, 360)
	item, ok := v.Access("ファイル " + name)
	if !ok || item.Offscreen {
		t.Fatal("missing long file name")
	}
	v.Move(item.Bounds.X+10, item.Bounds.Y+8)
	v.Advance(time.Second)
	tip, ok := v.AccessByRole(ui.RoleTooltip, name)
	if !ok {
		t.Fatal("no full name on hover")
	}
	// Check the rendered height too. Accessibility retains the complete
	// name even when the bottom lines have been clipped off the screen.
	wrap = tip.Bounds.W - 16
	v.Frame()
	if height <= 0 || tip.Bounds.H < height || tip.Bounds.Y+tip.Bounds.H > 360 {
		t.Fatalf("tip %+v cannot fit the full %.0f DIP text", tip.Bounds, height)
	}
}

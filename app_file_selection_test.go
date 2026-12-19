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

func checkSelection(t *testing.T, v *ui.Tester, b *filePanel, paths ...string) {
	t.Helper()
	v.Frame()
	got := slices.Sorted(b.list.selected.All())
	paths = slices.Sorted(slices.Values(paths))
	if !slices.Equal(got, paths) {
		t.Fatalf("selected %q, want %q", got, paths)
	}
	count, ok := v.AccessByRole(ui.RoleStatus, fmt.Sprintf("選択 %d 件", len(paths)))
	if !ok || count.Offscreen || count.Bounds.H < 10 {
		t.Fatalf("missing selection count: %+v", count)
	}
	list, ok := v.Access("フォルダーの内容")
	if !ok || !list.Multiselectable {
		t.Fatal("expected a multi-select list")
	}
	for _, item := range v.AccessAll() {
		if item.Role != ui.RoleListItem || item.Offscreen {
			continue
		}
		row := b.rows[item.PosInSet-1]
		if !item.Selectable || item.Selected != slices.Contains(paths, row.path) {
			t.Fatalf("incorrect selection on %q: %+v", row.name, item)
		}
	}
}

func TestFileSelectionAndFocus(t *testing.T) {
	dir := t.TempDir()
	folder := filepath.Join(dir, "映像")
	if err := os.Mkdir(folder, 0700); err != nil {
		t.Fatal(err)
	}
	var paths []string
	for _, middle := range []string{"01", "02", "03", "04"} {
		name := strings.Repeat("同じ接頭辞", 7) + middle + strings.Repeat("同じ末尾", 7) + ".mp4"
		path := filepath.Join(dir, name)
		if err := os.WriteFile(path, nil, 0600); err != nil {
			t.Fatal(err)
		}
		paths = append(paths, path)
	}
	a, updates := folderPlayer(t, dir)
	p, b := a.current, &a.panel
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	waitFor(t, updates)()
	checkSelection(t, v, b)
	tabToControl(t, v, "再生位置")
	pick := func(mods ui.Modifiers, i int) {
		t.Helper()
		if err := v.ClickWith(mods, "ファイル "+filepath.Base(paths[i])); err != nil {
			t.Fatal(err)
		}
	}
	pick(0, 0)
	checkSelection(t, v, b, paths[0])
	pick(ui.Ctrl, 2)
	checkSelection(t, v, b, paths[0], paths[2])
	pick(ui.Ctrl, 0)
	checkSelection(t, v, b, paths[2])
	pick(ui.Shift, 3)
	checkSelection(t, v, b, paths...)
	v.Key(ui.Shift, ui.KeyUp)
	checkSelection(t, v, b, paths[:3]...)
	v.Key(0, ui.KeyDown)
	checkSelection(t, v, b, paths[3])
	click(t, v, "フォルダー項目 映像")
	checkSelection(t, v, b, folder)
	pick(ui.Ctrl, 1)
	checkSelection(t, v, b, folder, paths[1])
	v.Key(ui.Ctrl, ui.KeyA)
	checkSelection(t, v, b, append([]string{folder}, paths...)...)
	for _, k := range []ui.Key{ui.KeySpace, ui.KeyM, ui.KeyEnter, ui.KeyLeft, ui.KeyRight} {
		v.Key(0, k)
	}
	v.Advance(time.Second)
	checkSelection(t, v, b, append([]string{folder}, paths...)...)
	if a.current != p || a.candidate != nil || !p.stream.Playing() || p.stream.Position() != 2*time.Second ||
		p.stream.Rate() != 2 || p.stream.Volume() != 0.37 || !p.stream.Muted() || p.danmaku.Last != 2000 ||
		b.dir != dir || b.pending != nil || a.settings.queue != nil {
		t.Fatal("list input changed playback, folder or settings")
	}
	pick(0, 2)
	tabToControl(t, v, "再生位置")
	v.Key(0, ui.KeyRight)
	if p.stream.Position() != 7*time.Second {
		t.Fatal("seek bar lost its own shortcuts")
	}
	v.Key(ui.Ctrl, ui.KeyA)
	checkSelection(t, v, b, paths[2])
	// Return to the list while paused, then resume on the video.
	click(t, v, "一時停止")
	pick(0, 1)
	v.Key(0, ui.KeyPageDown)
	v.Key(0, ui.KeyPageUp)
	v.Key(0, ui.KeySpace)
	v.Advance(time.Second)
	if !p.stream.Paused() || p.stream.Position() != 7*time.Second {
		t.Fatal("list moved or resumed paused playback")
	}
	v.ClickAt(630, 300)
	if !p.stream.Playing() {
		t.Fatal("clicking the picture did not restore playback")
	}
	v.Key(0, ui.KeySpace)
	if !p.stream.Paused() {
		t.Fatal("player did not reclaim Space")
	}
}

func selectionRows(n int) []folderEntry {
	rows := make([]folderEntry, n)
	for i := range rows {
		name := fmt.Sprintf("録画%05d.mp4", i)
		rows[i] = folderEntry{name: name, folded: name, path: filepath.Join("映像", name)}
	}
	return rows
}

func TestFileSelectionPagesAndEnds(t *testing.T) {
	a := newApplication()
	defer a.close()
	b := &a.panel
	b.open, b.width, b.rows = true, 164, selectionRows(10000)
	v := ui.NewTester(a.draw, 620, 360)
	tabToControl(t, v, "フォルダーの内容")
	v.Key(0, ui.KeyUp)
	first, _ := v.Access("ファイル " + b.rows[0].name)
	check := func(want, anchor int) {
		t.Helper()
		v.Frame()
		cursor := b.list.cursor
		if cursor != want {
			t.Fatalf("cursor %d, want %d", cursor, want)
		}
		item, ok := v.Access("ファイル " + b.rows[want].name)
		if !ok || item.Offscreen || !item.Selected || !item.Focused || item.Bounds.H < first.Bounds.H-1 {
			t.Fatalf("cursor not fully visible at %d: %+v", want, item)
		}
		var paths []string
		for i := min(anchor, cursor); i <= max(anchor, cursor); i++ {
			paths = append(paths, b.rows[i].path)
		}
		checkSelection(t, v, b, paths...)
	}
	check(0, 0)
	v.Key(0, ui.KeyPageUp)
	check(0, 0)
	v.Key(0, ui.KeySpace)
	check(0, 0)
	_, page := b.list.state.Visible()
	if page < 2 || page > 10 {
		t.Fatalf("unexpected page boundary %d", page)
	}
	v.Key(0, ui.KeyPageDown)
	check(page, page)
	v.Key(ui.Shift, ui.KeyPageDown)
	end := b.list.cursor
	if end <= page+1 || end > 2*page+1 {
		t.Fatalf("Shift+PageDown moved from %d to %d", page, end)
	}
	check(end, page)
	v.Key(ui.Shift, ui.KeyPageUp)
	if b.list.cursor >= end-1 {
		t.Fatal("Shift+PageUp did not move back by a page")
	}
	check(b.list.cursor, page)
	v.Key(0, ui.KeyHome)
	for i := 1; i <= 20; i++ {
		v.KeyRepeat(ui.Shift, ui.KeyDown)
		check(i, 0)
	}
	for i := 19; i >= 0; i-- {
		v.KeyRepeat(0, ui.KeyUp)
		check(i, i)
	}
	last := len(b.rows) - 1
	v.Key(0, ui.KeyEnd)
	v.Key(0, ui.KeyPageDown)
	v.KeyRepeat(0, ui.KeyDown)
	check(last, last)
	v.Key(ui.Shift, ui.KeyPageUp)
	if b.list.cursor >= last-1 {
		t.Fatal("expected a range reaching the last page")
	}
	check(b.list.cursor, last)
	v.Key(ui.Shift, ui.KeyPageDown)
	check(last, last)
	v.Key(ui.Ctrl, ui.KeyA)
	if b.list.selected.Len() != len(b.rows) || !v.HasText("選択 10000 件") || len(v.AccessAll()) > 200 {
		t.Fatal("select all did not cover the virtual list or rendered offscreen rows")
	}
	for _, entry := range b.rows {
		if !b.list.selected.Has(entry.path) {
			t.Fatalf("missed %q in select all", entry.path)
		}
	}
}

func TestFolderSelectionTabAndArrow(t *testing.T) {
	dir := t.TempDir()
	a, updates := folderPlayer(t, dir)
	b := &a.panel
	b.open, b.dir, b.rows = true, dir, selectionRows(200)
	for i := range b.rows {
		b.rows[i].dir = true
		b.rows[i].path = filepath.Join(dir, b.rows[i].name)
	}
	child := b.rows[2]
	if err := os.Mkdir(child.path, 0700); err != nil {
		t.Fatal(err)
	}
	v := ui.NewTester(a.draw, 1060, 720)
	click(t, v, "フォルダー項目 "+b.rows[1].name)
	v.Key(0, ui.KeyTab)
	if !controlFocused(v, "フォルダー "+b.rows[1].name) {
		t.Fatal("Tab did not reach the selected folder's button")
	}
	v.Key(0, ui.KeyDown)
	checkSelection(t, v, b, child.path)
	if !controlFocused(v, "フォルダー項目 "+child.name) {
		t.Fatal("a previous folder button kept focus after moving")
	}
	v.Key(0, ui.KeyTab)
	v.Key(0, ui.KeyTab)
	if !controlFocused(v, "ファイルパネルを隠す") {
		t.Fatal("Tab stepped through unrelated folders")
	}
	v.Key(ui.Shift, ui.KeyTab)
	v.Key(0, ui.KeySpace)
	if b.dir != child.path || b.list != nil || !a.current.stream.Playing() {
		t.Fatalf("wrong folder or playback after Space on the folder button: %q", b.dir)
	}
	v.Key(0, ui.KeySpace)
	if !a.current.stream.Playing() || !controlFocused(v, "ファイル一覧") {
		t.Fatal("folder navigation leaked Space to playback while reading")
	}
	waitFor(t, updates)()
	v.Frame()
	v.Key(0, ui.KeySpace)
	if !v.HasText("このフォルダーは空です") || !a.current.stream.Playing() {
		t.Fatal("lost panel focus in the empty child")
	}

	if err := os.WriteFile(filepath.Join(child.path, "本編.mp4"), nil, 0600); err != nil {
		t.Fatal(err)
	}
	for _, leave := range []bool{false, true} {
		click(t, v, "親フォルダーへ")
		waitFor(t, updates)()
		v.Frame()
		click(t, v, "フォルダー "+child.name)
		if leave {
			tabToControl(t, v, "再生位置")
		}
		waitFor(t, updates)()
		v.Frame()
		if leave {
			if !controlFocused(v, "再生位置") {
				t.Fatal("a delayed read took focus from the player")
			}
		} else {
			v.Key(0, ui.KeyDown)
			checkSelection(t, v, b, filepath.Join(child.path, "本編.mp4"))
		}
	}
}

func TestFileSelectionSortWhileMoving(t *testing.T) {
	a, updates := folderPlayer(t, t.TempDir())
	b := &a.panel
	original := selectionRows(10000)
	b.open, b.rows = true, original
	v := ui.NewTester(a.draw, 1060, 720)
	click(t, v, "ファイル "+original[0].name)
	click(t, v, "昇順")
	finish := waitFor(t, updates)
	// Keep moving on the still-visible order after the sort finishes
	// but before the callback runs. Keep a press across publication.
	click(t, v, "ファイル "+original[1].name)
	v.Key(0, ui.KeyDown)
	v.Key(ui.Shift, ui.KeyDown)
	checkSelection(t, v, b, original[2].path, original[3].path)
	pressed, _ := v.Access("ファイル " + original[4].name)
	x, y := pressed.Bounds.X+10, pressed.Bounds.Y+10
	v.Press(x, y)
	finish()
	v.Frame()
	v.Release(x, y)
	checkSelection(t, v, b, original[2].path, original[3].path)
	item, ok := v.Access("ファイル " + original[3].name)
	if b.list.cursor != len(original)-4 || !ok || item.Offscreen || !item.Focused {
		t.Fatalf("lost cursor on reverse sort: %d, %+v", b.list.cursor, item)
	}
	v.Key(ui.Shift, ui.KeyUp)
	checkSelection(t, v, b, original[3].path, original[4].path)
	if err := v.ClickWith(ui.Ctrl, "ファイル "+original[4].name); err != nil {
		t.Fatal(err)
	}
	checkSelection(t, v, b, original[3].path)
	a.changeFolderOrder(folderOrder{column: bySize})
	a.changeFolderOrder(folderOrder{column: byModified})
	waitFor(t, updates)()
	if b.pending == nil || b.rows[0].path != original[len(original)-1].path {
		t.Fatal("published a superseded sort")
	}
	waitFor(t, updates)()
	checkSelection(t, v, b, original[3].path)
	if b.list.cursor != 4 {
		t.Fatal("lost a Ctrl-deselected cursor on sort")
	}
	v.Key(0, ui.KeyDown)
	checkSelection(t, v, b, original[5].path)
	v.Advance(time.Second)
	if s := a.current.stream; !s.Playing() || s.Position() != 2*time.Second || s.Rate() != 2 {
		t.Fatal("sorting or moving in the list affected playback")
	}
}

func TestFileSelectionRestoreSplit(t *testing.T) {
	a := newApplication()
	defer a.close()
	b := &a.panel
	b.open, b.rows = true, selectionRows(200)
	show := true
	v := ui.NewTester(func(c *ui.Context) {
		a.drawPanes(c, show, func(ui.Element) { ui.Button(c, "開く") })
	}, 1060, 720)
	roundTrip := func() {
		show = false
		v.Frame()
		v.Key(ui.Ctrl, ui.KeyA)
		show = true
		v.Frame()
	}
	click(t, v, "ファイル "+b.rows[0].name)
	v.Key(0, ui.KeyEnd)
	roundTrip()
	checkSelection(t, v, b, b.rows[199].path)
	v.Key(ui.Shift, ui.KeyUp)
	checkSelection(t, v, b, b.rows[198].path, b.rows[199].path)
	click(t, v, "開く")
	roundTrip()
	v.Key(0, ui.KeyUp)
	checkSelection(t, v, b, b.rows[198].path, b.rows[199].path)
}

func TestFileSelectionVisitAndRefresh(t *testing.T) {
	dir, other := folderFixture(t), folderFixture(t)
	a, updates := folderPlayer(t, dir)
	b := &a.panel
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	waitFor(t, updates)()
	checkSelection(t, v, b)
	name := b.rows[0].name
	click(t, v, "ファイル "+name)
	a.changeFolderOrder(folderOrder{descending: true})
	late := waitFor(t, updates)
	a.visitFolder(other)
	waitFor(t, updates)()
	checkSelection(t, v, b)
	click(t, v, "ファイル "+name)
	late()
	checkSelection(t, v, b, filepath.Join(other, name))
	a.visitFolder(dir)
	waitFor(t, updates)()
	checkSelection(t, v, b)
	click(t, v, "ファイル "+name)
	if err := os.Rename(filepath.Join(dir, name), filepath.Join(dir, "別の映像.mp4")); err != nil {
		t.Fatal(err)
	}
	click(t, v, "フォルダーを再読み込み")
	if b.list != nil {
		t.Fatal("stale selection while refreshing")
	}
	waitFor(t, updates)()
	checkSelection(t, v, b)
	tabToControl(t, v, "フォルダーの内容")
	v.Key(ui.Shift, ui.KeyDown)
	checkSelection(t, v, b, b.rows[0].path)
	click(t, v, "ファイルパネルを隠す")
	if b.list != nil {
		t.Fatal("hidden panel retained a list")
	}
}

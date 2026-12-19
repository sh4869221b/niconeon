//go:build windows && amd64

package main

import (
	"bytes"
	json "encoding/json/v2"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"syscall"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func panelSession(t *testing.T, base string) (*application, <-chan func()) {
	t.Helper()
	a := newApplication()
	updates := make(chan func(), 16)
	a.post = func(f func()) { updates <- f }
	a.panel.openDir = openLocalFolder
	a.panel.loadState(commentCache(base))
	if a.panel.memory.notice != "" {
		t.Fatal(a.panel.memory.notice)
	}
	t.Cleanup(func() {
		if !a.closed {
			closePanelSession(t, a)
		}
	})
	return a, updates
}

func closePanelSession(t *testing.T, a *application) {
	t.Helper()
	a.close()
	if err := waitForSave(a.panel.memory.done, 5*time.Second); err != nil {
		t.Fatal(err)
	}
}

func savedPanel(t *testing.T, base string) panelState {
	t.Helper()
	data, err := os.ReadFile(filepath.Join(base, appName, "file-panel.json"))
	var state panelState
	if err != nil || json.Unmarshal(data, &state) != nil || !state.valid() {
		t.Fatalf("invalid saved state %s (%v)", data, err)
	}
	t.Logf("saved: %s", data)
	return state
}

func TestPanelRestartIndependentRows(t *testing.T) {
	base, dir := t.TempDir(), t.TempDir()
	for i := range 160 {
		name := fmt.Sprintf("%s %03d 雪の街.mp4", strings.Repeat("長い日本語名", 6), i)
		if err := os.WriteFile(filepath.Join(dir, name), make([]byte, i), 0600); err != nil {
			t.Fatal(err)
		}
	}
	a, updates := panelSession(t, base)
	b := &a.panel
	b.dir = dir
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	waitFor(t, updates)()
	v.Frame()
	click(t, v, "並べ替え")
	click(t, v, "サイズ")
	waitFor(t, updates)()
	v.Frame()
	click(t, v, "昇順")
	waitFor(t, updates)()
	v.Frame()
	d := fileDivider(t, v)
	x := d.Bounds.X + d.Bounds.W/2
	v.Press(x, 200)
	v.Move(x+70, 200)
	v.Release(x+70, 200)
	width := fileDivider(t, v).Now
	chosen := b.rows[1]
	click(t, v, "ファイル "+chosen.name)
	v.Key(ui.Ctrl, ui.KeyDown) // cursor and the only choice now differ
	checkSelection(t, v, b, chosen.path)
	list, _ := v.Access("フォルダーの内容")
	v.Scroll(list.Bounds.X+20, list.Bounds.Y+10, 0, 1700)
	v.Frame()
	first, _ := b.list.state.Visible()
	if first <= 3 || b.list.cursor == 1 || width <= d.Now {
		t.Fatalf("fixture failed: first=%d cursor=%d divider=%g", first, b.list.cursor, width)
	}
	top := b.rows[first]
	closePanelSession(t, a) // before the delayed write
	saved := savedPanel(t, base)
	if !saved.Visible || saved.Column != bySize || !saved.Descending || saved.Folder != dir ||
		saved.Top.Name != top.name || saved.Selected.Name != chosen.name || saved.Top.ID == saved.Selected.ID {
		t.Fatal("lost position, selection or sort")
	}
	for i := range 3 {
		if err := os.WriteFile(filepath.Join(dir, fmt.Sprintf("追加%d.mp4", i)), make([]byte, 300+i), 0600); err != nil {
			t.Fatal(err)
		}
	}
	for _, hidden := range []bool{false, true} {
		a, updates = panelSession(t, base)
		b = &a.panel
		v = ui.NewTester(a.draw, 620, 360)
		if hidden {
			if b.open || b.pending != nil || v.HasText("並べ替え") {
				t.Fatal("hidden restart read or displayed the folder")
			}
			chooseMenu(t, v, "ファイルパネル")
		} else {
			a.showPanelFolder()
		}
		waitFor(t, updates)()
		checkSelection(t, v, b, chosen.path)
		if fileDivider(t, v).Now >= width || !v.HasText("動画を開く") {
			t.Fatal("narrow window did not leave the player usable")
		}
		v.SetSize(1520, 940)
		if fileDivider(t, v).Now != width {
			t.Fatal("narrow layout permanently changed the stored width")
		}
		got, end := b.list.state.Visible()
		if got != first+3 || b.rows[got].path != top.path || b.list.cursor != 4 || a.current != nil || a.candidate != nil {
			t.Fatalf("visible %d..%d, wanted %d at top, cursor=%d", got, end, first+3, b.list.cursor)
		}
		t.Logf("hidden=%t, visible=%d..%d, selected=%d, width=%g, idle player", hidden, got, end, b.list.cursor, width)
		if !hidden {
			v.SetSize(620, 360)
			click(t, v, "ファイルパネルを隠す")
		} else {
			if err := v.ClickWith(ui.Shift, "ファイル "+b.rows[got+1].name); err != nil {
				t.Fatal(err)
			}
			if b.list.selected.Len() != got+2-4 || !b.list.selected.Has(chosen.path) {
				t.Fatal("Shift lost the offscreen selection anchor")
			}
		}
		closePanelSession(t, a)
	}
	if got := savedPanel(t, base); !got.Visible || got.Selected != (panelItem{}) {
		t.Fatal("persisted a range selection")
	}
}

// Read the last frame. The folder worker may already have replaced b.rows
// while the screen still shows the preceding order.
func firstPanelFile(t *testing.T, v *ui.Tester) string {
	t.Helper()
	var top ui.AccessInfo
	for _, row := range v.AccessAll() {
		if row.Role != ui.RoleListItem || row.Offscreen || row.Bounds.H <= 0 || !strings.HasPrefix(row.Name, "ファイル ") {
			continue
		}
		if top.Name == "" || row.Bounds.Y < top.Bounds.Y {
			top = row
		}
	}
	if top.Name == "" {
		t.Fatal("no visible file")
	}
	return strings.TrimPrefix(top.Name, "ファイル ")
}

func TestPanelCloseDuringSort(t *testing.T) {
	for _, n := range []int{2, 128} {
		dir := t.TempDir()
		for i := range n {
			if err := os.WriteFile(filepath.Join(dir, fmt.Sprintf("%03d.mp4", i)), nil, 0600); err != nil {
				t.Fatal(err)
			}
		}
		for _, phase := range []string{"unchanged", "pending", "published", "drawn", "settled"} {
			t.Run(fmt.Sprintf("%d/%s", n, phase), func(t *testing.T) {
				checkPanelSortClose(t, dir, n, phase)
			})
		}
	}
}

func checkPanelSortClose(t *testing.T, dir string, n int, phase string) {
	base := t.TempDir()
	a, updates := panelSession(t, base)
	b := &a.panel
	b.dir = dir
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	waitFor(t, updates)()
	v.Frame()
	if len(b.rows) != n {
		t.Fatalf("got %d rows, want %d", len(b.rows), n)
	}
	original := make(map[string]folderEntry, n)
	for _, row := range b.rows {
		original[row.name] = row
	}
	var choice panelItem
	var selected []string
	if n > 2 {
		list, _ := v.Access("フォルダーの内容")
		v.Scroll(list.Bounds.X+20, list.Bounds.Y+10, 0, 1500)
		v.Frame()
		first, last := b.list.state.Visible()
		if first <= last-first || first+4 > last || last >= n-1 {
			t.Fatalf("expected the middle of the list, got %d..%d", first, last)
		}
		row := b.rows[first+4]
		click(t, v, "ファイル "+row.name)
		choice = panelItem{Name: row.name, ID: panelItemID(row)}
		selected = []string{row.path}
	}
	checkSelection(t, v, b, selected...)
	before := firstPanelFile(t, v)
	descending := phase != "unchanged"
	drawn := phase == "drawn" || phase == "settled"
	var late func()
	if descending {
		click(t, v, "昇順")
		publish := waitFor(t, updates)
		if phase == "pending" {
			late = publish
		} else {
			publish()
			if b.pending != nil || b.rows[0].name != fmt.Sprintf("%03d.mp4", n-1) {
				t.Fatal("sort was not published")
			}
		}
		if drawn {
			v.Frame()
		}
		if phase == "settled" {
			v.Advance(750 * time.Millisecond)
			v.Frame()
		}
	}
	top := firstPanelFile(t, v)
	if (top != before) != drawn || top == choice.Name {
		t.Fatalf("unexpected view change %q -> %q, choice %q", before, top, choice.Name)
	}
	if choice.Name != "" {
		row, ok := v.Access("ファイル " + choice.Name)
		if !ok || row.Offscreen || !row.Selected {
			t.Fatalf("selection missing from last frame: %v", row)
		}
	}
	closePanelSession(t, a)
	if late != nil {
		late()
	}
	saved := savedPanel(t, base)
	want := panelItem{Name: top, ID: panelItemID(original[top])}
	if saved.Descending != descending || saved.Top != want || saved.Selected != choice {
		t.Fatalf("saved %v, want descending=%t top=%v selected=%v", saved, descending, want, choice)
	}

	a, updates = panelSession(t, base)
	v = ui.NewTester(a.draw, 1060, 720)
	a.showPanelFolder()
	waitFor(t, updates)()
	v.Frame()
	if n == 2 && descending {
		// Both files fit. The old first file is now the second one.
		top = "001.mp4"
		if row, ok := v.Access("ファイル " + before); !ok || row.Offscreen || row.Bounds.H <= 0 {
			t.Fatal("previous first row disappeared")
		}
	}
	if got := firstPanelFile(t, v); got != top {
		t.Fatalf("first restart frame shows %q, want %q", got, top)
	}
	if a.panel.order.descending != descending {
		t.Fatal("sort direction changed on restart")
	}
	checkSelection(t, v, &a.panel, selected...)
}

func TestPanelRestartIdentityAndStaleReads(t *testing.T) {
	dir := folderFixture(t)
	rows, err := readFolder(t.Context(), dir, openLocalFolder)
	if err != nil {
		t.Fatal(err)
	}
	folderOrder{}.sort(rows)
	base := t.TempDir()
	a, _ := panelSession(t, base)
	top, selected := rows[1], rows[0]
	state := panelState{Version: 1, Visible: true, Width: 300, folderPlace: folderPlace{
		Folder: dir, Top: panelItem{Name: top.name, info: top.info}, Selected: panelItem{Name: selected.name, info: selected.info},
	}}
	if err := a.panel.memory.save(state); err != nil {
		t.Fatal(err)
	}
	closePanelSession(t, a)
	stored := savedPanel(t, base)
	a, updates := panelSession(t, base)
	a.showPanelFolder()
	a.changeFolderOrder(folderOrder{column: bySize, descending: true})
	waitFor(t, updates)()
	if a.panel.pending == nil || a.panel.list != nil {
		t.Fatal("published a superseded sort")
	}
	waitFor(t, updates)()
	v := ui.NewTester(a.draw, 1060, 720)
	checkSelection(t, v, &a.panel, selected.path)
	if a.panel.rows[a.panel.list.cursor].path != selected.path {
		t.Fatal("restored the pre-sort cursor index")
	}
	click(t, v, "ファイルパネルを隠す")
	chooseMenu(t, v, "ファイルパネル")
	stale := waitFor(t, updates)
	a.visitFolder(dir) // explicitly refreshed, same name, new visit
	stale()
	if a.panel.list != nil || a.panel.pending == nil {
		t.Fatal("old restore request replaced a newer visit")
	}
	waitFor(t, updates)()
	checkSelection(t, v, &a.panel)
	a.visitFolder(t.TempDir())
	late := waitFor(t, updates)
	closePanelSession(t, a)
	late()
	if savedPanel(t, base).Folder != dir || a.panel.pending != nil {
		t.Fatal("saved a pending visit instead of the last displayed folder")
	}

	moved := filepath.Join(t.TempDir(), selected.name)
	if err := os.Rename(selected.path, moved); err != nil {
		t.Fatal(err)
	}
	checkMissing := func() {
		t.Helper()
		fresh, err := readFolder(t.Context(), dir, openLocalFolder)
		if err != nil {
			t.Fatal(err)
		}
		folderOrder{}.sort(fresh)
		l := stored.resolve(fresh, panelItemID)
		if l.cursor != -1 || l.selected.Len() != 0 || fresh[*l.restoreTop].name != top.name {
			t.Fatal("selected a different file or lost the surviving scroll anchor")
		}
	}
	checkMissing()
	if err := os.WriteFile(selected.path, make([]byte, selected.size), 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.Chtimes(selected.path, selected.modified, selected.modified); err != nil {
		t.Fatal(err)
	}
	checkMissing()
	if state.Selected.forDisk(dir) != (panelItem{}) {
		t.Fatal("saved the identity of a replacement after enumeration")
	}
	if err := os.Remove(top.path); err != nil {
		t.Fatal(err)
	}
	if err := os.Remove(selected.path); err != nil {
		t.Fatal(err)
	}
	if err := os.Rename(moved, selected.path); err != nil {
		t.Fatal(err)
	}
	fresh, err := readFolder(t.Context(), dir, openLocalFolder)
	if err != nil {
		t.Fatal(err)
	}
	l := stored.resolve(fresh, panelItemID)
	if *l.restoreTop != 0 || !l.selected.Has(selected.path) {
		t.Fatal("missing anchor discarded a surviving selection")
	}
}

func TestPanelUnavailableDoesNotStopPlayer(t *testing.T) {
	for _, cause := range []error{os.ErrNotExist, os.ErrPermission, syscall.Errno(21), errLocalFolder} {
		a, updates := panelSession(t, t.TempDir())
		b := &a.panel
		b.open, b.place.Folder = true, t.TempDir()
		b.memory.observed = b.snapshot()
		b.openDir = func(string) (*os.File, error) { return nil, cause }
		a.showPanelFolder()
		p := a.replace(testStream(t), "sample.mp4", true)
		v := ui.NewTester(a.draw, 1060, 720)
		late := waitFor(t, updates)
		v.Advance(time.Second)
		late()
		v.Frame()
		if p.stream.Position() != time.Second || !v.HasText(folderError(cause)) || b.list != nil || a.message != "" {
			t.Fatalf("unavailable folder %v affected player: %q", cause, v.Texts())
		}
		click(t, v, "一時停止")
		b.openDir = openLocalFolder
		click(t, v, "フォルダーを再読み込み")
		waitFor(t, updates)()
		v.Frame()
		if !p.stream.Paused() || !v.HasText("このフォルダーは空です") {
			t.Fatalf("could not recover after %v", cause)
		}
		closePanelSession(t, a)
	}
}

func TestPanelRejectDamagedState(t *testing.T) {
	const prefix = `{"version":1,"visible":true,"width":330,"descending":false,"column":1,`
	for _, body := range []string{
		`{`, `null`, `{"version":2,"width":260}`, prefix + `"column":2}`,
		prefix + `"extra":1}`, prefix + `"Folder":"C:\\test"}`, prefix + `"folder":"C:\\..\\trial"}`,
		prefix + `"folder":"\\\\host\\share"}`, prefix + `"folder":"C:\\NUL"}`, prefix + `"folder":"C:\\a:stream"}`,
		prefix + `"folder":"C:\\trial","selected":{"name":"alias.mp4","id":"bad"}}`,
		`{"version":1,"visible":true,"width":120,"column":1}`, `{"version":1,"width":900000}`,
		`{"version":1,"width":300,"column":-1}`, `{"version":1,"width":300,"column":3}`,
		`{"version":1,"width":300,"visible":true,"descending":true,"column":null,"folder":""}`,
		`{"version":1,"width":300,"column":1,"folder":"","descending":true}`,
		`{"version":1,"width":300,"column":1,"folder":"","visible":true}`,
		prefix + `"folder":null}`, prefix + `"folder":"","selected":null}`, prefix + `"folder":"","top":{}}`,
		prefix + `"folder":"","displaySize":null}`, prefix + `"folder":"","displaySize":3}`,
		prefix + `"folder":"","displaySize":-1}`,
		prefix + `"folder":"","columnWidths":null}`,
		prefix + `"folder":"","columnWidths":[3,3]}`,
		prefix + `"folder":"","columnWidths":[3,3,3,5,null]}`,
		prefix + `"folder":"","columnWidths":[3,3,3,5,-1]}`,
		prefix + `"folder":"","columnWidths":[3,3,3,5,999]}`,
		prefix + `"folder":"","columnWidths":[3,3,3,5,2.5,1]}`,
		strings.TrimSuffix(prefix, ",") + "}",
	} {
		base := t.TempDir()
		path := filepath.Join(base, appName, "file-panel.json")
		writeSettingsFixture(t, path, body)
		a := newApplication()
		a.panel.loadState(commentCache(base))
		v := ui.NewTester(a.draw, 1060, 720)
		if !v.HasText(panelLoadNotice) || !v.HasText("動画を開く") || a.panel.open ||
			a.panel.width != defaultPanelWidth || a.panel.memory.save != nil {
			t.Fatalf("unsafe recovery: %s", body)
		}
		chooseMenu(t, v, "ファイルパネル")
		a.close()
		if data, err := os.ReadFile(path); err != nil || string(data) != body {
			t.Fatalf("overwrote %q: %s, %v", body, data, err)
		}
	}
}

func TestPanelCloseDrainsLatestSnapshot(t *testing.T) {
	base := t.TempDir()
	a, updates := panelSession(t, base)
	b := &a.panel
	started, release := make(chan struct{}), make(chan struct{}, 1)
	defer close(release)
	save := b.memory.save
	writes := 0
	b.memory.save = func(state panelState) error {
		writes++
		if writes == 1 {
			close(started)
			<-release
			return os.ErrPermission
		}
		return save(state)
	}
	b.dir = folderFixture(t)
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	waitFor(t, updates)()
	v.Frame()
	v.Advance(time.Second)
	v.Frame()
	waitFor(t, started)
	click(t, v, "ファイル "+b.rows[1].name)
	v.Advance(time.Second)
	v.Frame()
	click(t, v, "ファイルパネルを隠す")
	a.close()
	release <- struct{}{}
	if err := waitForSave(b.memory.done, 5*time.Second); err != nil {
		t.Fatal(err)
	}
	for len(updates) > 0 {
		(<-updates)()
	}
	if saved := savedPanel(t, base); writes != 2 || saved.Visible || saved.Selected.Name != "B 夏.mov" || b.memory.notice != "" {
		t.Fatal("last snapshot or stale completion mishandled")
	}
}

func TestPanelWriteFailurePreservesOriginal(t *testing.T) {
	base := t.TempDir()
	a, updates := panelSession(t, base)
	path := filepath.Join(base, appName, "file-panel.json")
	const other = `{"version":2}`
	writeSettingsFixture(t, path, other) // another instance published first
	a.panel.dir = folderFixture(t)
	a.replace(testStream(t), "sample.mp4", true)
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	waitFor(t, updates)()
	v.Frame()
	v.Advance(time.Second)
	v.Frame()
	waitFor(t, updates)()
	v.Frame()
	if !v.HasText(panelSaveNotice) || !a.current.stream.Playing() {
		t.Fatal("write failure was silent or interrupted playback")
	}
	click(t, v, "一時停止")
	a.close()
	if err := waitForSave(a.panel.memory.done, 5*time.Second); err != errProfileDir {
		t.Fatalf("unexpected write outcome: %v", err)
	}
	if data, err := os.ReadFile(path); err != nil || !bytes.Equal(data, []byte(other)) {
		t.Fatal("overwrote external changes")
	}
}

func TestPanelColumnRestart(t *testing.T) {
	base := t.TempDir()
	a, _ := panelSession(t, base)
	a.panel.open = true
	v := ui.NewTester(a.draw, 1060, 720)
	dragFileColumn(t, v, "投稿者名", 20)
	widths := a.panel.columnWidths
	if !widths.valid() || widths == (columnWidths{}) {
		t.Fatal("drag did not produce valid widths")
	}
	selectFileSize(t, v, "中")
	toggleFileColumn(t, v, "サムネイル", false)
	for _, name := range []string{"動画名", "投稿者名", "動画時間"} {
		toggleFileColumn(t, v, name, true)
	}
	closePanelSession(t, a)
	b, _ := panelSession(t, base)
	if b.panel.columnWidths != widths || !b.panel.thumbnails.enabled || b.panel.columnToggles != defaultColumns || b.panel.displaySize != fileMedium {
		t.Fatal("all-off preference lost")
	}
	v = ui.NewTester(b.draw, 1060, 720)
	toggleFileColumn(t, v, "サムネイル", true)
	selectFileSize(t, v, "大")
	toggleFileColumn(t, v, "動画ID", false)
	closePanelSession(t, b)
	next, _ := panelSession(t, base)
	other, _ := panelSession(t, t.TempDir())
	if next.panel.columnWidths != widths || other.panel.columnWidths != (columnWidths{}) {
		t.Fatal("widths did not persist within the selected profile only")
	}
	if defaultColumns^next.panel.columnToggles != videoIDColumn || next.panel.displaySize != fileLarge || next.panel.thumbnails.enabled {
		t.Fatal("single visible column lost")
	}
}

func TestWindowsFileColumnRestart(t *testing.T) {
	base, dir := t.TempDir(), t.TempDir()
	path := filepath.Join(dir, windowsColumnSample)
	if err := os.WriteFile(path, []byte("fixture"), 0600); err != nil {
		t.Fatal(err)
	}
	a, updates := panelSession(t, base)
	a.panel.dir, a.panel.width = dir, 510
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	waitFor(t, updates)()
	v.Frame()
	click(t, v, "ファイル "+windowsColumnSample)
	toggleFileColumn(t, v, "投稿日", false)
	toggleFileColumn(t, v, "動画ID", false)
	toggleFileColumn(t, v, "投稿者名", true)
	closePanelSession(t, a)

	a, updates = panelSession(t, base)
	a.showPanelFolder()
	waitFor(t, updates)()
	v = ui.NewTester(a.draw, 1060, 720)
	checkSelection(t, v, &a.panel, path)
	checkColumnOrder(t, v.Texts(), "投稿日", "動画ID", "動画名", "動画時間")
	checkColumnOrder(t, v.Texts(), "20240301", "sm987654321", "雲の旅 Part 12", "4-02")
	if texts := v.Texts(); slices.Contains(texts, "星空制作部") || !slices.Contains(texts, "4-02") || slices.Contains(texts, windowsColumnSample) {
		t.Fatalf("hidden author after restart: %v", texts)
	}
	toggleFileColumn(t, v, "投稿者名", false)
	checkColumnOrder(t, v.Texts(), "投稿日", "動画ID", "投稿者名", "動画名", "動画時間")
	checkColumnOrder(t, v.Texts(), "20240301", "sm987654321", "星空制作部", "雲の旅 Part 12", "4-02")
	checkSelection(t, v, &a.panel, path)
}

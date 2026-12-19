package main

import (
	"slices"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Tester.Focused also counts ancestors. The player itself receives
// initial focus, so check the individual accessible control here.
func controlFocused(view *ui.Tester, name string) bool {
	item, ok := view.Access(name)
	return ok && item.Focused
}

func tabToControl(t *testing.T, view *ui.Tester, name string) {
	t.Helper()
	for range 20 {
		if controlFocused(view, name) {
			return
		}
		view.Key(0, ui.KeyTab)
	}
	t.Fatalf("cannot reach %q by Tab", name)
}

func chooseMenu(t *testing.T, view *ui.Tester, name string) {
	t.Helper()
	click(t, view, "メニュー")
	if err := view.ChooseMenuItem(name); err != nil {
		t.Fatalf("choose %q: %v (menu %q)", name, err, view.Menu())
	}
}

func hasMenuItem(t *testing.T, view *ui.Tester, name string) bool {
	t.Helper()
	view.Key(ui.Shift, ui.KeyF10)
	items := view.Menu()
	if len(items) == 0 {
		t.Fatal("Shift+F10 did not open a menu")
	}
	view.Key(0, ui.KeyEscape)
	return slices.Contains(items, name)
}

// Navigate the real menu, including disabled items as appropriate for
// the platform. Check the item with accessibility focus before choosing.
func keyboardMenu(t *testing.T, view *ui.Tester, name string, key ui.Key) {
	t.Helper()
	view.Key(0, ui.KeyContextMenu)
	for range view.Menu() {
		if item, ok := view.Access(name); ok && item.Focused && !item.Offscreen {
			view.Key(0, key)
			return
		}
		view.Key(0, ui.KeyDown)
	}
	t.Fatalf("cannot reach %q by keyboard, menu %q", name, view.Menu())
}

func TestPlayerMenuFocusAndPlayback(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "動画.mp4", false)
	p := a.current
	p.cues = seekCues(5000)
	view := ui.NewTester(a.draw, 1060, 720)
	for _, name := range []string{"動画ID", "コメント取得", "コメントを開く", "コメント一覧・NGユーザー",
		"バージョン情報", "設定", "オフラインモード", "本文フィルター", "文字サイズ 26", "速度を編集"} {
		if _, ok := view.Access(name); ok {
			t.Fatalf("secondary control on the main screen: %s", name)
		}
	}
	view.Key(ui.Shift, ui.KeyF10) // no prior click or Tab
	items := view.Menu()
	for _, name := range []string{"動画を開く", "コメントを開く", "動画IDを指定", "コメント一覧・NGユーザー",
		"バージョン情報", "設定", "オフラインモード", "本文フィルター", "文字サイズ 26", "速度を編集", "全画面"} {
		if !slices.Contains(items, name) {
			t.Fatalf("missing %q in %q", name, items)
		}
	}
	view.Key(0, ui.KeyM)
	view.Advance(time.Second)
	view.Frame()
	if a.muted || !p.stream.Playing() || p.stream.Position() != time.Second || p.danmaku.Last != 1000 {
		t.Fatal("menu leaked a shortcut or stopped playback")
	}
	view.Key(0, ui.KeyEscape)
	if len(view.Menu()) != 0 {
		t.Fatal("Escape did not dismiss the menu")
	}
	tabToControl(t, view, "再生位置")
	view.RightClickAt(960, 520)
	if !slices.Equal(items, view.Menu()) {
		t.Fatalf("secondary click gave %q, keyboard %q", view.Menu(), items)
	}
	view.SetSize(640, 400)
	view.SetScale(1.5)
	view.Key(0, ui.KeyEnd)
	if item, ok := view.Access("全画面"); !ok || !item.Focused || item.Offscreen ||
		item.Bounds.X+item.Bounds.W > 640 || item.Bounds.Y+item.Bounds.H > 400 {
		t.Fatalf("inaccessible after resize: %+v", item)
	}
	view.Key(0, ui.KeyEscape)
	if !controlFocused(view, "再生位置") || !p.stream.Playing() || p.stream.Position() != time.Second {
		t.Fatal("right click, menu navigation or Escape moved the underlying slider")
	}
	keyboardMenu(t, view, "動画IDを指定", ui.KeyEnter)
	if !controlFocused(view, "動画ID") {
		t.Fatal("ID field did not take focus while playing")
	}
	view.Key(0, ui.KeyEscape)
	if !controlFocused(view, "メニュー") || !p.stream.Playing() {
		t.Fatal("canceling from the seek slider while playing lost focus or stopped playback")
	}
	view.Key(0, ui.KeyContextMenu)
	if !slices.Equal(items, view.Menu()) {
		t.Fatalf("Menu key gave %q", view.Menu())
	}
	view.ClickAt(480, 200) // outside the menu, on the picture
	if len(view.Menu()) != 0 || !p.stream.Playing() {
		t.Fatal("outside click leaked through to the movie or left the menu open")
	}
	view.ClickAt(480, 200)
	if !p.stream.Paused() {
		t.Fatal("ordinary video click was lost after menu dismissal")
	}
	keyboardMenu(t, view, "動画IDを指定", ui.KeyEnter)
	if !controlFocused(view, "動画ID") {
		t.Fatalf("ID field did not take focus: %q", view.Texts())
	}
	view.Type("m 9")
	view.Key(0, ui.KeyEnter)
	if !view.HasText(errInvalidID.Error()) {
		t.Fatal("invalid ID not reported in editor")
	}
	view.Key(0, ui.KeyEscape)
	if view.HasText(errInvalidID.Error()) || !view.HasText("ID なし・ローカル再生") {
		t.Fatal("canceled ID edit replaced the current status")
	}
	if !controlFocused(view, "メニュー") || !p.stream.Paused() || a.muted || p.pending != nil || p.id != "" {
		t.Fatal("canceling an ID edit did not return safely to the menu trigger")
	}
	view.Key(0, ui.KeySpace)
	if !slices.Equal(items, view.Menu()) || !p.stream.Paused() {
		t.Fatal("menu button Space did not open the same menu")
	}
	view.Key(0, ui.KeyTab)
	if len(view.Menu()) != 0 || !controlFocused(view, "メニュー") {
		t.Fatal("Tab did not return focus to the menu trigger")
	}
}

func TestPlayerMenuReactivation(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "動画.mp4", true)
	view := ui.NewTester(a.draw, 1060, 720)
	view.RightClickAt(960, 520)
	if !slices.Contains(view.Menu(), "設定") {
		t.Fatal("missing settings on right click")
	}
	view.SetWindowActive(false)
	if button, ok := view.Access("メニュー"); !ok || button.Role != ui.RoleMenuButton || len(view.Menu()) != 0 {
		t.Fatalf("lost the menu trigger or left its panel open during deactivation: %+v", button)
	}
	view.SetWindowActive(true)
	if len(view.Menu()) != 0 {
		t.Fatal("previous menu reappeared on activation")
	}
	chooseMenu(t, view, "設定")
	if a.preferences == nil {
		t.Fatal("could not open settings on return to player")
	}
}

func TestPlayerMenuSwitchAndError(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.demoPath = "sync.mp4"
	view := ui.NewTester(a.draw, 640, 400)
	if !hasMenuItem(t, view, "同期デモ") || hasMenuItem(t, view, "コメントを開く") {
		t.Fatal("inappropriate startup menu")
	}
	a.replace(testStream(t), "movie.mp4", false)
	view.Frame()
	view.RightClickAt(320, 200)
	a.replace(testStream(t), "demo.mp4", true)
	view.Frame()
	if len(view.Menu()) != 0 || hasMenuItem(t, view, "コメントを開く") {
		t.Fatal("a video switch retained the old movie's menu")
	}
	original := a.current.viewport
	a.openSelection([]string{"bad.webm"})
	view.Frame()
	if original.H <= 0 || original != a.current.viewport || !view.HasText(a.current.file) || !view.HasText(errInvalidFile.Error()) {
		t.Fatalf("rejected switch: viewport %+v -> %+v, controls %q", original, a.current.viewport, view.Texts())
	}
	a.current.stream.Close()
	a.message = ""
	a.current = &playback{failure: "動画を再生できません"}
	view.Frame()
	if !view.HasText(a.current.failure) || !hasMenuItem(t, view, offlineControl) ||
		!hasMenuItem(t, view, "動画を開く") || hasMenuItem(t, view, "コメントを開く") {
		t.Fatal("the failed player lost its status or recovery actions")
	}
}

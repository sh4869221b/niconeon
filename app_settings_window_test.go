package main

import (
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const settingsTestWidth, settingsTestHeight = 464, 540

// Use separate UI contexts for the two windows. The packaged test also
// checks Win32 ownership, native focus and destruction.
func settingsView(t *testing.T, a *application, player *ui.Tester) *ui.Tester {
	t.Helper()
	if a.preferences == nil || len(player.Menu()) != 0 {
		t.Fatal("the menu did not open settings")
	}
	for _, name := range []string{"弾幕を表示", "標準文字サイズ", "追加する速度"} {
		if _, ok := player.Access(name); ok {
			t.Fatalf("settings control %q embedded in the player", name)
		}
	}
	editor := ui.NewTester(a.drawSettingsWindow, settingsTestWidth, settingsTestHeight)
	editor.SetScale(1.5)
	return editor
}

func dismissSettings(t *testing.T, a *application, player, editor *ui.Tester) {
	t.Helper()
	editor.Key(0, ui.KeyEscape)
	player.Frame()
	if a.preferences != nil || !controlFocused(player, "メニュー") {
		t.Fatal("Escape did not close settings and return to the player menu button")
	}
}

func editSetting(t *testing.T, a *application, player *ui.Tester, menu, draft, action string) {
	t.Helper()
	chooseMenu(t, player, menu)
	editor := settingsView(t, a, player)
	if draft != "" {
		editor.Type(draft)
	}
	// The scrollable settings page can exceed the viewport, especially
	// with a wrapped source error and larger fallback fonts.
	if item, ok := editor.Access(action); ok && item.Offscreen {
		tabToControl(t, editor, action)
	}
	click(t, editor, action)
	dismissSettings(t, a, player, editor)
}

func TestSettingsWindowSharedChanges(t *testing.T) {
	a := newApplication()
	defer a.close()
	updates := make(chan func(), 8)
	a.post = func(f func()) { updates <- f }
	var writes []playerSettings
	a.settings.save = func(v playerSettings) error {
		writes = append(writes, v)
		return nil
	}
	player := ui.NewTester(a.draw, 640, 400)
	keyboardMenu(t, player, "設定", ui.KeyEnter)
	editor := settingsView(t, a, player)
	first := a.preferences
	if !controlFocused(editor, "弾幕を表示") || a.settings.queue != nil {
		t.Fatal("opening settings without a movie lost focus or saved a preference")
	}
	if _, ok := editor.Access("追加する速度"); ok {
		t.Fatal("speed editor available without a source")
	}
	editor.Key(0, ui.KeySpace)
	waitFor(t, updates)()
	click(t, editor, "オフラインモード")
	waitFor(t, updates)()
	a.replace(testStream(t), "A.mp4", true)
	player.Frame()
	editor.Frame()
	p := a.current
	if p.visible || !a.settings.values.Offline || !p.stream.Playing() {
		t.Fatal("opening the first movie ignored settings")
	}
	click(t, player, "弾幕")
	waitFor(t, updates)()
	editor.Frame()
	if box, ok := editor.Access("弾幕を表示"); !ok || !box.Checked {
		t.Fatal("player visibility did not reach the open settings window")
	}
	chooseMenu(t, player, "文字サイズ 26")
	editor.Frame()
	editor.Type("39")
	chooseMenu(t, player, "設定")
	editor.Frame()
	if field, ok := editor.Access("標準文字サイズ"); !ok || field.Value != "39" || first != a.preferences {
		t.Fatalf("reopening settings replaced the window or the draft: %+v", field)
	}
	click(t, player, "再生速度")
	click(t, player, "2×")
	waitFor(t, updates)()
	editor.Frame()
	editor.Key(0, ui.KeyM)
	player.Advance(time.Second)
	player.Frame()
	if a.muted || !p.stream.Playing() || p.stream.Position() != 2*time.Second || p.danmaku.last != 2000 {
		t.Fatal("settings keys reached the player or interrupted 2× playback")
	}
	click(t, editor, "適用")
	waitFor(t, updates)()
	player.Frame()
	if p.danmaku.fontSize != 39 || p.stream.Rate() != 2 || !p.visible || !a.settings.values.Offline {
		t.Fatal("applying a draft overwrote a newer player setting")
	}
	click(t, editor, "適用")
	dismissSettings(t, a, player, editor)
	chooseMenu(t, player, "設定")
	editor = settingsView(t, a, player)
	if field, ok := editor.Access("標準文字サイズ"); !ok || field.Value != "39" || first == a.preferences {
		t.Fatalf("fresh settings did not use the applied size: %+v", field)
	}
	click(t, editor, "閉じる")
	player.Frame()
	if a.preferences != nil || !controlFocused(player, "メニュー") {
		t.Fatal("Close did not return to the player")
	}
	a.close()
	if err := a.settings.waitForSave(time.Second); err != nil || len(writes) != 5 ||
		!writes[0].DanmakuHidden || !writes[1].Offline || writes[2].DanmakuHidden ||
		writes[3].PlaybackRatePercent != 200 || writes[4].DanmakuFontSize != 39 {
		t.Fatalf("expected one save per change: %v %+v", err, writes)
	}
}

func TestSettingsWindowSpeedAndSourceSwitch(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.settings.values.PlaybackRatePercent = 200
	a.replace(testStream(t), "A.mp4", true)
	// As in TestRejectedInitialRate, force just this source to reject
	// the initial speed. Both windows must show the actual speed.
	old := a.current
	old.pendingRate = -1
	player := ui.NewTester(a.draw, 640, 400)
	click(t, player, "一時停止")
	chooseMenu(t, player, "設定")
	editor := settingsView(t, a, player)
	first := a.preferences
	if sel, ok := editor.Access("設定の再生速度"); !ok || sel.Value != "1×" ||
		old.rateNotice == "" || !editor.HasText(old.rateNotice) {
		t.Fatalf("initial rate refusal missing: %q", editor.Texts())
	}
	click(t, editor, "設定の再生速度")
	editor.Key(0, ui.KeyEnd)
	editor.Key(0, ui.KeyEscape)
	if a.preferences != first || old.stream.Rate() != 1 || !old.stream.Paused() || a.settings.values.rate() != 2 {
		t.Fatal("Escape in a dropdown escaped settings or changed the speed")
	}
	chooseMenu(t, player, "速度を編集")
	editor.Frame()
	if !controlFocused(editor, "追加する速度") {
		t.Fatal("speed shortcut did not return to the existing settings window")
	}
	editor.Type("1.15")
	a.replace(testStream(t), "B.mp4", true)
	player.Frame()
	editor.Frame()
	p := a.current
	if sel, ok := editor.Access("設定の再生速度"); !ok || sel.Value != "2×" ||
		old.stream != nil || p.rateNotice != "" || p.stream.Rate() != 2 || a.preferences != first {
		t.Fatalf("source switch with settings open: %q", editor.Texts())
	}
	click(t, editor, "追加して適用")
	player.Frame()
	if sel, ok := player.Access("再生速度"); !ok || sel.Value != "1.15×" || !p.stream.Playing() {
		t.Fatal("pending input did not apply to the new source")
	}
	click(t, player, "一時停止")
	at := p.stream.Position()
	click(t, editor, "設定の再生速度")
	editor.Key(0, ui.KeyEnd)
	editor.Key(0, ui.KeyEnter)
	player.Frame()
	if p.stream.Position() != at || !p.stream.Paused() || p.stream.Rate() != 2 || a.settings.values.rate() != 2 {
		t.Fatal("settings speed did not reach the paused player")
	}
	dismissSettings(t, a, player, editor)
}

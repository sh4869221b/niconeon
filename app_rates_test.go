package main

import (
	"errors"
	"reflect"
	"slices"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestRateEditorKeyboard(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "A.mp4", true)
	p := a.current
	p.stream.Pause()
	view := ui.NewTester(a.draw, 640, 400)
	view.SetScale(1.5)
	tabToControl(t, view, "再生速度")
	keyboardMenu(t, view, "速度を編集", ui.KeySpace)
	editor := settingsView(t, a, view)
	if !editor.Focused("追加する速度") {
		t.Fatalf("expected input focus: %q", editor.Texts())
	}
	editor.Type("1.50")
	editor.Key(0, ui.KeyEnter)
	if !editor.HasText(errDuplicateRate.Error()) || p.stream.Rate() != 1 {
		t.Fatalf("duplicate: %q", editor.Texts())
	}
	for _, name := range []string{"追加する速度", "追加して適用", "削除する速度", "削除", "標準に戻す", "閉じる"} {
		if info, ok := editor.Access(name); !ok || info.Offscreen || info.Bounds.W < 15 || info.Bounds.H < 15 || info.Bounds.X+info.Bounds.W > settingsTestWidth || info.Bounds.Y+info.Bounds.H > settingsTestHeight {
			t.Errorf("inaccessible %q: %+v", name, info)
		}
	}
	editor.Key(ui.Ctrl, ui.KeyA)
	editor.Type("1.15")
	editor.Key(0, ui.KeyEnter)
	dismissSettings(t, a, view, editor)
	if !controlFocused(view, "メニュー") || p.stream.Rate() != 1.15 || !p.stream.Paused() {
		t.Fatalf("add while paused: rate %g, focus=%t, paused=%t, %q", p.stream.Rate(), controlFocused(view, "メニュー"), p.stream.Paused(), view.Texts())
	}
	tabToControl(t, view, "再生速度")
	view.Key(0, ui.KeySpace)
	var options []string
	for _, option := range view.AccessAll() {
		if option.Role == ui.RoleOption {
			options = append(options, option.Name)
		}
	}
	if !slices.Equal(options, []string{"0.5×", "0.75×", "1×", "1.15×", "1.25×", "1.5×", "1.75×", "2×"}) {
		t.Fatalf("options: %v (%q)", options, view.Texts())
	}
	view.Key(0, ui.KeyEnd)
	view.Key(0, ui.KeyEnter)
	if p.stream.Rate() != 2 || !p.stream.Paused() {
		t.Fatalf("2× selection: %q", view.Texts())
	}
	keyboardMenu(t, view, "速度を編集", ui.KeyEnter)
	editor = settingsView(t, a, view)
	editor.Key(0, ui.KeyTab)
	editor.Key(0, ui.KeyTab)
	if !editor.Focused("削除する速度") {
		t.Fatalf("expected removal selector focus: %q", editor.Texts())
	}
	editor.Key(0, ui.KeySpace)
	editor.Key(0, ui.KeyHome)
	editor.Key(0, ui.KeyEnter)
	editor.Key(0, ui.KeyTab)
	editor.Key(0, ui.KeySpace)
	dismissSettings(t, a, view, editor)
	if slices.Contains(a.settings.values.RatePresets, 50) || p.stream.Rate() != 2 || !p.stream.Paused() {
		t.Fatalf("delete non-selected speed: %+v %q", a.settings.values, view.Texts())
	}
	editSetting(t, a, view, "速度を編集", "", "標準に戻す")
	if !slices.Equal(a.settings.values.RatePresets, defaultRatePresets()) || p.stream.Rate() != 2 || !p.stream.Paused() {
		t.Fatalf("reset: %+v %q", a.settings.values, view.Texts())
	}
	click(t, view, "再生")
	view.Advance(500 * time.Millisecond)
	view.Frame()
	if p.stream.Position() != time.Second || p.danmaku.last != 1000 {
		t.Fatalf("2× resume: media %v, overlay %d", p.stream.Position(), p.danmaku.last)
	}
}

func TestPresetSaveSnapshots(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "A.mp4", true)
	started, release := make(chan struct{}), make(chan struct{}, 1)
	defer close(release)
	updates := make(chan func(), 2)
	a.post = func(f func()) { updates <- f }
	var writes []playerSettings
	a.settings.save = func(s playerSettings) error {
		if len(writes) == 0 {
			close(started)
			<-release
			writes = append(writes, s)
			return errors.New("first write failed")
		}
		writes = append(writes, s)
		return nil
	}
	view := ui.NewTester(a.draw, 1060, 720)
	editSetting(t, a, view, "速度を編集", "1.15", "追加して適用")
	waitFor(t, started)
	click(t, view, "弾幕")
	editSetting(t, a, view, "速度を編集", "", "削除")
	click(t, view, "再生速度")
	click(t, view, "2×")
	release <- struct{}{}
	waitFor(t, updates)()
	if a.settings.notice != "" || a.settings.writing == nil {
		t.Fatal("stale error changed current save")
	}
	waitFor(t, updates)()
	if len(writes) != 2 || writes[0].DanmakuHidden || !writes[1].DanmakuHidden ||
		!slices.Equal(writes[0].RatePresets, []int{50, 75, 100, 115, 125, 150, 175, 200}) || writes[0].PlaybackRatePercent != 115 ||
		!slices.Equal(writes[1].RatePresets, defaultRatePresets()) || writes[1].PlaybackRatePercent != 200 || a.settings.notice != "" {
		t.Fatalf("writes: %+v, notice=%q", writes, a.settings.notice)
	}
}

func TestEditAfterSourceRefusal(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.settings.values = defaultSettings().withPresets([]int{115, 150})
	a.replace(testStream(t), "A.mp4", true)
	// As in TestRejectedInitialRate, force rejection on this source only.
	p := a.current
	p.pendingRate = -1
	view := ui.NewTester(a.draw, 640, 400)
	chooseMenu(t, view, "速度を編集")
	editor := settingsView(t, a, view)
	click(t, editor, "削除する速度")
	click(t, editor, "1.5×")
	click(t, editor, "削除")
	dismissSettings(t, a, view, editor)
	selector, ok := view.Access("再生速度")
	if !ok || selector.Value != "1×" || p.stream.Rate() != 1 || p.rateNotice == "" ||
		a.settings.values.rate() != 1.15 || !slices.Equal(a.settings.values.RatePresets, []int{115}) {
		t.Fatalf("unrelated deletion changed actual or preferred rate: %q, %+v", view.Texts(), a.settings.values)
	}
	editSetting(t, a, view, "速度を編集", "", "標準に戻す")
	if p.stream.Rate() != 1 || p.rateNotice != "" || !reflect.DeepEqual(a.settings.values, defaultSettings()) {
		t.Fatalf("reset did not reconcile the preference and playback: %q", view.Texts())
	}
}

func TestRateEditRejected(t *testing.T) {
	factory := defaultSettings()
	custom, err := factory.addRate("1.15")
	if err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct{ before, after playerSettings }{{factory, custom}, {custom, factory}} {
		a := newApplication()
		defer a.close()
		a.settings.values = tc.before
		a.replace(testStream(t), "A.mp4", true)
		a.current.applyPendingRate()
		a.candidate = &playback{stream: testStream(t), pendingRate: tc.before.rate()}
		a.settings.save = func(playerSettings) error { return nil }
		a.post = func(func()) {}
		// Closing the decoder forces TrySetRate to reject a valid, positive
		// request on both add and fallback. Neither may publish a change.
		a.current.stream.Close()
		if a.commitRates(tc.after, false) || !reflect.DeepEqual(a.settings.values, tc.before) || a.current.rateNotice == "" ||
			a.current.stream.Rate() != tc.before.rate() || a.candidate.pendingRate != tc.before.rate() || a.settings.queue != nil {
			t.Fatalf("rejected edit %g× to %g× leaked state: %+v", tc.before.rate(), tc.after.rate(), a.settings.values)
		}
	}
}

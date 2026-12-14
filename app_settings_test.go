package main

import (
	"errors"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func isolatedSettingsPath(t *testing.T) string {
	t.Helper()
	root := filepath.Join(t.TempDir(), "設定 テスト")
	t.Setenv("APPDATA", root)
	t.Setenv("LOCALAPPDATA", t.TempDir())
	t.Setenv("XDG_CONFIG_HOME", root)
	t.Setenv("HOME", root)
	dir, err := os.UserConfigDir()
	rel, relErr := filepath.Rel(root, dir)
	if err != nil || relErr != nil || !filepath.IsLocal(rel) {
		t.Fatal("expected an isolated configuration directory")
	}
	return filepath.Join(dir, "NiconeonMyGo", "settings.json")
}

func TestSettingsNoticeDuringPlayback(t *testing.T) {
	path := isolatedSettingsPath(t)
	const body = `{"volumePercent":95,"version":2}`
	writeSettingsFixture(t, path, body)
	a := newApplication()
	defer a.close()
	a.loadSettings()
	view := ui.NewTester(a.draw, 640, 400)
	if !view.HasText(settingsLoadNotice) || !view.HasText("動画を開く") {
		t.Fatalf("initial screen: %q", view.Texts())
	}
	a.replace(testStream(t), "サンプル.mp4", true)
	view.Frame()
	a.openSelection([]string{"bad.webm"})
	view.Frame()
	p := a.current
	if !view.HasText(settingsLoadNotice) || !view.HasText(a.message) || a.message == "" ||
		p.stream.Volume() != 0.5 || p.stream.Rate() != 1 || p.stream.Muted() || !p.visible {
		t.Fatalf("lost notice, controls or safe defaults: %q", view.Texts())
	}
	click(t, view, "一時停止")
	click(t, view, "再生速度")
	click(t, view, "2×")
	view.Advance(time.Second)
	if !p.stream.Paused() || p.stream.Rate() != 2 || a.settings.queue != nil || !view.HasText(settingsLoadNotice) {
		t.Fatal("saving during recovery changed the player")
	}
	click(t, view, "再生")
	view.Advance(time.Second)
	view.Frame()
	if !p.stream.Playing() || p.stream.Position() < time.Second || len(p.danmaku.active) == 0 {
		t.Fatal("video or overlay stopped")
	}
	checkSettingsFile(t, path, body)
}

func TestSettingsSaveCompletion(t *testing.T) {
	path := isolatedSettingsPath(t)
	a := newApplication()
	defer a.close()
	a.loadSettings()
	updates := make(chan func(), 2)
	a.post = func(f func()) { updates <- f }
	a.replace(testStream(t), "sample.mp4", true)
	view := ui.NewTester(a.draw, 640, 400)
	values := defaultSettings()
	for _, volume := range []int{10, 20, 35} {
		values.VolumePercent = volume
		a.saveSettings(values)
	}
	for a.settings.writing != nil {
		waitFor(t, updates)()
	}
	if a.settings.notice != "" {
		t.Fatal("latest write did not complete")
	}
	b := newApplication()
	b.loadSettings()
	if b.volume != 0.35 || b.settings.notice != "" {
		t.Fatalf("restart: volume=%g, notice=%q", b.volume, b.settings.notice)
	}
	b.close()
	const unexpected = "corrupt"
	writeSettingsFixture(t, path, unexpected)
	a.saveSettings(defaultSettings())
	click(t, view, "一時停止")
	for i := 0; i < 20 && !view.Focused("再生速度"); i++ {
		view.Key(0, ui.KeyTab)
	}
	if !view.Focused("再生速度") {
		t.Fatal("could not focus the rate selector")
	}
	waitFor(t, updates)()
	view.Frame()
	if !a.current.stream.Paused() || !view.HasText(settingsSaveNotice) || !view.Focused("再生速度") {
		t.Fatalf("write failure lost pause, notification or keyboard focus: %q", view.Texts())
	}
	click(t, view, "再生")
	checkSettingsFile(t, path, unexpected)
	a.close()
	if err := a.settings.waitForSave(time.Second); !errors.Is(err, errSettingsChanged) {
		t.Fatalf("expected a failed replacement on exit, got %v", err)
	}
}

func TestRateSaveWhileClosing(t *testing.T) {
	path := isolatedSettingsPath(t)
	writeSettingsFixture(t, path, `{"version":1,"volumePercent":37}`)
	a := newApplication()
	a.loadSettings()
	defer a.close()

	// Hold the first write until the window has closed. No UI callbacks
	// will be processed while the writer drains the last selection.
	started, release := make(chan struct{}), make(chan struct{}, 1)
	defer close(release)
	save := a.settings.save
	var writes []int
	a.settings.save = func(values playerSettings) error {
		writes = append(writes, values.PlaybackRatePercent)
		if len(writes) == 1 {
			close(started)
			<-release
		}
		return save(values)
	}
	updates := make(chan func(), 4)
	a.post = func(f func()) { updates <- f }
	a.replace(testStream(t), "A.mp4", true)
	view := ui.NewTester(a.draw, 1060, 720)
	selectRate := func(label string) {
		t.Helper()
		click(t, view, "再生速度")
		click(t, view, label)
	}
	selectRate("2×")
	waitFor(t, started)
	click(t, view, "一時停止")
	a.volume = 0.12
	a.applyAudio(a.current.stream)
	selectRate("1×")
	selectRate("1.5×")
	if !a.current.stream.Paused() || a.current.stream.Rate() != 1.5 {
		t.Fatal("the blocked save prevented a paused rate change")
	}
	a.close()
	if err := a.settings.waitForSave(20 * time.Millisecond); err != errSettingsTimeout {
		t.Fatalf("expected a pending write, got %v", err)
	}
	release <- struct{}{}
	if err := a.settings.waitForSave(5 * time.Second); err != nil {
		t.Fatal(err)
	}
	if len(writes) != 2 || writes[0] != 200 || writes[1] != 150 {
		t.Fatalf("unexpected writes: %v", writes)
	}
	for len(updates) > 0 {
		(<-updates)()
	}
	b := newApplication()
	b.loadSettings()
	defer b.close()
	b.replace(testStream(t), "B.mp4", true)
	view = ui.NewTester(b.draw, 1060, 720)
	selector, ok := view.Access("再生速度")
	if s := b.current.stream; !ok || selector.Value != "1.5×" || s.Rate() != 1.5 || s.Volume() != 0.37 {
		t.Fatalf("restart: %q, rate=%g, volume=%g", selector.Value, s.Rate(), s.Volume())
	}
	click(t, view, "一時停止")
	click(t, view, "再生")
	view.Advance(time.Second)
	view.Frame()
	if b.current.stream.Position() != 1500*time.Millisecond || b.current.danmaku.last != 1500 {
		t.Fatal("restored rate did not reach both clocks")
	}
	b.replace(testStream(t), "C.mp4", true)
	view.Frame()
	if b.current.stream.Rate() != 1.5 || b.settings.queue != nil {
		t.Fatal("automatic reapplication lost the rate or started a save")
	}
	t.Logf("held first save past close, pending then saved %v%% without UI callbacks, restarted at %s and 37%% volume", writes, selector.Value)
}

package main

import (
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
	a.saveSettings(defaultSettings())
	view.Advance(time.Second)
	if !p.stream.Paused() || !view.HasText(settingsLoadNotice) {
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
	waitFor(t, updates)()
	waitFor(t, updates)()
	if a.settings.writing || a.settings.notice != "" {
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
	waitFor(t, updates)()
	view.Frame()
	if !a.current.stream.Paused() || !view.HasText(settingsSaveNotice) {
		t.Fatalf("write failure changed pause state or hid notification: %q", view.Texts())
	}
	click(t, view, "再生")
	checkSettingsFile(t, path, unexpected)
}

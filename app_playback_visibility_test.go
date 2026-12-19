package main

import (
	"image"
	"io"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

type shortMovie struct{ sent bool }

func (m *shortMovie) Next() (ui.VideoFrame, error) {
	if m.sent {
		return ui.VideoFrame{}, io.EOF
	}
	m.sent = true
	return ui.VideoFrame{Image: image.NewRGBA(image.Rect(0, 0, 64, 36)), Duration: time.Second}, nil
}
func (m *shortMovie) Rewind() error         { m.sent = false; return nil }
func (*shortMovie) Duration() time.Duration { return time.Second }

func finishMovie(t *testing.T, v *ui.Tester, p *playback) {
	t.Helper()
	v.Advance(2 * time.Second)
	for deadline := time.Now().Add(3 * time.Second); !p.stream.Ended(); {
		if time.Now().After(deadline) {
			t.Fatal("decoder did not reach EOF")
		}
		time.Sleep(time.Millisecond)
		v.Frame()
	}
	v.Frame()
}

func TestPanelPlaybackVisibility(t *testing.T) {
	a, v, updates := listedPlayer(t, "A.mp4", "B.mp4")
	a.openVideo = func(string) (*ui.VideoPlayer, error) { return ui.NewVideoPlayer(&shortMovie{}) }
	a.settings.values.ClosePanelOnStart, a.settings.values.OpenPanelOnEnd = true, true
	a.panel.width = 310
	click(t, v, "ファイル A.mp4")
	l, dir := a.panel.list, a.panel.dir
	v.Key(0, ui.KeyEnter)
	if !a.panel.open {
		t.Fatal("closed before starting")
	}
	waitFor(t, updates)()
	v.Frame()
	if a.panel.open || !a.current.stream.Playing() {
		t.Fatal("did not hide on start")
	}
	click(t, v, "一時停止")
	if a.panel.open {
		t.Fatal("opened on pause")
	}
	chooseMenu(t, v, "ファイルパネル")
	click(t, v, "再生")
	if !a.panel.open || a.panel.list != l || l.selected.Len() != 1 {
		t.Fatal("manual reopen or resume lost the visit")
	}
	click(t, v, "ファイル B.mp4")
	v.Key(0, ui.KeyEnter)
	waitFor(t, updates)()
	v.Frame()
	if a.panel.open {
		t.Fatal("switch did not close panel")
	}
	finishMovie(t, v, a.current)
	if !a.panel.open || a.panel.list != l || a.panel.width != 310 || a.panel.dir != dir || !l.selected.Has(a.panel.rows[1].path) {
		t.Fatal("EOF did not restore the panel")
	}
	chooseMenu(t, v, "ファイルパネル")
	v.Frame()
	if a.panel.open {
		t.Fatal("EOF reopened panel twice")
	}
}

func TestAutoFullScreenSession(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.settings.values.AutoFullScreen = true
	updates := make(chan func(), 4)
	a.post = func(f func()) { updates <- f }
	a.replace(testStream(t), "A.mp4", false)
	v := ui.NewTester(a.draw, 1060, 720)
	if !a.autoFullScreen {
		t.Fatal("missing automatic start")
	}
	click(t, v, "一時停止")
	if !a.autoFullScreen {
		t.Fatal("lost ownership on pause")
	}
	a.setFullScreen(false)
	click(t, v, "再生")
	if a.autoFullScreen {
		t.Fatal("resume overrode manual exit")
	}
	s, err := ui.NewVideoPlayer(&shortMovie{})
	if err != nil {
		t.Fatal(err)
	}
	a.replace(s, "B.mp4", false)
	v.Frame()
	if !a.autoFullScreen {
		t.Fatal("new movie did not enter")
	}
	finishMovie(t, v, a.current)
	if a.autoFullScreen {
		t.Fatal("still automatic at EOF")
	}
	a.replace(testStream(t), "C.mp4", false)
	v.Frame()
	chooseMenu(t, v, "再生終了")
	waitFor(t, updates)()
	v.Frame()
	if a.autoFullScreen || a.current != nil || a.panel.open {
		t.Fatal("explicit stop failed")
	}
}

func TestPlaybackVisibilitySettings(t *testing.T) {
	a := newApplication()
	defer a.close()
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "設定")
	e := ui.NewTester(a.drawSettingsWindow, 496, 820)
	const closePanel = "再生開始時にファイルパネルを閉じる"
	const openPanel = "再生終了時にファイルパネルを開く"
	const full = "再生中だけ自動で全画面にする"
	check := func(name string, checked, disabled bool) {
		t.Helper()
		if item, ok := e.Access(name); !ok || item.Checked != checked || item.Disabled != disabled {
			t.Fatalf("%s: %+v", name, item)
		}
	}
	for _, name := range []string{closePanel, openPanel, full} {
		check(name, false, false)
	}
	click(t, e, closePanel)
	click(t, e, openPanel)
	check(full, false, true)
	dir := t.TempDir()
	store, _, err := openSettings(dir)
	if err != nil {
		t.Fatal(err)
	}
	if err := store.save(a.settings.values); err != nil {
		t.Fatal(err)
	}
	_, values, err := openSettings(dir)
	if err != nil || !values.ClosePanelOnStart || !values.OpenPanelOnEnd || values.AutoFullScreen {
		t.Fatal("panel options did not persist")
	}
	click(t, e, closePanel)
	check(full, false, true)
	click(t, e, openPanel)
	click(t, e, full)
	check(closePanel, false, true)
	check(openPanel, false, true)
	if err := store.save(a.settings.values); err != nil {
		t.Fatal(err)
	}
	_, values, err = openSettings(dir)
	if err != nil || !values.AutoFullScreen || values.ClosePanelOnStart || values.OpenPanelOnEnd {
		t.Fatal("auto full screen did not persist")
	}
	for _, flags := range []string{`"autoFullScreen":true,"openPanelOnEnd":true`, `"autoFullScreen":true,"closePanelOnStart":true`, `"autoFullScreen":false,"autoFullScreen":true`, `"openPanelOnEnd":null`} {
		if _, err := decodeSettings([]byte(`{"version":1,` + flags + `}`)); err == nil {
			t.Fatal(flags)
		}
	}
}

func TestExplicitStopFromVideo(t *testing.T) {
	for _, paused := range []bool{true, false} {
		a := newApplication()
		defer a.close()
		a.settings.values.OpenPanelOnEnd = true
		updates := make(chan func(), 2)
		a.post = func(fn func()) { updates <- fn }
		a.replace(testStream(t), "架空の動画.mp4", false)
		v := ui.NewTester(a.draw, 640, 400)
		if paused {
			click(t, v, "一時停止")
		}
		v.RightClickAt(320, 185)
		if err := v.ChooseMenuItem("再生終了"); err != nil {
			t.Fatal(err)
		}
		waitFor(t, updates)()
		v.Frame()
		if a.current != nil || a.panel.open || a.closed || hasMenuItem(t, v, "再生終了") {
			t.Fatalf("paused=%v, unexpected state", paused)
		}
	}
}

func TestLateStopKeepsNextMovie(t *testing.T) {
	a := newApplication()
	defer a.close()
	updates := make(chan func(), 2)
	a.post = func(fn func()) { updates <- fn }
	a.replace(testStream(t), "前.mp4", true)
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "再生終了")
	a.replace(testStream(t), "次.mp4", true)
	waitFor(t, updates)()
	v.Frame()
	if a.current == nil || a.current.file != "次.mp4" {
		t.Fatal("stopped the replacement")
	}
}

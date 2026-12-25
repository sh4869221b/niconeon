package main

import (
	"encoding/json"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
	"image"
	"testing"
	"time"
)

func TestIndependentDanmakuClock(t *testing.T) {
	v, err := ui.NewVideoPlayer(testVideo{frame: image.NewRGBA(image.Rect(0, 0, 64, 36))})
	if err != nil {
		t.Fatal(err)
	}
	defer v.Close()
	v.SetRate(2)
	cues := makeDanmakuCues([]timedComment{{Body: "時計テスト", VposMs: 1000}})
	builds := 0
	p := &playback{stream: v, visible: true, cues: cues, preparedComments: preparedComments{allCues: cues}}
	w := ui.NewTester(func(c *ui.Context) {
		builds++
		ui.Column(c).Fill().Children(func() { p.drawVideo(c) })
	}, 640, 360)
	w.Advance(100 * time.Millisecond)
	start, mark := p.danmaku.Last, builds
	w.Advance(time.Second / 2)
	if p.danmaku.Last-start < 950 || len(p.danmaku.Active) != 1 || builds != mark {
		t.Fatalf("overlay %d -> %d, active %d, extra video builds %d", start, p.danmaku.Last, len(p.danmaku.Active), builds-mark)
	}
	p.danmakuFPS = 30
	w.Frame()
	last := p.danmaku.Last
	w.Advance(20 * time.Millisecond)
	if p.danmaku.Last != last {
		t.Fatal("advanced before 30 fps deadline")
	}
	w.Advance(20 * time.Millisecond)
	if p.danmaku.Last == last {
		t.Fatal("missed 30 fps deadline")
	}
	v.Pause()
	w.Frame()
	last = p.danmaku.Last
	w.Advance(time.Second / 4)
	if p.danmaku.Last != last || w.FramePending() {
		t.Fatal("paused overlay still animating")
	}
	v.Play()
	p.visible = false
	w.Frame()
	last = p.danmaku.Last
	w.Advance(time.Second / 4)
	if p.danmaku.Last != last || w.FramePending() {
		t.Fatal("hidden overlay still animating")
	}
	p.visible = true
	w.Frame()
	if p.danmaku.Last != v.Position().Milliseconds() {
		t.Fatal("resumed at stale position")
	}
}

func TestDanmakuRateSettings(t *testing.T) {
	for _, fps := range []int{0, 30, 60, 120} {
		settings := defaultSettings()
		settings.DanmakuFPS = fps
		data, err := json.Marshal(settings)
		if err != nil {
			t.Fatal(err)
		}
		got, err := decodeSettings(data)
		if err != nil || got.DanmakuFPS != fps {
			t.Fatal(fps, err)
		}
	}
	for _, value := range []string{"-1", "31", "null", `60,"danmakuFPS":30`} {
		if _, err := decodeSettings([]byte(`{"version":1,"danmakuFPS":` + value + `}`)); err == nil {
			t.Fatal("accepted", value)
		}
	}
}

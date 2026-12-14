package main

import (
	"context"
	"errors"
	"image"
	"strings"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

// Same single-picture decoder as native_player_view_test.go. The MyGo
// player, media clock, seek logic, controls and renderer are real.
type testVideo struct{ frame *image.RGBA }

func (v testVideo) Next() (ui.VideoFrame, error) {
	return ui.VideoFrame{Image: v.frame, Duration: time.Minute}, nil
}
func (testVideo) Rewind() error           { return nil }
func (testVideo) Duration() time.Duration { return time.Minute }

func testStream(t testing.TB) *ui.VideoPlayer {
	t.Helper()
	s, err := ui.NewVideoPlayer(testVideo{image.NewRGBA(image.Rect(0, 0, 64, 36))})
	if err != nil {
		t.Fatal(err)
	}
	return s
}

func waitFor[T any](t *testing.T, ch <-chan T) T {
	t.Helper()
	select {
	case value := <-ch:
		return value
	case <-time.After(5 * time.Second):
		t.Fatal("worker did not respond")
		var zero T
		return zero
	}
}

func click(t *testing.T, view *ui.Tester, text string) {
	t.Helper()
	if err := view.Click(text); err != nil {
		t.Fatalf("click %q: %v (visible %q)", text, err, view.Texts())
	}
}

func TestPlayerClockAndControls(t *testing.T) {
	app := newApplication()
	defer app.close()
	s := testStream(t)
	app.replace(s, "日本語のテスト.mp4", false)
	p := app.current
	p.cues = makeDanmakuCues([]timedComment{
		{Body: "SHOW", VposMs: 1000, Commands: []string{"ue", "red", "big"}},
		{Body: "MOVE", VposMs: 2500, Commands: []string{"cyan"}},
		{Body: "LATER", VposMs: 5000, Commands: []string{"shita", "green"}},
	})
	view := ui.NewTesterWith(app.draw, 800, 500, ui.TesterOptions{Now: time.Unix(1, 0)})
	check := func(ms int64, active ...string) {
		t.Helper()
		view.Frame()
		if s.Position().Milliseconds() != ms || p.danmaku.last != ms || len(p.danmaku.active) != len(active) {
			t.Fatalf("want %d ms %q, media=%v overlay=%d active=%+v, viewport=%+v", ms, active, s.Position(), p.danmaku.last, p.danmaku.active, p.viewport)
		}
		for i, body := range active {
			if p.danmaku.active[i].body != body {
				t.Fatalf("%d ms: %d %q, want %q", ms, i, p.danmaku.active[i].body, body)
			}
		}
	}
	check(0)
	view.Advance(time.Second)
	check(1000, "SHOW")
	click(t, view, "一時停止")
	if !s.Paused() {
		t.Fatal("pause did not take effect")
	}
	view.Advance(900 * time.Millisecond)
	check(1000, "SHOW")
	p.seek(2 * time.Second)
	check(2000, "SHOW", "MOVE")
	click(t, view, "弾幕")
	if p.visible {
		t.Fatal("overlay still enabled")
	}
	click(t, view, "弾幕")
	check(2000, "SHOW", "MOVE")
	if !s.Paused() {
		t.Fatal("seek or overlay resumed playback")
	}
	click(t, view, "再生")
	view.Frame()
	view.Advance(500 * time.Millisecond)
	check(2500, "SHOW", "MOVE")
	x1 := p.danmaku.active[1].x(p.danmaku.last, p.danmaku.width)
	p.setRate(2)
	view.Frame()
	view.Advance(250 * time.Millisecond)
	check(3000, "SHOW", "MOVE")
	x2 := p.danmaku.active[1].x(p.danmaku.last, p.danmaku.width)
	if x2 >= x1 || s.Rate() != 2 {
		t.Fatal("2× did not advance the scrolling cue")
	}
	view.Advance(1250 * time.Millisecond)
	check(5500, "LATER")
	p.seek(time.Second)
	check(1000, "SHOW")
	view.Advance(750 * time.Millisecond)
	check(2500, "SHOW", "MOVE")
	if x := p.danmaku.active[1].x(p.danmaku.last, p.danmaku.width); x != x1 {
		t.Fatalf("same media time at different rates: %v, %v", x1, x)
	}
	p.setRate(1)
	view.Frame()
	view.Advance(500 * time.Millisecond)
	check(3000, "SHOW", "MOVE")
	view.SetSize(640, 400)
	view.Frame()
	if p.danmaku.height < 120 || p.danmaku.width > 640 {
		t.Fatalf("bad compact layout: %+v", p.viewport)
	}
	for _, label := range []string{"動画ID", "コメント取得", "再生速度", "再生位置", "音量", "弾幕"} {
		if info, ok := view.Access(label); !ok || info.Offscreen || info.Bounds.W < 15 {
			t.Fatalf("control %q not usable: %+v", label, info)
		}
	}
	click(t, view, "消音")
	if !s.Muted() {
		t.Fatal("mute was not applied")
	}
	click(t, view, "消音解除")
	if s.Muted() {
		t.Fatal("unmute failed")
	}
}

func TestManualIDAndOfflineRetry(t *testing.T) {
	app := newApplication()
	defer app.close()
	updates := make(chan func(), 2)
	app.post = func(f func()) { updates <- f }
	calls := make(chan string, 2)
	app.fetch = func(ctx context.Context, id string) ([]danmakuCue, error) {
		calls <- id
		return nil, errors.New("オフライン")
	}
	app.replace(testStream(t), "旅行の記録.mp4", false)
	p := app.current
	view := ui.NewTester(app.draw, 800, 500)
	if !p.editing || p.pending != nil || len(calls) != 0 || !p.stream.Playing() {
		t.Fatal("file without ID should play offline")
	}
	click(t, view, "動画ID")
	view.Type("bad")
	view.Key(0, ui.KeyEnter)
	if p.notice != errInvalidID.Error() || p.pending != nil || len(calls) != 0 {
		t.Fatal("invalid manual ID made a request")
	}
	view.Key(ui.Ctrl, ui.KeyA)
	view.Type("SM9")
	click(t, view, "コメント取得")
	if id := waitFor(t, calls); id != "sm9" {
		t.Fatalf("got %s", id)
	}
	waitFor(t, updates)()
	view.Frame()
	if !p.stream.Playing() || !view.HasText("オフライン") {
		t.Fatalf("local playback affected by failure: %q", view.Texts())
	}
	app.fetch = func(ctx context.Context, id string) ([]danmakuCue, error) {
		return demoCues(), nil
	}
	click(t, view, "再取得")
	waitFor(t, updates)()
	view.Frame()
	if !p.stream.Playing() || p.pending != nil || len(p.cues) == 0 || len(p.danmaku.active) == 0 {
		t.Fatal("retry did not display cues")
	}
}

func TestVideoSwitchAndLateReplies(t *testing.T) {
	app := newApplication()
	defer app.close()
	updates := make(chan func(), 4)
	app.post = func(f func()) { updates <- f }
	started := make(chan string, 2)
	cancelled := make(chan struct{})
	app.fetch = func(ctx context.Context, id string) ([]danmakuCue, error) {
		started <- id
		if id == "so12" {
			<-ctx.Done()
			close(cancelled)
		}
		return []danmakuCue{{body: id, start: 0, end: 10000, style: parseCommentStyle(nil)}}, nil
	}
	app.replace(testStream(t), "前 [sm9].mp4", false)
	old := app.current
	view := ui.NewTester(app.draw, 800, 500)
	if id := waitFor(t, started); id != "sm9" {
		t.Fatal(id)
	}
	stale := waitFor(t, updates)
	app.replace(testStream(t), "次 [so12].mp4", false)
	view.Frame()
	if id := waitFor(t, started); id != "so12" {
		t.Fatal(id)
	}
	stale()
	if old.pending != nil || old.stream != nil || len(old.cues) != 0 || len(app.current.cues) != 0 {
		t.Fatal("queued result escaped its session")
	}
	app.replace(testStream(t), "別の動画.mp4", false)
	view.Frame()
	waitFor(t, cancelled)
	waitFor(t, updates)()
	current := app.current
	if current.pending != nil || current.id != "" || len(current.cues) != 0 || !current.stream.Playing() {
		t.Fatal("cancelled result contaminated the next video")
	}
	current.request("sm1", app.fetch, app.post)
	stale = waitFor(t, updates)
	current.request("nm2", app.fetch, app.post)
	waitFor(t, updates)()
	stale()
	view.Frame()
	if len(current.cues) != 1 || current.cues[0].body != "nm2" || current.id != "nm2" {
		t.Fatal("late manual lookup won")
	}
	app.openSelection(nil)
	app.openSelection([]string{"a.mp4", "b.mp4"})
	app.openSelection([]string{"https://example.invalid/unsupported.mp4"})
	if app.current != current || current.stream == nil || !current.stream.Playing() {
		t.Fatal("cancelled picker or invalid drop interrupted playback")
	}
	app.replace(testStream(t), "[sm9].mp4", true)
	view.Frame()
	if app.current.autoFetch || app.current.pending != nil || !strings.Contains(app.current.notice, "合成") || len(app.current.cues) != 12 {
		t.Fatal("offline demo contacted the network or lost its cues")
	}
}

func TestCloseCancelsPending(t *testing.T) {
	app := newApplication()
	updates := make(chan func(), 1)
	app.post = func(f func()) { updates <- f }
	started := make(chan struct{})
	app.fetch = func(ctx context.Context, id string) ([]danmakuCue, error) {
		close(started)
		<-ctx.Done()
		return nil, ctx.Err()
	}
	app.replace(testStream(t), "nm9.mp4", false)
	ui.NewTester(app.draw, 800, 500)
	waitFor(t, started)
	app.close()
	waitFor(t, updates)()
	if !app.closed || app.current != nil {
		t.Fatal("closed player was reactivated")
	}
}

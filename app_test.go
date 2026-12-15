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
	for _, label := range []string{"開く", "一時停止", "再生速度", "再生位置", "消音", "音量", "弾幕", "メニュー"} {
		if info, ok := view.Access(label); !ok || info.Offscreen || info.Bounds.W < 15 {
			t.Fatalf("control %q not usable: %+v", label, info)
		}
	}
	click(t, view, "消音")
	if !s.Muted() {
		t.Fatal("mute was not applied")
	}
	view.SetPreferences(ui.Preferences{ReduceMotion: true})
	if !app.muted || s.Muted() || s.Volume() != 0 || app.volume != 0.5 {
		t.Fatal("reduced motion should silence the output without holding the video")
	}
	view.SetPreferences(ui.Preferences{})
	if !app.muted || !s.Muted() || s.Volume() != 0.5 {
		t.Fatal("returning to normal motion lost mute or volume")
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
	app.fetch = func(ctx context.Context, id string) (fetchedComments, error) {
		calls <- id
		return fetchedComments{}, errors.New("オフライン")
	}
	app.replace(testStream(t), "旅行の記録.mp4", false)
	p := app.current
	view := ui.NewTester(app.draw, 800, 500)
	if p.editing || p.pending != nil || len(calls) != 0 || !p.stream.Playing() {
		t.Fatal("file without ID should play offline")
	}
	chooseMenu(t, view, "動画IDを指定")
	view.Type("bad")
	view.Key(0, ui.KeyEnter)
	if !view.HasText(errInvalidID.Error()) || p.notice != "ID なし・ローカル再生" || p.pending != nil || len(calls) != 0 {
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
	if _, shown := view.Find("オフライン"); !shown || !p.stream.Playing() || !p.visible || app.settings.values.DanmakuHidden {
		t.Fatalf("local playback affected by failure: %q", view.Texts())
	}
	click(t, view, "弾幕")
	click(t, view, "弾幕")
	if _, shown := view.Find("オフライン"); !shown || !hasMenuItem(t, view, "再取得") || p.pending != nil || p.autoFetch || len(calls) != 0 {
		t.Fatal("a visibility change retried or cleared the failed lookup")
	}
	app.fetch = func(ctx context.Context, id string) (fetchedComments, error) {
		return fetchedComments{rows: []timedComment{{Body: "retry", VposMs: 1000}}}, nil
	}
	chooseMenu(t, view, "再取得")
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
	app.fetch = func(ctx context.Context, id string) (fetchedComments, error) {
		started <- id
		if id == "so12" {
			<-ctx.Done()
			close(cancelled)
		}
		return fetchedComments{rows: []timedComment{{Body: id, VposMs: 1000}}}, nil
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
	current.request("sm1", app)
	stale = waitFor(t, updates)
	current.request("nm2", app)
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

func TestSwitchWithHiddenComments(t *testing.T) {
	app := newApplication()
	defer app.close()
	updates := make(chan func(), 1)
	app.post = func(f func()) { updates <- f }
	app.fetch = func(_ context.Context, id string) (fetchedComments, error) {
		return fetchedComments{rows: []timedComment{
			{Body: "expired", Commands: []string{"ue"}},
			{Body: id, VposMs: 5000, Commands: []string{"ue"}},
		}}, nil
	}
	app.replace(testStream(t), "デモ.mp4", true)
	view := ui.NewTester(app.draw, 800, 500)
	click(t, view, "弾幕")
	chooseMenu(t, view, "文字サイズ 26")
	view.Type("39")
	click(t, view, "適用")
	app.openSelection([]string{"bad.webm"})
	view.Frame()
	if app.current.visible || !app.settings.values.DanmakuHidden || app.message == "" {
		t.Fatal("invalid selection changed visibility")
	}
	if !view.HasText(app.message) || !view.HasText(app.current.file) {
		t.Fatal("rejection should show both the error and the active filename")
	}
	app.replace(testStream(t), "非表示 [sm42].mp4", false)
	view.Frame()
	if app.current.visible || app.current.pending != nil || !app.current.autoFetch {
		t.Fatal("switch re-enabled hidden comments or started a lookup")
	}
	click(t, view, "弾幕")
	reply := waitFor(t, updates)
	click(t, view, "弾幕")
	reply()
	view.Frame()
	p := app.current
	if p.visible || !app.settings.values.DanmakuHidden || len(p.danmaku.active) != 0 ||
		p.pending != nil || !view.HasText("コメント 2 件") {
		t.Fatal("a completed request changed visibility or lost its status")
	}
	click(t, view, "一時停止")
	p.seek(5 * time.Second)
	view.Frame()
	click(t, view, "弾幕")
	view.Frame()
	checkSeekRows(t, p, 5*time.Second, 1)
	if p.danmaku.active[0].body != "sm42" || p.danmaku.active[0].fontSize != 39*p.danmaku.height/360 ||
		p.pending != nil || !p.stream.Paused() || p.stream.Position() != 5*time.Second {
		t.Fatal("showing comments did not use the new file's cues and paused time")
	}
}

func TestCloseCancelsPending(t *testing.T) {
	app := newApplication()
	updates := make(chan func(), 1)
	app.post = func(f func()) { updates <- f }
	started := make(chan struct{})
	app.fetch = func(ctx context.Context, id string) (fetchedComments, error) {
		close(started)
		<-ctx.Done()
		return fetchedComments{}, ctx.Err()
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

func TestNativePlayerStartupTimeout(t *testing.T) {
	type startup struct{ current, failed *playback }
	newView := func() (*ui.Tester, *startup) {
		state := &startup{}
		view := ui.NewTester(func(c *ui.Context) {
			if n := state.current; n != nil && n.startExpired(c) {
				state.failed, state.current = n, nil
			}
		}, 320, 240)
		return view, state
	}
	t.Run("initially minimized and repeatedly restored", func(t *testing.T) {
		view, state := newView()
		view.SetWindowHidden(true)
		player := &playback{}
		state.current = player
		view.Frame()
		view.Advance(time.Minute)
		view.SetWindowHidden(false)
		view.Advance(6 * time.Second)
		view.SetWindowHidden(true)
		view.Advance(time.Minute)
		view.SetWindowHidden(false)
		view.Advance(4 * time.Second)
		view.SetWindowHidden(true)
		view.Advance(time.Minute)
		view.SetWindowHidden(false)
		view.Advance(10*time.Second - time.Millisecond)
		if state.failed != nil {
			t.Fatal("startup expired before 20 visible seconds")
		}
		view.Advance(time.Millisecond)
		if state.failed != player {
			t.Fatal("a visible stalled startup did not expire after using its remaining allowance")
		}
	})
	t.Run("hidden notification at deadline", func(t *testing.T) {
		view, state := newView()
		player := &playback{startDeadline: time.Microsecond}
		state.current = player
		view.Frame()
		// Frame timers dispatch at least one millisecond after arming. Make
		// the hide event reach the view at the deadline while the wake is pending.
		view.Advance(time.Microsecond)
		view.SetWindowHidden(true)
		view.Advance(time.Minute)
		if state.failed != nil {
			t.Fatal("a due timeout closed the minimized player")
		}
		view.SetWindowHidden(false)
		if state.failed != player {
			t.Fatal("restoring a stalled player with an exhausted allowance did not report the timeout")
		}
	})
	t.Run("video replaced or closed before deadline", func(t *testing.T) {
		view, state := newView()
		state.current = &playback{}
		view.Frame()
		view.Advance(nativeStartTimeout - time.Second)
		replacement := &playback{}
		state.current = replacement
		// Let the old scheduled wake reach the new player before a fresh build.
		view.Advance(time.Second)
		if state.failed != nil || state.current != replacement || replacement.startDeadline <= nativeStartTimeout {
			t.Fatal("the previous video's deadline affected its replacement")
		}
		state.current = nil
		view.Advance(time.Minute)
		if state.failed != nil {
			t.Fatal("a queued wake affected a closed player")
		}
	})
}

func TestPlaybackRateAcrossVideos(t *testing.T) {
	app := newApplication()
	defer app.close()
	app.replace(testStream(t), "A.mp4", true)
	view := ui.NewTester(app.draw, 1060, 720)
	check := func(rate float64, label string, advance time.Duration) {
		t.Helper()
		p := app.current
		selector, ok := view.Access("再生速度")
		if !ok || selector.Value != label || p.stream.Rate() != rate || p.rateNotice != "" {
			t.Fatalf("%s: first selector %q, rate %g×, notice %q", p.file, selector.Value, p.stream.Rate(), p.rateNotice)
		}
		view.Advance(500 * time.Millisecond)
		view.Frame()
		if p.stream.Position() != advance || p.danmaku.last != advance.Milliseconds() {
			t.Fatalf("%s: want %v, video=%v overlay=%d ms", p.file, advance, p.stream.Position(), p.danmaku.last)
		}
	}
	check(1, "1×", 500*time.Millisecond)
	click(t, view, "再生速度")
	click(t, view, "2×")
	click(t, view, "消音")
	app.openSelection(nil)
	app.openSelection([]string{"a.mp4", "b.mp4"})
	app.openSelection([]string{"https://example.invalid/b.mp4"})
	// Even a file replaced before its first frame must not reset the choice.
	app.replace(testStream(t), "skipped.mp4", false)
	app.replace(testStream(t), "B.mp4", true)
	view.Frame()
	check(2, "2×", time.Second)
	if !app.current.stream.Muted() || app.current.stream.Volume() != 0.5 {
		t.Fatal("switch lost the audio settings")
	}
	click(t, view, "一時停止")
	click(t, view, "再生速度")
	click(t, view, "1.5×")
	if !app.current.stream.Paused() || app.current.stream.Rate() != 1.5 {
		t.Fatal("could not change the inherited rate while paused")
	}
	app.replace(testStream(t), "C.mp4", true)
	view.Frame()
	check(1.5, "1.5×", 750*time.Millisecond)
	if newApplication().settings.values.rate() != 1 {
		t.Fatal("the preference escaped the application instance")
	}
	click(t, view, "再生速度")
	click(t, view, "1×")
	app.replace(testStream(t), "D.mp4", true)
	view.Frame()
	check(1, "1×", 500*time.Millisecond)
}

func TestRejectedInitialRate(t *testing.T) {
	path := isolatedSettingsPath(t)
	const original = `{"version":1,"playbackRatePercent":200}`
	writeSettingsFixture(t, path, original)
	app := newApplication()
	defer app.close()
	app.loadSettings()
	updates := make(chan func(), 1)
	app.post = func(f func()) { updates <- f }
	app.replace(testStream(t), "A.mp4", false)
	p := app.current
	if p.pendingRate != 2 {
		t.Fatalf("first video did not receive the saved rate: %g×", p.pendingRate)
	}
	// A Go decoder accepts every positive finite rate. Force TrySetRate
	// to reject just this source's request, keeping the real preference.
	p.pendingRate = -1
	view := ui.NewTester(app.draw, 800, 500)
	selector, ok := view.Access("再生速度")
	if !ok || selector.Value != "1×" || p.stream.Rate() != 1 || p.pendingRate != 0 ||
		!strings.Contains(p.rateNotice, "Windows") || !strings.Contains(p.rateNotice, "現在は 1×") ||
		!view.HasText(p.rateNotice) || app.settings.values.rate() != 2 {
		t.Fatalf("rejection: selector %q, rate %g×, notice %q", selector.Value, p.stream.Rate(), p.rateNotice)
	}
	view.Advance(time.Second)
	view.Frame()
	if p.stream.Position() != time.Second || app.settings.queue != nil {
		t.Fatal("fallback stopped playback or tried to save the fallback rate")
	}
	checkSettingsFile(t, path, original)
	click(t, view, "弾幕")
	waitFor(t, updates)()
	if p.visible || p.stream.Rate() != 1 || p.rateNotice == "" || app.settings.notice != "" {
		t.Fatal("visibility change retried the refused rate or lost its notice")
	}
	checkSettingsFile(t, path, `{"version":1,"volumePercent":50,"playbackRatePercent":200,"danmakuHidden":true}`)
	app.replace(testStream(t), "B.mp4", false)
	p = app.current
	view.Frame()
	if p.stream.Rate() != 2 || p.rateNotice != "" || p.visible || app.settings.writing != nil {
		t.Fatal("next video did not retry the original rate")
	}
	click(t, view, "再生速度")
	click(t, view, "1.5×")
	waitFor(t, updates)()
	view.Advance(time.Second)
	view.Frame()
	if p.rateNotice != "" || p.stream.Position() != 1500*time.Millisecond {
		t.Fatalf("manual recovery: %q, position %v", p.rateNotice, p.stream.Position())
	}
	app.replace(testStream(t), "C.mp4", false)
	view.Frame()
	if app.current.stream.Rate() != 1.5 || app.current.rateNotice != "" {
		t.Fatal("manual choice did not reach the next video")
	}
}

func TestRateControlAndPausedSlider(t *testing.T) {
	app := newApplication()
	defer app.close()
	app.replace(testStream(t), "fixture.mp4", true)
	p := app.current
	p.stream.Pause()
	view := ui.NewTester(app.draw, 800, 500)
	view.SetScale(1.5)
	tabToControl(t, view, "再生速度")
	view.Key(0, ui.KeySpace)
	for range 4 {
		view.Key(0, ui.KeyDown)
	}
	view.Key(0, ui.KeyEnter)
	if p.stream.Rate() != 2 || !p.stream.Paused() {
		t.Fatalf("selected %g×, paused=%t", p.stream.Rate(), p.stream.Paused())
	}
	app.selectRate(-1)
	view.Frame()
	selector, ok := view.Access("再生速度")
	if !ok || selector.Value != "2×" || p.stream.Rate() != 2 || app.settings.values.rate() != 2 || p.rateNotice == "" || !view.HasText(p.rateNotice) {
		t.Fatal("rejected rate not shown or previous rate lost")
	}
	p.setRate(2)
	view.Frame()
	slider, ok := view.Access("再生位置")
	if !ok || slider.Offscreen {
		t.Fatal("missing slider")
	}
	r := slider.Bounds
	x, y := r.X+r.W*0.45, r.Y+r.H/2
	view.Press(x, y)
	if _, ok := p.scrub.Preview(); !ok || p.stream.Position() != 0 {
		t.Fatal("pointer moved playback before release")
	}
	view.Release(x, y)
	at := p.stream.Position()
	if at < 20*time.Second || at > 35*time.Second || !p.stream.Paused() || p.danmaku.last != at.Milliseconds() {
		t.Fatalf("paused release at %v, overlay %d", at, p.danmaku.last)
	}
	view.Key(0, ui.KeyHome)
	if p.stream.Position() != 0 || !p.stream.Paused() || p.stream.Rate() != 2 {
		t.Fatalf("Home changed playback intent: %v", p.stream.Position())
	}
	view.ClickAt(400, 200) // picture
	view.Advance(250 * time.Millisecond)
	view.Frame()
	if !p.stream.Playing() || p.stream.Position() != 500*time.Millisecond || p.danmaku.last != 500 {
		t.Fatalf("picture click after paused seek: playing=%t media=%v overlay=%d", p.stream.Playing(), p.stream.Position(), p.danmaku.last)
	}
	view.Key(0, ui.KeySpace)
	view.Advance(250 * time.Millisecond)
	if !p.stream.Paused() || p.stream.Position() != 500*time.Millisecond {
		t.Fatal("Space did not pause the picture")
	}
	view.Key(0, ui.KeySpace)
	view.Advance(250 * time.Millisecond)
	view.Frame()
	selector, ok = view.Access("再生速度")
	if !ok || selector.Value != "2×" || p.stream.Position() != time.Second || p.danmaku.last != 1000 {
		t.Fatal("Space did not resume the video and comments at the selected rate")
	}
}

func TestChangeIDWhilePaused(t *testing.T) {
	app := newApplication()
	defer app.close()
	updates := make(chan func(), 2)
	app.post = func(f func()) { updates <- f }
	app.fetch = func(ctx context.Context, id string) (fetchedComments, error) {
		return fetchedComments{rows: []timedComment{{Body: id, VposMs: 1000, Commands: []string{"ue"}}}}, nil
	}
	app.replace(testStream(t), "[SM9].mp4", false)
	view := ui.NewTester(app.draw, 800, 500)
	waitFor(t, updates)()
	p := app.current
	p.stream.Pause()
	p.seek(2 * time.Second)
	view.Frame()
	if len(p.danmaku.active) != 1 || p.danmaku.active[0].body != "sm9" {
		t.Fatal("missing initial cue")
	}
	chooseMenu(t, view, "文字サイズ 26")
	view.Type("35")
	click(t, view, "適用")
	chooseMenu(t, view, "動画IDを指定")
	click(t, view, "動画ID")
	view.Key(ui.Ctrl, ui.KeyA)
	view.Type("so75")
	view.Key(0, ui.KeyEnter)
	if len(p.cues) != 0 || len(p.danmaku.active) != 0 || p.pending == nil {
		t.Fatal("old cue survived ID replacement")
	}
	waitFor(t, updates)()
	view.Frame()
	if len(p.danmaku.active) != 1 || p.danmaku.active[0].body != "so75" ||
		p.danmaku.active[0].fontSize != 35*p.danmaku.height/360 || !p.stream.Paused() || p.stream.Position() != 2*time.Second {
		t.Fatal("new response did not use the same paused video clock")
	}
}

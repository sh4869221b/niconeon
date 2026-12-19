package main

import (
	"slices"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Compare source rows in draw order. Two comments can have the same time,
// style and even text without being the same row.
func checkSeekRows(t *testing.T, p *playback, at time.Duration, want ...uint16) {
	t.Helper()
	d := &p.danmaku
	var rows []uint16
	for _, item := range d.Active {
		rows = append(rows, item.Row)
	}
	t.Logf("media=%v overlay=%d ms source rows=%v", at, d.Last, rows)
	if !p.visible || d.Last != at.Milliseconds() || !slices.Equal(rows, want) {
		t.Fatalf("media=%v overlay=%d ms visible=%t rows=%v, want %v", at, d.Last, p.visible, rows, want)
	}
}

func seekCues(ms int64) []danmakuCue {
	return makeDanmakuCues([]timedComment{
		{Body: "zero", Commands: []string{"ue", "yellow"}},
		{Body: "ending", VposMs: ms - 3000, Commands: []string{"ue"}},
		{Body: "moving", VposMs: ms, Commands: []string{"cyan"}},
		{Body: "A", VposMs: ms, Commands: []string{"ue", "yellow"}},
		{Body: "B", VposMs: ms, Commands: []string{"ue", "yellow"}},
		{Body: "A", VposMs: ms, Commands: []string{"ue", "yellow"}},
		{Body: "next", VposMs: ms + 1, Commands: []string{"shita"}},
	})
}

func TestDanmakuToggleAtMediaTime(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "clock.mp4", false)
	p := a.current
	p.cues = seekCues(5000)
	// A click can cause several redraws. Check every visible frame so
	// the first one cannot briefly show the pre-toggle rows.
	view := ui.NewTester(func(c *ui.Context) {
		a.draw(c)
		if !p.visible || p.danmaku.Width == 0 {
			return
		}
		ms := p.stream.Position().Milliseconds()
		if p.danmaku.Last != ms {
			t.Errorf("visible overlay at %d ms, media at %d ms", p.danmaku.Last, ms)
		}
		for _, item := range p.danmaku.Active {
			if item.Start > ms || item.End <= ms {
				t.Errorf("stale row %d at %d ms", item.Row, ms)
			}
		}
	}, 900, 540)
	view.Frame()
	checkSeekRows(t, p, 0, 0)
	click(t, view, "弾幕")
	view.Advance(5 * time.Second)
	if p.visible || !p.stream.Playing() || p.stream.Position() != 5*time.Second {
		t.Fatal("hiding comments interrupted playback")
	}
	click(t, view, "弾幕")
	checkSeekRows(t, p, p.stream.Position(), 2, 3, 4, 5)
	if !p.stream.Playing() || p.stream.Position() != 5*time.Second {
		t.Fatal("showing comments moved or paused the video")
	}
	view.Advance(time.Millisecond)
	view.Frame()
	checkSeekRows(t, p, 5001*time.Millisecond, 2, 3, 4, 5, 6)
	click(t, view, "一時停止")
	for i := 0; i < 20 && !view.Focused("弾幕"); i++ {
		view.Key(0, ui.KeyTab)
	}
	if !view.Focused("弾幕") {
		t.Fatal("could not focus the checkbox")
	}
	view.Key(0, ui.KeySpace)
	if p.visible || !p.stream.Paused() || p.stream.Position() != 5001*time.Millisecond {
		t.Fatal("checkbox Space changed playback")
	}
	p.seek(8 * time.Second)
	view.Advance(time.Second)
	view.Key(0, ui.KeySpace)
	if !p.stream.Paused() || p.stream.Position() != 8*time.Second {
		t.Fatal("showing comments after a hidden seek moved or resumed the video")
	}
	checkSeekRows(t, p, p.stream.Position(), 6)
}

func TestPausedSeekSliderRows(t *testing.T) {
	app := newApplication()
	defer app.close()
	app.replace(testStream(t), "seek.mp4", false)
	p := app.current
	p.cues = seekCues(30000)
	view := ui.NewTester(app.draw, 900, 540)
	click(t, view, "一時停止")
	check := func(ms int64, paused bool, rows ...uint16) {
		t.Helper()
		at := p.stream.Position()
		if at != time.Duration(ms)*time.Millisecond || p.stream.Paused() != paused {
			t.Fatalf("want %d ms paused=%t, got %v paused=%t", ms, paused, at, p.stream.Paused())
		}
		checkSeekRows(t, p, at, rows...)
	}
	check(0, true, 0)
	p.seek(29999 * time.Millisecond)
	view.Frame()
	check(29999, true, 1, 2)

	// The middle of the one-minute test stream is exactly 30 seconds.
	// Releasing there must commit once, including on a repeated drag.
	for range 3 {
		slider, ok := view.Access("再生位置")
		if !ok {
			t.Fatal("missing seek slider")
		}
		r := slider.Bounds
		x, y := r.X+r.W/2, r.Y+r.H/2
		before := p.stream.Position()
		view.Press(r.X+r.W/4, y)
		view.Move(x, y)
		if p.stream.Position() != before {
			t.Fatal("drag preview sought before release")
		}
		view.Release(x, y)
		check(30000, true, 2, 3, 4, 5)
	}
	view.Key(0, ui.KeyHome)
	check(0, true, 0)
	view.Key(0, ui.KeyPageUp)
	check(30000, true, 2, 3, 4, 5)
	view.Advance(time.Second)
	check(30000, true, 2, 3, 4, 5)
	click(t, view, "再生")
	view.Advance(time.Millisecond)
	view.Frame()
	check(30001, false, 2, 3, 4, 5, 6)
	view.Advance(2999 * time.Millisecond)
	view.Frame()
	check(33000, false, 6)
}

func TestSeekButtons(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "架空の動画.mp4", false)
	p := a.current
	p.cues = makeDanmakuCues([]timedComment{{Body: "MARK", VposMs: 1, Commands: []string{"ue", "cyan"}}})
	v := ui.NewTester(a.draw, 1060, 720)
	click(t, v, "一時停止")
	for _, rate := range []float64{1, 2} {
		click(t, v, "再生速度")
		click(t, v, rateLabel(rate))
		check := func(want time.Duration, paused bool, rows ...uint16) {
			t.Helper()
			v.Frame()
			if p.stream.Position() != want || p.stream.Paused() != paused || p.stream.Rate() != rate || a.current != p {
				t.Fatalf("at %v paused=%t rate=%g", p.stream.Position(), p.stream.Paused(), p.stream.Rate())
			}
			checkSeekRows(t, p, want, rows...)
		}
		const offset = 2_094_400 * time.Nanosecond
		p.seek(5*time.Second + offset)
		v.Frame()
		click(t, v, "5秒戻る")
		check(offset, true, 0)
		click(t, v, "先頭へ戻る")
		check(0, true)
		click(t, v, "再生")
		v.Advance(time.Millisecond)
		check(time.Duration(rate)*time.Millisecond, false, 0)
		click(t, v, "5秒進む")
		check(5*time.Second+time.Duration(rate)*time.Millisecond, false)
		click(t, v, "先頭へ戻る")
		check(0, false)
		click(t, v, "一時停止")
		tabToControl(t, v, "5秒進む")
		v.Key(0, ui.KeySpace)
		v.KeyRepeat(0, ui.KeySpace)
		check(5*time.Second, true)
		click(t, v, "5秒戻る")
		click(t, v, "5秒戻る")
		check(0, true)
	}
}

func TestShortMovieSeekButtons(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.settings.values.OpenPanelOnEnd = true
	s, err := ui.NewVideoPlayer(&shortMovie{})
	if err != nil {
		t.Fatal(err)
	}
	a.replace(s, "短編.mp4", false)
	v := ui.NewTester(a.draw, 640, 400)
	click(t, v, "一時停止")
	click(t, v, "再生速度")
	click(t, v, "2×")
	for _, name := range []string{"5秒戻る", "先頭へ戻る"} {
		click(t, v, "5秒進む")
		if s.Position() != time.Second || s.Playing() || s.Rate() != 2 || a.panel.open {
			t.Fatalf("end at %v, playing=%t", s.Position(), s.Playing())
		}
		click(t, v, name)
		if s.Position() != 0 || !s.Paused() || s.Rate() != 2 || a.panel.open {
			t.Fatalf("start at %v, paused=%t", s.Position(), s.Paused())
		}
	}
}

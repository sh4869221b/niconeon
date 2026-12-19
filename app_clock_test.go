package main

import (
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestLocalClock(t *testing.T) {
	var clock localClock
	last := time.Date(2026, 12, 31, 23, 59, 59, 999000000, time.FixedZone("JST", 9*3600))
	for _, test := range []struct {
		at    time.Time
		text  string
		delay time.Duration
	}{
		{last, "2026/12/31 23:59", time.Millisecond},
		{last.Add(time.Millisecond), "2027/01/01 00:00", time.Minute},
		{last.Add(3 * time.Hour), "2027/01/01 02:59", time.Millisecond},
		{last, "2026/12/31 23:59", time.Millisecond},
		{last.UTC(), "2026/12/31 14:59", time.Millisecond},
	} {
		text, delay := clock.read(test.at)
		if text != test.text || delay != test.delay {
			t.Fatalf("%v: %s in %s", test.at, text, delay)
		}
	}
}

func TestClockWhilePaused(t *testing.T) {
	var clock localClock
	var tick time.Time
	v := ui.NewTester(func(c *ui.Context) {
		tick = c.Now()
		clock.draw(c, true)
	}, 640, 400)
	v.Frame()
	initial := tick
	if _, ok := v.Access("現在日時 " + clock.text); !ok {
		t.Fatal("missing accessible time")
	}
	delay := initial.Truncate(time.Minute).Add(time.Minute).Sub(initial)
	if delay > time.Millisecond {
		v.Advance(delay - time.Millisecond)
		if !tick.Equal(initial) {
			t.Fatal("woke before the next minute")
		}
		delay = time.Millisecond
	}
	v.Advance(delay)
	if tick.Equal(initial) || !v.HasText(v.Now().Local().Format("2006/01/02 15:04")) {
		t.Fatal(tick, v.Texts())
	}
}

func TestClockKeepsMenuFocus(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "架空.mp4", false)
	full := false
	v := ui.NewTester(func(c *ui.Context) {
		row := ui.Row(c).FillWidth()
		row.Children(func() {
			a.clock.draw(c, full)
			a.drawPlayerMenu(c, row)
		})
	}, 640, 400)
	tabToControl(t, v, "メニュー")
	for _, full = range []bool{true, false} {
		v.Frame()
		if !controlFocused(v, "メニュー") {
			t.Fatal("lost focus", full)
		}
		if _, ok := v.Access("現在日時 " + a.clock.text); ok != full {
			t.Fatal("clock visibility", full)
		}
		v.Key(0, ui.KeyContextMenu)
		if !controlFocused(v, "動画を開く") {
			t.Fatal("keyboard menu not focused", full)
		}
		v.Key(0, ui.KeyEscape)
	}
}

func TestClockPreservesPausedOverlay(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "架空.mp4", false)
	p := a.current
	p.cues = seekCues(5000)
	p.stream.Pause()
	v := ui.NewTester(func(c *ui.Context) {
		ui.Column(c).Fill().Children(func() {
			ui.Row(c).FillWidth().Height(44).Children(func() {
				ui.Text(c, p.file).Grow(1)
				a.clock.draw(c, true)
				ui.Box(c).Size(38, 34)
			})
			p.drawVideo(c)
		})
	}, 640, 400)
	v.Frame()
	view, stamp := p.viewport, a.clock.text
	if len(p.danmaku.Layouts) == 0 || view.H == 0 {
		t.Fatal("missing paused video or comment")
	}
	layout := p.danmaku.Layouts[0]
	v.Advance(time.Minute)
	if stamp == a.clock.text || view != p.viewport || p.stream.Position() != 0 ||
		len(p.danmaku.Layouts) == 0 || p.danmaku.Layouts[0] != layout {
		t.Fatal("minute tick moved media or rebuilt the paused comment")
	}
}

func TestClockContrast(t *testing.T) {
	var clock localClock
	var backdrop uint8
	v := ui.NewTester(func(c *ui.Context) {
		ui.Column(c).Fill().Background(ui.RGB(backdrop, backdrop, backdrop)).Children(func() {
			clock.draw(c, true)
		})
	}, 320, 100)
	for _, dark := range []bool{false, true} {
		v.SetDark(dark)
		var onBlack uint8
		for _, backdrop = range []uint8{0, 255} {
			v.Frame()
			stamp, ok := v.Access(clock.label)
			if !ok || stamp.Focusable || stamp.Bounds.W != 150 {
				t.Fatalf("unexpected clock: %+v", stamp)
			}
			pixels := v.Image()
			x, y := int(stamp.Bounds.X), int(stamp.Bounds.Y)
			w, h := int(stamp.Bounds.W), int(stamp.Bounds.H)
			background := pixels.RGBAAt(x+w/2, y+2)
			if max(background.R, background.G, background.B) > 120 {
				t.Fatalf("bright clock background in dark=%t: %v", dark, background)
			}
			if backdrop == 0 {
				onBlack = background.G
			} else if background.G <= onBlack+10 {
				t.Fatalf("expected a translucent clock, got green levels %d and %d", onBlack, background.G)
			}
			bright := 0
			for j := y + 4; j < y+h-4; j++ {
				for i := x + 6; i < x+w-6; i++ {
					p := pixels.RGBAAt(i, j)
					if min(p.R, p.G, p.B) > 200 {
						bright++
					}
				}
			}
			if bright < 20 {
				t.Fatalf("missing light text in dark=%t on %d: %d pixels", dark, backdrop, bright)
			}
			t.Logf("dark=%t backdrop=%d clock=%v light text pixels=%d", dark, backdrop, background, bright)
		}
	}
}

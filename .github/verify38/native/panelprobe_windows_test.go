//go:build windows && amd64 && mygo_danmaku_render

// This is an additional instrumented test, never the packaged executable.
// Check the native AV source, not only the UI and not speaker output.
package main

import (
	"fmt"
	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
	"github.com/egoist/mygo/ui/video"
	"math"
	"testing"
	"time"
)

func TestPanelEngineReadback(t *testing.T) {
	type sample struct {
		engine                           video.PanelProbe
		at                               time.Duration
		overlay                          int64
		videoWidth                       float32
		maximized, panel, muted, reduced bool
		checked                          int
		failure                          string
	}
	var last sample
	a := newApplication()
	a.volume = 0.37
	var stream *ui.VideoPlayer
	var read func() video.PanelProbe
	running := false
	view := func(c *ui.Context) {
		a.draw(c)
		p := a.current
		if p == nil || last.failure != "" {
			return
		}
		if p.failure != "" {
			last.failure = p.failure
			return
		}
		if p.stream != stream || p.stream.Err() != nil {
			last.failure = "native player replaced or failed"
			return
		}
		if !stream.Ready() || stream.Preparing() {
			return
		}
		at, ok := stream.ConfirmedPosition()
		if !ok || p.danmaku.width <= 0 {
			return
		}
		native := read()
		if at > 300*time.Millisecond {
			running = true
		}
		if !running {
			return
		}
		// With animation effects disabled, the player deliberately sets
		// volume to zero instead of using MF mute so motion can continue.
		expectedVolume, expectedMute := 0.37, a.muted
		if a.reduceMotion && a.muted {
			expectedVolume, expectedMute = 0, false
		}
		if !native.Audio || a.volume != 0.37 || math.IsNaN(native.Volume) || math.Abs(native.Volume-expectedVolume) > 0.0001 || native.Muted != expectedMute {
			last.failure = fmt.Sprintf("unexpected native state at %v, app muted %t, engine %+v", at, a.muted, native)
			return
		}
		last.checked++
		last.engine = native
		last.muted, last.reduced = a.muted, a.reduceMotion
		last.at, last.overlay = at, p.danmaku.last
		last.videoWidth = p.viewport.W
		last.maximized, last.panel = a.win.IsMaximized(), a.panel.open
	}
	mygo.RunOnMain(func() {
		a.win = mygo.NewWindow(mygo.WindowOptions{Title: "Local AV test for file panel", Width: 940, Height: 560, Content: ui.View(view)})
		a.win.OnClosed(a.close)
		a.post = a.win.Update
		var err error
		stream, read, err = video.OpenForPanelProbe("testdata/sync.mp4")
		if err != nil {
			last.failure = err.Error()
			return
		}
		a.replace(stream, "sync.mp4", true)
		a.win.Invalidate()
	})
	defer a.win.Close()
	check := func(label string, change func(), ready func(sample) bool) sample {
		t.Helper()
		before := 0
		mygo.RunOnMain(func() {
			before = last.checked
			if change != nil {
				change()
			}
			a.win.Invalidate()
		})
		var got sample
		for until := time.Now().Add(10 * time.Second); time.Now().Before(until); {
			mygo.RunOnMain(func() {
				got = last
				if got.failure == "" {
					a.win.Invalidate()
				}
			})
			if got.failure != "" {
				t.Fatalf("%s, %s", label, got.failure)
			}
			if got.checked >= before+3 && ready(got) {
				if (time.Duration(got.overlay)*time.Millisecond - got.at).Abs() > 120*time.Millisecond {
					t.Fatalf("%s overlay %d at %v", label, got.overlay, got.at)
				}
				t.Logf("%s: %+v, app mute=%t reduced motion=%t, time %v overlay %d ms, width %.0f, %d validated frames", label, got.engine, got.muted, got.reduced, got.at, got.overlay, got.videoWidth, got.checked)
				return got
			}
			time.Sleep(15 * time.Millisecond)
		}
		t.Fatalf("%s not observed: %+v", label, got)
		return got
	}
	first := check("initial", nil, func(s sample) bool { return !s.engine.Paused && !s.panel && s.engine.Rate == 1 })
	open := check("panel opened", func() { a.panel.open = true }, func(s sample) bool { return s.at > first.at && s.videoWidth < first.videoWidth && !s.engine.Paused })
	wider := check("width changed", func() { a.panel.width += 72 }, func(s sample) bool { return s.at > open.at && s.videoWidth < open.videoWidth-60 && !s.engine.Paused })
	paused := check("paused and muted", func() { a.current.toggle(); a.toggleMute(stream) }, func(s sample) bool { return s.muted && s.engine.Paused })
	hold := func(s sample) bool {
		return s.muted && s.engine.Paused && (s.at-paused.at).Abs() < 50*time.Millisecond
	}
	check("hidden while paused", func() { a.panel.open = false }, func(s sample) bool { return !s.panel && hold(s) })
	check("reopened and narrowed", func() { a.panel.open = true; a.win.SetSize(640, 400) }, func(s sample) bool { return s.panel && s.videoWidth < wider.videoWidth && hold(s) })
	check("maximized", func() { a.win.Maximize() }, func(s sample) bool { return s.maximized && hold(s) })
	muted := check("resume muted", func() { a.current.toggle() }, func(s sample) bool { return s.muted && !s.engine.Paused && s.at > paused.at+400*time.Millisecond })
	check("pause again", func() { a.current.toggle() }, func(s sample) bool { return s.muted && s.engine.Paused && s.at >= muted.at })
	active := check("unmuted 2x", func() { a.toggleMute(stream); a.current.setRate(2); a.current.toggle() }, func(s sample) bool {
		return !s.engine.Paused && !s.muted && !s.engine.Muted && s.engine.Rate == 2 && s.at > muted.at+300*time.Millisecond
	})
	check("hide during 2x", func() { a.panel.open = false }, func(s sample) bool {
		return !s.panel && !s.muted && !s.engine.Paused && s.engine.Rate == 2 && s.at > active.at+450*time.Millisecond
	})
}

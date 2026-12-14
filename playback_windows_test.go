//go:build windows && amd64 && mygo_danmaku_render

package main

import (
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
	"github.com/egoist/mygo/ui/video"
)

// Load a real local file and draw the Media Foundation texture together with
// the overlay. A Recorder has no window Present handshake, so use plain Open
// here. The packaged EXE smoke test covers PrepareStart and the real window.
func TestWindowsPlayback(t *testing.T) {
	for _, name := range []string{"silent.mp4", "sync.mp4"} {
		t.Run(name, func(t *testing.T) {
			runtime.LockOSThread()
			defer runtime.UnlockOSThread()
			s, err := video.Open(filepath.Join("testdata", name))
			if err != nil {
				t.Fatal(err)
			}
			defer s.Close()
			s.SetVolume(0.1)
			const width, height = 800, 450
			renderer, err := ui.NewTestFrames(width, height)
			if err != nil {
				t.Fatal(err)
			}
			defer renderer.Release()
			p := &playback{stream: s, visible: true, cues: demoCues()}
			var at time.Duration
			rec := ui.NewRecorder(func(c *ui.Context) {
				ui.Column(c).Fill().Children(func() { at = p.drawVideo(c) })
			}, ui.RecorderOptions{Width: width, Height: height})
			defer rec.Close()
			t.Logf("D3D11 WARP=%t adapter=%q", renderer.Software(), renderer.Name())
			pixels := make([]byte, 4*width*height)
			start := time.Now()
			frame := func() {
				t.Helper()
				scene := rec.Frame(time.Since(start))
				if err := s.Err(); err != nil {
					if name == "sync.mp4" && strings.Contains(strings.ToLower(err.Error()), "0xc00d36fa") {
						t.Skipf("runner has no Windows audio endpoint: %v", err)
					}
					t.Fatal(err)
				}
				if err := renderer.Draw(scene); err != nil {
					t.Fatal(err)
				}
				if err := renderer.Read(pixels, width, height); err != nil {
					t.Fatal(err)
				}
				if s.Ready() && p.visible && p.viewport.W > 0 && p.danmaku.width > 0 && p.danmaku.last != at.Milliseconds() {
					t.Fatalf("video at %v, overlay at %d", at, p.danmaku.last)
				}
			}
			poll := func(label string, ready func() bool) {
				t.Helper()
				end := time.Now().Add(12 * time.Second)
				for time.Now().Before(end) {
					frame()
					if ready() {
						return
					}
					time.Sleep(10 * time.Millisecond)
				}
				t.Fatalf("timed out waiting for %s: media=%v ready=%t viewport=%+v", label, at, s.Ready(), p.viewport)
			}
			poll("local picture", func() bool { return s.Ready() && p.danmaku.width > 0 && at > 0 })
			if w, h := s.Size(); w != 480 || h != 270 || (s.Duration()-16*time.Second).Abs() > 100*time.Millisecond {
				t.Fatalf("unexpected media %dx%d %v", w, h, s.Duration())
			}
			p.toggle()
			seek := func(target time.Duration) {
				t.Helper()
				p.seek(target)
				poll("paused seek", func() bool {
					pos, ok := s.ConfirmedPosition()
					return ok && (pos-target).Abs() < 150*time.Millisecond && (at-target).Abs() < 150*time.Millisecond
				})
				if !s.Paused() {
					t.Fatal("paused seek resumed playback")
				}
			}
			seek(1250 * time.Millisecond)
			// The synthetic movie has no yellow or cyan in the top strip.
			// The large white counter in its center is part of the video.
			count := func() (yellow, cyan, white int) {
				for y := 0; y < height; y++ {
					for x := 0; x < width; x++ {
						i := 4 * (y*width + x)
						b, g, r := pixels[i], pixels[i+1], pixels[i+2]
						if y < height/6 && r > 190 && g > 190 && b < 65 {
							yellow++
						}
						if y < height/6 && b > 190 && g > 190 && r < 65 {
							cyan++
						}
						if y > height/3 && y < height*2/3 && x > width/3 && x < width*2/3 && r > 180 && g > 180 && b > 180 {
							white++
						}
					}
				}
				return
			}
			yellow, _, white := count()
			if yellow < 20 || white < 100 {
				t.Fatalf("expected video counter and fixed cue: white=%d yellow=%d", white, yellow)
			}
			p.setVisible(false)
			frame()
			if yellow, _, white := count(); yellow != 0 || white < 100 {
				t.Fatalf("hidden overlay did not leave video alone: white=%d yellow=%d", white, yellow)
			}
			p.setVisible(true)
			seek(4250 * time.Millisecond)
			if yellow, cyan, _ := count(); yellow != 0 || cyan < 20 {
				t.Fatalf("expected scrolling cue after seek: yellow=%d cyan=%d", yellow, cyan)
			}
			seek(1250 * time.Millisecond)
			if yellow, cyan, _ := count(); yellow < 20 || cyan != 0 {
				t.Fatalf("backward seek did not restore fixed cue: yellow=%d cyan=%d", yellow, cyan)
			}
			t.Logf("readback: %d counter pixels and %d yellow cue pixels; overlay toggle and bidirectional paused seek passed", white, yellow)
			// ConfirmedPosition reads IMFMediaEngine::GetCurrentTime and
			// excludes pending seeks. Rate alone is just MyGo's cached value.
			measure := func(label string, rate float64) {
				t.Helper()
				if !s.Playing() || s.Rate() != rate || p.rateNotice != "" {
					t.Fatalf("%s: want %g×, playing=%t selected=%g× %s", label, rate, s.Playing(), s.Rate(), p.rateNotice)
				}
				from := at
				poll("advancing media clock", func() bool { return at > from+200*time.Millisecond })
				start, ok := s.ConfirmedPosition()
				if !ok {
					t.Fatal("no confirmed start position")
				}
				begin := time.Now()
				poll("rate sample", func() bool { return time.Since(begin) >= 800*time.Millisecond })
				end, ok := s.ConfirmedPosition()
				elapsed := time.Since(begin)
				if !ok || s.Ended() {
					t.Fatal("lost the media clock during playback")
				}
				measured := float64(end-start) / float64(elapsed)
				t.Logf("%s: selected %g×, measured %.2f× (%v media / %v elapsed), frame=%d ms, overlay=%d ms",
					label, s.Rate(), measured, end-start, elapsed, at.Milliseconds(), p.danmaku.last)
				if measured < rate-0.2 || measured > rate+0.2 {
					t.Errorf("%s: requested %g×, got %.2f×", label, rate, measured)
				}
				if s.Muted() || s.Volume() != 0.1 {
					t.Fatalf("%s: audio controls changed", label)
				}
			}
			pause := func() {
				t.Helper()
				p.toggle()
				frame()
				before := at
				time.Sleep(200 * time.Millisecond)
				frame()
				if !s.Paused() || (at-before).Abs() > 50*time.Millisecond {
					t.Fatalf("media did not pause: %v -> %v", before, at)
				}
			}
			p.toggle()
			for _, rate := range []float64{2, 1.5, 1} {
				p.setRate(rate)
				measure("continuous", rate)
				pause()
				p.toggle()
				measure("resume", rate)
				pause()
				seek(1250 * time.Millisecond)
				p.toggle()
				measure("second resume after paused seek", rate)
			}
			pause()
			p.setRate(2)
			if !s.Paused() {
				t.Fatal("rate change resumed playback")
			}
			p.toggle()
			measure("selected while paused", 2)
		})
	}
}

//go:build windows && amd64 && mygo_danmaku_render

package main

import (
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui/video"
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
				if s.Ready() && p.visible && p.viewport.W > 0 && p.danmaku.Width > 0 && p.danmaku.Last != at.Milliseconds() {
					t.Fatalf("video at %v, overlay at %d", at, p.danmaku.Last)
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
			poll("local picture", func() bool { return s.Ready() && p.danmaku.Width > 0 && at > 0 })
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
			// No cyan in the top half of the synthetic movie. Distinguish
			// the demo's top path from the one below three fixed labels.
			// The large white counter in its center is part of the video.
			count := func() (yellow, cyanTop, cyanBelow, white int) {
				for y := 0; y < height; y++ {
					for x := 0; x < width; x++ {
						i := 4 * (y*width + x)
						b, g, r := pixels[i], pixels[i+1], pixels[i+2]
						if y < height/6 && r > 190 && g > 190 && b < 65 {
							yellow++
						}
						if y < height/2 && b > 190 && g > 190 && r < 65 {
							if y < height/6 {
								cyanTop++
							} else {
								cyanBelow++
							}
						}
						if y > height/3 && y < height*2/3 && x > width/3 && x < width*2/3 && r > 180 && g > 180 && b > 180 {
							white++
						}
					}
				}
				return
			}
			yellow, _, _, white := count()
			if yellow < 20 || white < 100 {
				t.Fatalf("expected video counter and fixed cue: white=%d yellow=%d", white, yellow)
			}
			p.setVisible(false)
			frame()
			if yellow, _, _, white := count(); yellow != 0 || white < 100 {
				t.Fatalf("hidden overlay did not leave video alone: white=%d yellow=%d", white, yellow)
			}
			p.setVisible(true)
			seek(4250 * time.Millisecond)
			if yellow, cyan, _, _ := count(); yellow != 0 || cyan < 20 {
				t.Fatalf("expected scrolling cue after seek: yellow=%d cyan=%d", yellow, cyan)
			}
			seek(1250 * time.Millisecond)
			if yellow, cyan, below, _ := count(); yellow < 20 || cyan != 0 || below != 0 {
				t.Fatalf("backward seek did not restore fixed cue: yellow=%d cyanTop=%d cyanBelow=%d", yellow, cyan, below)
			}
			t.Logf("readback: %d counter pixels and %d yellow cue pixels; overlay toggle and bidirectional paused seek passed", white, yellow)
			// Read the picture independently of the player's clock. In
			// generate_sample.py each lit block is a second and the gold
			// marker advances one slot per frame (60 fps).
			acquirePicture := func() time.Duration {
				t.Helper()
				frame()
				pixel := func(x, y int) []byte {
					i := 4 * (y*height/270*width + x*width/480)
					return pixels[i : i+3] // BGR
				}
				seconds := -1
				for i := range 16 {
					c := pixel(88+20*i, 196)
					if c[0] > 160 && c[1] > 160 && c[2] < 150 {
						seconds = i
					}
				}
				for i := range 60 {
					c := pixel(63+6*i, 212)
					if seconds >= 0 && c[0] < 145 && c[1] > 150 && c[2] > 205 {
						return time.Duration(60*seconds+i) * time.Second / 60
					}
				}
				t.Fatalf("no video time marker at %v", at)
				return 0
			}
			readPicture := func() pictureSample {
				t.Helper()
				sample, ok := samplePicture(time.Now, acquirePicture)
				if !ok {
					t.Fatalf("no picture acquired within %v: spans=%v", maxPictureSpan, sample.spans)
				}
				return sample
			}
			// ConfirmedPosition reads IMFMediaEngine::GetCurrentTime and
			// excludes pending seeks. Rate alone is just MyGo's cached value.
			measure := func(label string, rate float64) {
				t.Helper()
				if !s.Playing() || s.Rate() != rate || p.rateNotice != "" {
					t.Fatalf("%s: want %g×, playing=%t selected=%g× %s", label, rate, s.Playing(), s.Rate(), p.rateNotice)
				}
				from := at
				poll("advancing media clock", func() bool { return at > from+200*time.Millisecond })
				pictureStart := readPicture()
				start, ok := sampleClock(time.Now, s.ConfirmedPosition)
				if !ok {
					t.Fatal("no confirmed start position")
				}
				poll("rate sample", func() bool { return time.Since(start.wall) >= rateWindow })
				pictureEnd := readPicture()
				end, ok := sampleClock(time.Now, s.ConfirmedPosition)
				elapsed := end.wall.Sub(start.wall)
				if !ok || s.Ended() {
					t.Fatal("lost the media clock during playback")
				}
				delta := end.media - start.media
				measured := float64(delta) / float64(elapsed)
				pictureElapsed := pictureEnd.wall.Sub(pictureStart.wall)
				rendered := float64(pictureEnd.media-pictureStart.media) / float64(pictureElapsed)
				t.Logf("%s: selected %g×, measured %.2f× (%v media / %v elapsed), rendered %.2f× over %v, frame=%d ms, overlay=%d ms, read spans=%v/%v, picture spans=%v/%v (limit %v)",
					label, s.Rate(), measured, delta, elapsed, rendered, pictureElapsed, at.Milliseconds(), p.danmaku.Last, start.span, end.span, pictureStart.spans, pictureEnd.spans, maxPictureSpan)
				if measured < rate-0.2 || measured > rate+0.2 {
					t.Errorf("%s: requested %g×, got %.2f×", label, rate, measured)
				}
				if !(rendered >= rate-0.2 && rendered <= rate+0.2) {
					t.Errorf("%s: requested %g×, picture advanced at %.2f×", label, rate, rendered)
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

			// Use the same boundary cases as the slider test, this time on
			// the native clock and the D3D11 image of the actual player.
			p.toggle()
			const target = 5 * time.Second
			p.cues = seekCues(target.Milliseconds())
			check := func(stage string, wantYellow, wantCyan bool, rows ...uint16) {
				t.Helper()
				pos, ok := s.ConfirmedPosition()
				yellow, top, cyan, white := count()
				t.Logf("%s: confirmed=%v frame=%v paused=%t visible=%t yellow=%d cyanTop=%d cyanBelow=%d counter=%d",
					stage, pos, at, s.Paused(), p.visible, yellow, top, cyan, white)
				if !ok || (pos-at).Abs() > 100*time.Millisecond || s.Rate() != 2 {
					t.Fatalf("%s: lost media clock or rate", stage)
				}
				if white < 100 || top != 0 || wantYellow && yellow < 20 || !wantYellow && yellow != 0 ||
					wantCyan && cyan < 20 || !wantCyan && cyan != 0 {
					t.Fatalf("%s: unexpected video or overlay pixels", stage)
				}
				if len(rows) > 0 {
					checkSeekRows(t, p, at, rows...)
				}
			}
			land := func(to time.Duration) {
				t.Helper()
				seek(to)
				if pos, ok := s.ConfirmedPosition(); !ok || pos != to || at != to {
					t.Fatalf("paused seek to %v: confirmed=%v (%t), frame=%v", to, pos, ok, at)
				}
			}
			resume := func() {
				t.Helper()
				from := at
				p.toggle()
				poll("resume after landing", func() bool {
					pos, ok := s.ConfirmedPosition()
					return ok && s.Playing() && pos > from+200*time.Millisecond && at > from+200*time.Millisecond
				})
			}
			land(target)
			check("exact start", true, true, 2, 3, 4, 5)
			land(target)
			check("same time", true, true, 2, 3, 4, 5)
			resume()
			check("resume from repeated seek", true, true, 2, 3, 4, 5, 6)
			p.toggle()
			p.setVisible(false)
			land(0)
			check("hidden rewind", false, false)
			p.setVisible(true)
			frame()
			check("shown at zero", true, false, 0)
			resume()
			check("resume from zero", true, false, 0)

			p.toggle()
			// No frames or waits between requests: only the last may win.
			p.seek(10 * time.Second)
			p.seek(2 * time.Second)
			land(target)
			check("last of three seeks", true, true, 2, 3, 4, 5)
			p.setVisible(false)
			frame()
			check("hidden at landing", false, false)
			resume()
			check("hidden after resume", false, false)
			p.setVisible(true)
			frame()
			check("shown after resume", true, true, 2, 3, 4, 5, 6)

			// A seek can finish on the correct video frame while the native
			// clock still shows a 1 ms cue. Read all three independently.
			p.toggle()
			p.cues = makeDanmakuCues([]timedComment{{Body: "MARK", VposMs: 1, Commands: []string{"ue", "cyan"}}})
			checkMarker := func(want time.Duration, rows ...uint16) {
				t.Helper()
				picture := acquirePicture()
				pos, ok := s.ConfirmedPosition()
				_, cyan, below, _ := count()
				t.Logf("rewind %g× paused=%t confirmed=%v draw=%v picture=%v rows=%d cyan=%d", s.Rate(), s.Paused(), pos, at, picture, len(p.danmaku.Active), cyan)
				if !ok || below != 0 || len(rows) == 1 && cyan < 20 || len(rows) == 0 && cyan != 0 {
					t.Fatal("wrong 1 ms cue or unconfirmed clock")
				}
				if s.Paused() && (pos != want || at != want || picture != 0) {
					t.Fatalf("want paused clock at %v and first video frame", want)
				}
				checkSeekRows(t, p, at, rows...)
			}
			rewind := func() {
				t.Helper()
				p.seek(0)
				poll("confirmed zero", func() bool {
					pos, ok := s.ConfirmedPosition()
					return ok && pos == 0 && at == 0
				})
				if !s.Paused() {
					t.Fatal("rewind resumed playback")
				}
				checkMarker(0)
			}
			// Drive the actual button handlers on this native stream. The
			// existing Recorder still measures just the video and overlay.
			controls := ui.NewTester(func(c *ui.Context) {
				ui.Row(c).Children(func() { p.drawSeekButtons(c, playButton(c, s.Playing()), s.Duration()) })
			}, 400, 60)
			for _, rate := range []float64{1, 2} {
				if !p.setRate(rate) {
					t.Fatal(p.rateNotice)
				}
				const offset = 2_094_400 * time.Nanosecond
				land(5*time.Second + offset)
				click(t, controls, "5秒戻る")
				poll("five seconds back into frame zero", func() bool {
					pos, ok := s.ConfirmedPosition()
					return ok && pos == offset && at == offset
				})
				checkMarker(offset, 0)
				click(t, controls, "先頭へ戻る")
				poll("button rewind", func() bool {
					pos, ok := s.ConfirmedPosition()
					return ok && pos == 0 && at == 0
				})
				if !s.Paused() || s.Rate() != rate {
					t.Fatal("rewind button changed pause or rate")
				}
				checkMarker(0)
				resume()
				checkMarker(at, 0)
				t.Logf("button rewind 2.0944 ms to zero and one marker after resume at %g×", rate)
				p.toggle()
				// The ZIP failures left these sub-frame offsets after a 5 s step.
				for _, from := range []time.Duration{5 * time.Second, 2_094_400, 5_296_700, 11_555_300, 16 * time.Millisecond} {
					land(5*time.Second + from)
					land(from)
					if from < time.Second {
						checkMarker(from, 0)
					}
					rewind()
					if s.Rate() != rate {
						t.Fatal("rewind changed rate")
					}
				}
				resume()
				checkMarker(at, 0)
				measure("resume after exact rewind", rate)
				p.toggle()

				// Issue the same rewind as playback starts. Position must
				// accept zero, then the native clock and the picture advance.
				land(5*time.Second + 16*time.Millisecond)
				land(16 * time.Millisecond)
				p.toggle()
				p.seek(0)
				if !s.Playing() || s.Position() != 0 || s.Rate() != rate {
					t.Fatalf("playing rewind: %v playing=%t rate=%g", s.Position(), s.Playing(), s.Rate())
				}
				poll("playing from zero", func() bool {
					pos, ok := s.ConfirmedPosition()
					return ok && pos > 200*time.Millisecond && at > 200*time.Millisecond
				})
				checkMarker(at, 0)
				measure("rewind during playback", rate)
				p.toggle()
				// Do not draw or wait between these two requests.
				land(5*time.Second + 16*time.Millisecond)
				p.seek(16 * time.Millisecond)
				rewind()
				// A later nonzero target must cancel the pending zero check.
				p.seek(5 * time.Second)
				p.seek(0)
				land(16 * time.Millisecond)
				checkMarker(16*time.Millisecond, 0)
			}

			// Run separately after the seek cases. Don't pause, reopen or
			// seek between the two clock and D3D11 marker measurements.
			p.setRate(2)
			p.toggle()
			measure("same file before live 2x to 1.5x change", 2)
			// Compare the longer uninterrupted 2x run in the EXE.
			poll("live change at six seconds", func() bool { return at >= 6*time.Second })
			p.setRate(1.5)
			measure("same file after live 2x to 1.5x change", 1.5)
		})
	}
}

func TestWindowsLocalCommentsDuringPreparation(t *testing.T) {
	for _, mode := range []string{"visible", "hidden", "missing"} {
		t.Run(mode, func(t *testing.T) {
			runtime.LockOSThread()
			defer runtime.UnlockOSThread()
			dir := t.TempDir()
			if mode != "missing" {
				data := []byte(`[{"vposMs":1000,"body":"先頭のコメント"}]`)
				if err := os.WriteFile(filepath.Join(dir, "sm9.comments.json"), data, 0600); err != nil {
					t.Fatal(err)
				}
			}
			s, err := video.Open(filepath.Join("testdata", "silent.mp4"))
			if err != nil {
				t.Fatal(err)
			}
			a := newApplication()
			defer a.close()
			a.settings.values.DanmakuHidden = mode == "hidden"
			a.files = commentFileSource{os.Open, newPosterKey()}
			updates := make(chan func(), 1)
			a.post = func(update func()) { updates <- update }
			p := a.replace(s, filepath.Join(dir, "sm9.mp4"), false)
			if !s.Preparing() {
				t.Fatal("expected native first-picture preparation")
			}
			if mode == "hidden" {
				if p.pending != nil || !p.autoFetch {
					t.Fatal("hidden player started an early read")
				}
				return
			}
			if p.pending == nil || p.autoFetch || len(p.cues) != 0 {
				t.Fatal("local read must be asynchronous and run only once")
			}
			waitFor(t, updates)()
			if mode == "missing" {
				if p.pending != nil || !p.autoFetch || p.sidecar != "" {
					t.Fatal("missing sibling must leave ID lookup for the ready player")
				}
			} else if len(p.cues) != 1 || p.cues[0].Body != "先頭のコメント" || p.autoFetch {
				t.Fatal("local comments unavailable during preparation")
			}
		})
	}
}

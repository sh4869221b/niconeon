//go:build windows && amd64 && mygo_danmaku_render

package main

import (
	"fmt"
	"math"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// PrepareStart needs a real window Present to release the first picture.
// MyGo owns the main thread. The tests run on a worker, as in MyGo's
// own Windows integration tests.
func TestMain(m *testing.M) {
	dir, err := os.MkdirTemp("", "niconeon-test-")
	if err != nil {
		panic(err)
	}
	profile := dir
	if len(os.Args) == 2 && os.Args[1] == "-test.run=^TestWindowsPastLoginFixtureProcess$" {
		if override := os.Getenv("NICONEON_TEST_WEBVIEW_PROFILE"); filepath.IsAbs(override) {
			profile = override // parent test owns and cleans up its directory
		}
	}
	mygo.App.SetPath(mygo.PathUserData, profile)
	mygo.App.OnWindowAllClosed(func() {})
	result := make(chan int, 1)
	mygo.App.WhenReady(func() {
		go func() {
			result <- m.Run()
			mygo.App.Quit()
		}()
	})
	err = mygo.App.Run()
	os.RemoveAll(dir)
	if err != nil {
		panic(err)
	}
	select {
	case code := <-result:
		os.Exit(code)
	default:
		panic("window loop stopped before the tests completed")
	}
}

func TestWindowsRateSwitch(t *testing.T) {
	for _, source := range []string{"silent.mp4", "sync.mp4"} {
		t.Run(source, func(t *testing.T) {
			clip, err := os.ReadFile(filepath.Join("testdata", source))
			if err != nil {
				t.Fatal(err)
			}
			dir := t.TempDir()
			settingsPath := isolatedSettingsPath(t)
			writeSettingsFixture(t, settingsPath, `{"version":1,"volumePercent":10,"playbackRatePercent":200}`)
			app := newApplication()
			app.loadSettings()
			type sample struct {
				wall            time.Time
				media           time.Duration
				overlay         int64
				initial, rate   float64
				paused          bool
				notice, failure string
			}
			// The view observes the first ready picture *before* Present,
			// then samples IMFMediaEngine::GetCurrentTime after each draw.
			var latest sample
			view := func(c *ui.Context) {
				app.draw(c)
				p := app.current
				if p == nil || app.message != "" {
					latest.failure = app.message
					return
				}
				if p.failure != "" {
					latest.failure = p.failure
					return
				}
				if app.candidate != nil {
					p = app.candidate
					if !p.stream.Muted() || !p.stream.Paused() || p.pending != nil {
						latest.failure = "candidate was active during preparation"
						return
					}
				}
				s := p.stream
				if s.Ready() && s.Preparing() && latest.initial == 0 {
					latest.initial = s.Rate()
				}
				if p != app.current {
					return
				}
				if pos, ok := s.ConfirmedPosition(); ok && p.danmaku.Width > 0 {
					latest.wall, latest.media, latest.overlay = time.Now(), pos, p.danmaku.Last
					latest.rate, latest.paused, latest.notice = s.Rate(), s.Paused(), p.rateNotice
				}
			}
			mygo.RunOnMain(func() {
				app.win = mygo.NewWindow(mygo.WindowOptions{
					Title: "Rate switch", Width: 900, Height: 540, Content: ui.View(view),
				})
				app.post = app.win.Update
				app.win.OnClosed(app.close)
			})
			defer func() {
				app.win.Close()
				if err := app.settings.waitForSave(5 * time.Second); err != nil {
					t.Error(err)
				}
			}()
			change := func(fn func()) {
				mygo.RunOnMain(func() {
					latest.wall = time.Time{}
					fn()
					app.win.Invalidate()
				})
			}
			wait := func(ready func(sample) bool) sample {
				t.Helper()
				var s sample
				for until := time.Now().Add(15 * time.Second); time.Now().Before(until); {
					mygo.RunOnMain(func() { s = latest })
					if s.failure != "" {
						if source == "sync.mp4" && strings.Contains(s.failure, "0xC00D36FA") {
							t.Skip(s.failure)
						}
						t.Fatal(s.failure)
					}
					if !s.wall.IsZero() && ready(s) {
						return s
					}
					time.Sleep(10 * time.Millisecond)
				}
				t.Fatalf("no confirmed frame: %+v", s)
				return sample{}
			}
			const custom = 1.15
			measure := func(label string, rate float64, from time.Duration) {
				t.Helper()
				start := wait(func(s sample) bool { return !s.paused && s.media > from+150*time.Millisecond })
				end := wait(func(s sample) bool { return s.wall.Sub(start.wall) >= 800*time.Millisecond })
				elapsed, delta := end.wall.Sub(start.wall), end.media-start.media
				got := float64(delta) / float64(elapsed)
				t.Logf("%s: before Present %g×, selected %g×, measured %.2f× (%v media / %v elapsed), frame=%d ms, overlay=%d ms",
					label, start.initial, end.rate, got, delta, elapsed, end.media.Milliseconds(), end.overlay)
				tolerance := 0.2
				if rate == custom {
					tolerance = 0.08 // Neither 1× nor 1.25× can pass as 1.15×.
				}
				if start.initial != rate || start.rate != rate || end.rate != rate || math.Abs(got-rate) > tolerance ||
					(time.Duration(end.overlay)*time.Millisecond-end.media).Abs() > 100*time.Millisecond {
					t.Fatalf("%s: expected %g× with synced overlay, got %+v", label, rate, end)
				}
			}
			// The fixtures support the whole menu. Ask the native source
			// for an out-of-range positive rate to exercise actual refusal.
			const unsupported = 1000
			// A receives its 2× preference solely from the loaded file.
			for i, choice := range []float64{2, 1, 2, 1.5, 1, unsupported, 1.5, custom} {
				name := fmt.Sprintf("%c.mp4", 'A'+i)
				path := filepath.Join(dir, name)
				if err := os.WriteFile(path, clip, 0600); err != nil {
					t.Fatal(err)
				}
				change(func() {
					latest = sample{}
					if choice == unsupported {
						app.settings.values.PlaybackRatePercent = int(choice * 100)
					} else if i != 0 && choice != custom {
						app.selectRate(choice)
					}
					prev := app.current
					app.openSelection([]string{path})
					target := app.current
					if prev != nil {
						target = app.candidate
					}
					if target == nil || target.file != name || prev != nil && app.current != prev {
						latest.failure = "unexpected switch owner: " + app.message
						return
					}
					if choice == custom {
						// Add while the candidate still holds the previous preference.
						next, err := app.settings.values.addRate("1.15")
						if err != nil || !app.commitRates(next, false) || target.pendingRate != custom {
							latest.failure = "custom speed did not reach preparing file"
							return
						}
					}
					target.cues = demoCues()
				})
				rate := choice
				if choice == unsupported {
					rate = 1
					s := wait(func(s sample) bool { return !s.paused })
					if !strings.Contains(s.notice, "1000×") || !strings.Contains(s.notice, "現在は 1×") {
						t.Fatalf("missing native refusal: %+v", s)
					}
					t.Log(s.notice)
				}
				measure(name+" switch", rate, 0)
				change(func() { app.current.toggle() })
				wait(func(s sample) bool { return s.paused })
				const seek = 4250 * time.Millisecond
				change(func() { app.current.seek(seek) })
				paused := wait(func(s sample) bool { return s.paused && (s.media-seek).Abs() < 100*time.Millisecond })
				if (time.Duration(paused.overlay)*time.Millisecond-seek).Abs() > 100*time.Millisecond ||
					(paused.notice != "") != (choice == unsupported) {
					t.Fatalf("bad paused seek: %+v", paused)
				}
				change(func() { app.current.toggle() })
				measure(name+" resume after seek", rate, seek)
			}
		})
	}
}

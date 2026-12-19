//go:build windows && amd64 && mygo_danmaku_render

package main

import (
	"bytes"
	"context"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestWindowsSwitchFailure(t *testing.T) {
	clip, err := os.ReadFile(filepath.Join("testdata", "silent.mp4"))
	if err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	write := func(name string, data []byte) string {
		t.Helper()
		path := filepath.Join(dir, name)
		if err := os.WriteFile(path, data, 0600); err != nil {
			t.Fatal(err)
		}
		return path
	}
	unsupported := write("movie.webm", clip)
	empty := write("empty.mp4", nil)
	badHeader := write("header [sm10].mp4", []byte("not an MP4"))
	first, last := write("B [sm11].mp4", clip), write("C [sm12].mp4", clip)
	// Change only the sample description's codec, not the file-type brand.
	unknown := bytes.Clone(clip)
	codec := bytes.LastIndex(unknown, []byte("avc1"))
	if codec < 16 || string(unknown[codec-16:codec-12]) != "stsd" {
		t.Fatal("expected an AVC sample description")
	}
	copy(unknown[codec:], "zzzz")
	badCodec := write("codec [sm14].mp4", unknown)
	// The fast-start fixture stores its track, timestamps and sample tables
	// before mdat. Preserve all that metadata, but no decodable H.264 frame.
	moov, mdat := bytes.Index(clip, []byte("moov")), bytes.Index(clip, []byte("mdat"))
	if moov < 0 || mdat <= moov {
		t.Fatal("expected a fast-start fixture")
	}
	clear(clip[mdat+4:])
	badFrames := write("frames [sm13].mp4", clip)

	for _, source := range []string{"silent.mp4", "sync.mp4"} {
		t.Run(source, func(t *testing.T) {
			app := newApplication()
			calls := make(chan string, 8)
			app.fetch = func(_ context.Context, id string) (fetchedComments, error) {
				calls <- id
				return fetchedComments{rows: []timedComment{{Body: id, VposMs: 1000}}}, nil
			}
			mygo.RunOnMain(func() {
				app.volume = 0.25
				app.start([]string{"--demo", filepath.Join("testdata", source)})
			})
			defer app.win.Close()
			change := func(fn func()) {
				t.Helper()
				mygo.RunOnMain(func() {
					fn()
					app.win.Invalidate()
				})
				if t.Failed() {
					t.FailNow()
				}
			}
			wait := func(label string, ready func() bool) {
				t.Helper()
				var message string
				for until := time.Now().Add(nativeStartTimeout + 5*time.Second); time.Now().Before(until); {
					var ok bool
					mygo.RunOnMain(func() {
						p := app.current
						switch {
						case p == nil:
							message = app.message
						case p.failure != "":
							message = p.failure
						default:
							ok = ready()
						}
					})
					if message != "" {
						if source == "sync.mp4" && label == "demo" && strings.Contains(message, "0xC00D36FA") {
							t.Skip(message)
						}
						t.Fatalf("%s: %s", label, message)
					}
					if ok {
						return
					}
					time.Sleep(10 * time.Millisecond)
				}
				mygo.RunOnMain(func() { message = app.message })
				t.Fatalf("timed out waiting for %s (%s)", label, message)
			}
			var old *playback
			wait("demo", func() bool {
				old = app.current
				return old.danmaku.Last > 100 && len(old.danmaku.Active) > 0
			})
			change(func() { app.selectRate(1.5) })

			reject := func(path, reason string, paused bool) {
				t.Helper()
				var before time.Duration
				var muted bool
				var candidate *ui.VideoPlayer
				change(func() {
					before, _ = old.stream.ConfirmedPosition()
					muted = app.muted
					app.openSelection([]string{path})
					if app.current != old {
						t.Error("selection replaced the active file before validation")
					}
					if q := app.candidate; q != nil {
						candidate = q.stream
						if !candidate.Preparing() || !candidate.Paused() || !candidate.Muted() || q.pending != nil {
							t.Error("candidate escaped preparation")
						}
					}
					if (candidate == nil) != (path == unsupported || path == empty) {
						t.Errorf("%s: unexpected rejection stage: %q", filepath.Base(path), app.message)
					}
				})
				wait("rejection of "+filepath.Base(path), func() bool {
					if app.current != old {
						return true
					}
					pos, ok := old.stream.ConfirmedPosition()
					return app.candidate == nil && app.message != "" && ok && (paused || pos > before+150*time.Millisecond)
				})
				change(func() {
					if app.current != old || old.stream == nil || old.file != source || !strings.Contains(app.message, reason) {
						t.Errorf("%s lost original playback or reason %q: %q", filepath.Base(path), reason, app.message)
						return
					}
					s := old.stream
					at, ok := s.ConfirmedPosition()
					volume := 0.25
					if muted && app.reduceMotion {
						volume = 0
					}
					if !ok || s.Paused() != paused || s.Rate() != 1.5 || app.muted != muted || app.volume != 0.25 ||
						s.Muted() != (muted && !app.reduceMotion) || s.Volume() != volume ||
						paused && at != before || !paused && at <= before || !old.visible || len(old.cues) != 12 ||
						len(old.danmaku.Active) == 0 || (time.Duration(old.danmaku.Last)*time.Millisecond-at).Abs() > 150*time.Millisecond ||
						len(calls) != 0 || app.candidate != nil {
						t.Errorf("changed playback, overlay or unexpected network request (%d)", len(calls))
					}
					if candidate != nil && (!candidate.Ended() || candidate.Preparing() || candidate.Ready()) {
						t.Error("failed candidate was not released before producing a picture")
					}
					t.Logf("%s paused=%v: %v -> %v, overlay=%d ms, %g×, mute=%v, volume=%g, engine mute=%v volume=%g, ReduceMotion=%v, %s",
						filepath.Base(path), paused, before, at, old.danmaku.Last, s.Rate(), app.muted, app.volume, s.Muted(), s.Volume(), app.reduceMotion, app.message)
				})
			}
			checkFailures := func(paused bool) {
				t.Helper()
				reject(unsupported, errInvalidFile.Error(), paused)
				reject(empty, errUnreadable.Error(), paused)
				reject(badHeader, "破損", paused)
				reject(badCodec, "対応形式", paused)
				reject(badFrames, "最初のフレーム", paused)
			}
			checkFailures(false)
			change(func() { app.toggleMute(old.stream) })
			reject(badFrames, "最初のフレーム", false)
			change(func() {
				old.toggle()
				old.seek(4250 * time.Millisecond)
			})
			wait("paused seek", func() bool {
				at, ok := old.stream.ConfirmedPosition()
				return ok && (at-4250*time.Millisecond).Abs() < 50*time.Millisecond &&
					(time.Duration(old.danmaku.Last)*time.Millisecond-at).Abs() < 50*time.Millisecond
			})
			checkFailures(true)

			// Overlap both native loads in a single UI turn. No earlier decoder
			// can publish a result or start fetching comments after the last drop.
			var target *playback
			change(func() {
				app.openSelection([]string{first})
				if app.candidate == nil {
					t.Error("first drop did not queue a candidate", app.message)
					return
				}
				stale := app.candidate.stream
				app.openSelection([]string{last})
				target = app.candidate
				if !stale.Ended() || stale.Preparing() || target == nil || app.current != old {
					t.Error("superseded decoder survived or committed")
					return
				}
				// The latest file is already preparing. Its first picture
				// must honor a toggle on the outgoing player.
				app.setDanmakuVisible(false)
				app.selectRate(2)
				app.toggleMute(old.stream)
				app.volume = 0.4
				app.applyAudio(old.stream)
			})
			wait("hidden last drop", func() bool {
				if app.current != target {
					return false
				}
				at, ok := target.stream.ConfirmedPosition()
				return ok && at > 200*time.Millisecond
			})
			change(func() {
				if target.visible || !target.autoFetch || target.pending != nil || len(calls) != 0 ||
					len(target.danmaku.Active) != 0 || !target.stream.Playing() || target.stream.Rate() != 2 {
					t.Error("preparing file reverted visibility, fetched comments or changed playback")
				}
				t.Logf("toggled off during preparation: %s playing at 2× without fetching", target.file)
				app.setDanmakuVisible(true)
			})
			wait("last drop", func() bool {
				return app.current == target && len(target.danmaku.Active) != 0 && target.danmaku.Last > 200
			})
			change(func() {
				s := target.stream
				if app.candidate != nil || old.stream != nil || len(old.cues) != 0 || len(old.danmaku.Active) != 0 ||
					app.message != "" || !s.Playing() || s.Rate() != 2 || s.Muted() || s.Volume() != 0.4 ||
					len(target.cues) != 1 || len(target.danmaku.Active) != 1 || target.danmaku.Active[0].Body != "sm12" ||
					len(calls) != 1 || <-calls != "sm12" {
					t.Error("switch lost the latest settings, leaked comments or fetched more than once")
				}
				t.Logf("latest drop: %s, %g×, muted=%v, volume=%g, only sm12", target.file, s.Rate(), s.Muted(), s.Volume())
			})

			// Windows can deliver the next drop inside the failed decoder's
			// Close. Model that ordering in one UI turn without racing a timer.
			change(func() {
				target.toggle()
				app.openSelection([]string{badFrames})
				failed := app.candidate
				if failed == nil {
					t.Error("missing broken candidate", app.message)
					return
				}
				ev := &mygo.FileDropEvent{Paths: []string{first}}
				app.fileDropped(ev)
				ev.Paths[0] = last
				if app.candidate != failed || app.current != target || !target.stream.Paused() {
					t.Error("drop reentered candidate cleanup")
					return
				}
				app.discardCandidate()
				app.message = "動画の最初のフレームを読み取れません"
			})
			wait("drop during candidate cleanup", func() bool {
				p := app.current
				if p == target || len(p.danmaku.Active) == 0 {
					return false
				}
				at, ok := p.stream.ConfirmedPosition()
				return ok && at > 200*time.Millisecond
			})
			change(func() {
				p := app.current
				if p.file != filepath.Base(first) || !p.stream.Playing() || app.message != "" ||
					app.candidate != nil || target.stream != nil || len(calls) != 1 || <-calls != "sm11" {
					t.Error("drop during cleanup lost the new file or fetched stale comments")
				}
				at, _ := p.stream.ConfirmedPosition()
				t.Logf("drop during cleanup: %s playing at %v, only sm11", p.file, at)
			})
		})
	}
}

// A Tester has no native Present. Advance only its visible clock to exercise
// the timeout and cleanup paths without a stalled device or a wall-clock wait.
func TestWindowsCandidateLifetime(t *testing.T) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	app := newApplication()
	defer app.close()
	app.replace(testStream(t), "old.mp4", true)
	old := app.current
	old.stream.Pause()
	old.seek(1250 * time.Millisecond)
	view := ui.NewTester(app.draw, 640, 400)
	original := old.viewport
	if original.W <= 0 || original.H <= 0 {
		t.Fatal("original movie was not laid out")
	}
	path := filepath.Join("testdata", "silent.mp4")
	start := func() *ui.VideoPlayer {
		t.Helper()
		app.openSelection([]string{path})
		view.Frame()
		if app.candidate == nil {
			t.Fatal("missing candidate", app.message)
		}
		return app.candidate.stream
	}
	q := start()
	// Let MF finish decoding. A picture alone is insufficient when it
	// has never reached a window surface.
	for until := time.Now().Add(10 * time.Second); !q.Ready() && q.Err() == nil && time.Now().Before(until); {
		time.Sleep(10 * time.Millisecond)
		view.Frame()
	}
	if !q.Ready() || !q.Preparing() || app.current != old {
		t.Fatalf("expected an unpresented picture, ready=%v preparing=%v err=%v", q.Ready(), q.Preparing(), q.Err())
	}
	view.SetWindowHidden(true)
	view.Advance(time.Minute)
	view.SetWindowHidden(false)
	view.Advance(nativeStartTimeout - time.Millisecond)
	if app.candidate == nil || app.current != old || !q.Paused() || !q.Muted() {
		t.Fatal("timeout counted hidden time or changed playback")
	}
	view.Advance(time.Millisecond)
	view.Frame() // Evaluate at the exact deadline between native video ticks.
	if app.candidate != nil || !q.Ended() || !strings.Contains(app.message, "タイムアウト") ||
		!view.HasText(app.message) || app.current != old || old.viewport != original ||
		old.danmaku.Last != 1250 || !old.stream.Paused() {
		t.Fatal("timeout failed to release only the candidate", app.message)
	}
	t.Logf("unpresented frame timed out after %s visible, 1m hidden; original viewport %.0f×%.0f at %d ms",
		nativeStartTimeout, original.W, original.H, old.danmaku.Last)
	for _, paths := range [][]string{{"unsupported.txt"}, {"one.mp4", "two.mp4"}} {
		q = start()
		app.openSelection(nil)
		if app.candidate == nil {
			t.Fatal("dialog cancellation changed the selection")
		}
		app.openSelection(paths)
		view.Advance(time.Second)
		if !q.Ended() || app.candidate != nil || app.current != old || app.message == "" {
			t.Fatal("bad selection left a stale candidate")
		}
	}
	q = start()
	s := old.stream
	app.close()
	view.Advance(time.Minute)
	if app.current != nil || app.candidate != nil || !q.Ended() || s.Playing() || old.stream != nil {
		t.Fatal("close left a decoder behind")
	}
}

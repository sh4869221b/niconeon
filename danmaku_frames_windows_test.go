//go:build windows && amd64 && mygo_danmaku_render

package main

import (
	"crypto/sha256"
	"fmt"
	"runtime"
	"slices"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Compare exact placement at equal media times. Compare BGRA hashes across
// revisions at the same cadence, since the reference version can vary by cadence.
// Use the same runner for cross-revision comparisons (fonts and GPU vary).
// TestWindowsPlayback independently measures real playback and movie frames.
func TestWindowsDanmakuFrames(t *testing.T) {
	guest, err := syntheticGuestWithKey(testWatch, danmakuThreads, newPosterKey())(t.Context(), "sm9")
	if err != nil {
		t.Fatal(err)
	}
	burst := make([]timedComment, 256)
	for i := range burst {
		burst[i] = timedComment{Body: fmt.Sprintf("弾幕 %03d", i), VposMs: 5000, Commands: []string{"naka", "cyan"}}
		if i%5 == 0 {
			burst[i].Commands = []string{"ue", "yellow"}
		}
	}
	for _, tc := range []struct {
		name string
		rows []timedComment
	}{
		{"first-burst", burst}, {"guest", guest.rows},
	} {
		t.Run(tc.name, func(t *testing.T) {
			runtime.LockOSThread()
			defer runtime.UnlockOSThread()
			const w, h = 640, 360
			cues := makeDanmakuCues(tc.rows)
			pixels := make([]byte, 4*w*h)
			var normal [31][]ui.Rect
			for _, rate := range []int{1, 2} {
				renderer, err := ui.NewTestFrames(w, h)
				if err != nil {
					t.Fatal(err)
				}
				defer renderer.Release()
				var d danmakuOverlay
				var ms int64
				rec := ui.NewRecorder(func(c *ui.Context) {
					d.draw(c, ui.Rect{W: w, H: h}, cues, ms)
				}, ui.RecorderOptions{Width: w, Height: h})
				defer rec.Close()
				sequence := sha256.New()
				var initial [sha256.Size]byte
				var first time.Duration
				var samples []time.Duration
				for tick := 0; tick <= 60; tick += rate {
					ms = 5000 + int64(tick)*1000/60
					start := time.Now()
					scene := rec.Frame(time.Duration(tick/rate) * time.Second / 60)
					if err := renderer.Draw(scene); err != nil {
						t.Fatal(err)
					}
					if err := renderer.Read(pixels, w, h); err != nil {
						t.Fatal(err)
					}
					elapsed := time.Since(start)
					if tick == 0 {
						first = elapsed
					} else {
						samples = append(samples, elapsed)
					}
					// Check every visible row in paint order, including ties
					// and duplicates. The guest fixture has two identical rows.
					n := 0
					for _, cue := range cues {
						if cue.start <= ms && ms < cue.end {
							if n >= len(d.active) || d.active[n].row != cue.row {
								t.Fatalf("%dms: expected row %d at %d", ms, cue.row, n)
							}
							n++
						}
					}
					if len(d.active) != n || n == 0 {
						t.Fatalf("%dms: active=%d want %d", ms, len(d.active), n)
					}
					if tick%2 != 0 {
						continue
					}
					bounds := make([]ui.Rect, n)
					for i := range d.active {
						bounds[i] = d.active[i].bounds(ui.Rect{W: w, H: h}, ms)
					}
					if rate == 1 {
						normal[tick/2] = bounds
					} else if !slices.Equal(normal[tick/2], bounds) {
						t.Fatalf("2x placement differs at %dms", ms)
					}
					hash := sha256.Sum256(pixels)
					if tick == 0 {
						initial = hash
					}
					if tick == 60 && initial == hash {
						t.Fatal("no visible movement")
					}
					sequence.Write(hash[:])
				}
				slices.Sort(samples)
				t.Logf("%s %dx D3D11 draw + readback: first=%v median=%v p95=%v initial=%x",
					tc.name, rate, first, samples[len(samples)/2], samples[(95*len(samples)-1)/100], initial)
				t.Logf("PARITY %s %dx 31 samples %x", tc.name, rate, sequence.Sum(nil))
			}
		})
	}
}

package main

import (
	"crypto/sha256"
	"fmt"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/danmaku"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
	media "github.com/sh4869221b/niconico-mygo-shared/playback"
)

// Consecutive fixed comments overlap in time for longer than the old
// eight-second seek window. The short A is followed by a faster long
// comment, then two identical cues arriving with the same timestamp.
func placementCues(burst int) []danmakuCue {
	var rows []timedComment
	for i := range 7 {
		rows = append(rows, timedComment{Body: fmt.Sprint("上", i), VposMs: int64(i * 1700), Commands: []string{"ue"}})
	}
	rows = append(rows,
		timedComment{Body: "A", VposMs: 10500, Commands: []string{"small", "red"}},
		timedComment{Body: "下固定\n二行", VposMs: 10700, Commands: []string{"shita", "green"}},
		timedComment{Body: strings.Repeat("速い長文", 8), VposMs: 11300, Commands: []string{"big", "cyan"}},
		timedComment{Body: "上7", VposMs: 11900, Commands: []string{"ue"}},
		timedComment{Body: "同じ", VposMs: 12000},
		timedComment{Body: "同じ", VposMs: 12000},
	)
	for i := range burst {
		rows = append(rows, timedComment{Body: fmt.Sprintf("集中 %02d", i), VposMs: 12000,
			Commands: []string{[]string{"big", "medium", "small"}[i%3]}})
	}
	return makeDanmakuCues(rows)
}

func TestDanmakuPlacementPlaybackAndSeek(t *testing.T) {
	// Keep the cross-timeline pixel comparison at a supported fixed rate.
	// At display refresh, also check every target against a static draw in
	// the same glyph cache. DirectWrite can change edge coverage between
	// cold and warm rasterizations of the same ClearType glyph.
	t.Run("display", func(t *testing.T) { checkPlacementClock(t, 0) })
	t.Run("30fps", func(t *testing.T) { checkPlacementClock(t, 30) })
}

func checkPlacementClock(t *testing.T, fps int) {
	for _, burst := range []int{0, 18} {
		t.Run(fmt.Sprintf("burst-%d", burst), func(t *testing.T) {
			a := newApplication()
			defer a.close()
			a.replace(testStream(t), "配置.mp4", false)
			p := a.current
			p.cues = placementCues(burst)
			p.danmakuFPS = fps
			const target = 13 * time.Second
			static := false
			var reference danmakuOverlay
			view := ui.NewTester(func(c *ui.Context) {
				ui.Column(c).Fill().Children(func() {
					if !static {
						p.drawVideo(c)
						return
					}
					ui.Box(c).FillWidth().Grow(1).MinWidth(0).MinHeight(0).Clip().Children(func() {
						ui.Video(c, p.stream).Fill().Fit(ui.Contain).Background(ui.RGB(0, 0, 0))
						vw, vh := p.stream.Size()
						r := p.viewport
						reference.draw(c, danmaku.Bounds(r, media.VideoBounds(r, vw, vh)), p.cues, target.Milliseconds())
					})
				})
			}, 640, 360)
			play := func(rate int) {
				t.Helper()
				p.seek(0)
				if !p.setRate(float64(rate)) {
					t.Fatal("could not select rate")
				}
				if p.stream.Paused() {
					p.toggle()
				}
				view.Frame()
				for range 26 {
					view.Advance(500 * time.Millisecond / time.Duration(rate))
					view.Frame()
				}
				if p.stream.Position() != target {
					t.Fatalf("%dx playback reached %v", rate, p.stream.Position())
				}
				p.toggle()
				view.Frame()
			}
			for _, size := range [][3]int{{640, 360, 1}, {427, 250, 2}} {
				w, h, scale := size[0], size[1], size[2]
				view.SetScale(float32(scale))
				view.SetSize(w, h)
				play(1)
				want := slices.Clone(p.danmaku.Active)
				pixels := sha256.Sum256(view.Image().Pix)
				rows := []uint16{7, 6, 9, 8, 11, 12}
				for i := range burst {
					rows = append(rows, uint16(13+i))
				}
				rows = append(rows, 10)
				checkSeekRows(t, p, target, rows...)
				check := func(stage string) {
					t.Helper()
					view.Frame()
					if p.stream.Position() != target || p.danmaku.Last != target.Milliseconds() ||
						!slices.Equal(want, p.danmaku.Active) || fps > 0 && sha256.Sum256(view.Image().Pix) != pixels {
						t.Fatalf("%s: time, placement, order or pixels changed at %dx%d scale %d", stage, w, h, scale)
					}
					if fps == 0 {
						live := sha256.Sum256(view.Image().Pix)
						static = true
						view.Frame()
						if !slices.Equal(want, reference.Active) || sha256.Sum256(view.Image().Pix) != live {
							t.Fatalf("%s: display-synced frame differs from static target at %dx%d scale %d", stage, w, h, scale)
						}
						static = false
						view.Frame()
					}
				}
				check("1x playback")
				p.seek(20 * time.Second)
				view.Frame()
				p.seek(target)
				check("backward seek")
				p.seek(target)
				check("repeated seek")
				p.seek(0)
				view.Frame()
				// A resize at the start discards the later assigned positions.
				view.SetSize(w-31, h-19)
				view.SetSize(w, h)
				p.seek(target)
				check("cold forward seek")
				view.SetSize(w-31, h-19)
				view.SetSize(w, h)
				check("resize round trip")
				play(2)
				check("2x playback")
				t.Logf("%dx%d scale %d: 1x, seeks, resize and 2x match %d rows, image=%x", w, h, scale, len(want), pixels)
			}
		})
	}
}

// Reference from f803a5e: the old per-row rule, without the span-skip
// optimization. Use exactly the same measured captions in both arms.
func priorLanePositions(items []drawnComment, width, height float32) []drawnComment {
	out := slices.Clone(items)
	step := max(2, height/120)
	var rows [3][]commentBox
	var overflow [3]int
	for i := range rows {
		rows[i] = make([]commentBox, max(1, int(height/step)))
	}
	for i := range out {
		c := &out[i]
		pos := c.Style.Position
		lane := rows[pos]
		n := min(len(lane), max(1, int((c.Height+2+step-0.001)/step)))
		first, free := 0, 0
		gap := max(4, height/30)
		for _, b := range lane {
			if b.End > c.Start && (pos != scrollComment || b.X(c.Start, width)+b.Width+gap > width ||
				b.X(b.End, width)+b.Width+gap > c.X(b.End, width)) {
				first += free + 1
				free = 0
				continue
			}
			if free++; free == n {
				break
			}
		}
		if free < n {
			first = (overflow[pos] % (len(lane) / n)) * n
			overflow[pos]++
		} else {
			for j := first; j < first+n; j++ {
				lane[j] = c.Box
			}
		}
		c.Y = float32(first) * step
		if pos == bottomComment {
			c.Y = max(0, height-c.Height-c.Y)
		}
	}
	return out
}

type overlapSample struct {
	moving, mixed, fixed int // distinct pairs
	pairMS               int64
	areaMS               float64 // sum of clipped rectangle intersections in DIP²·ms
}

// Independently sample the renderer's clipped rectangles, not the
// planner's collision predicate. This is not a count of glyph pixels.
func sampleOverlaps(items []drawnComment, r ui.Rect) (s overlapSample) {
	const step = 10
	for i, a := range items {
		for _, b := range items[:i] {
			h := min(r.H, a.Y+a.Height, b.Y+b.Height) - max(0, a.Y, b.Y)
			if h <= 0 {
				continue
			}
			seen := false
			for ms := max(a.Start, b.Start, 0) + step/2; ms < min(a.End, b.End); ms += step {
				u, v := a.Bounds(r, ms), b.Bounds(r, ms)
				w := min(r.W, u.X+u.W, v.X+v.W) - max(0, u.X, v.X)
				if w > 0 {
					seen = true
					s.pairMS += step
					s.areaMS += float64(w * h * step)
				}
			}
			if seen {
				switch {
				case a.Style.Position == scrollComment && b.Style.Position == scrollComment:
					s.moving++
				case a.Style.Position != scrollComment && b.Style.Position != scrollComment:
					s.fixed++
				default:
					s.mixed++
				}
			}
		}
	}
	return s
}

func TestDanmakuPlacementComparison(t *testing.T) {
	reply, err := syntheticGuestWithKey(testWatch, danmakuThreads, newPosterKey())(t.Context(), "sm9")
	if err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct {
		name string
		cues []danmakuCue
	}{
		{"guest", makeDanmakuCues(reply.rows)},
		{"chain", placementCues(0)},
		{"crowded", placementCues(18)},
	} {
		t.Run(tc.name, func(t *testing.T) {
			r := ui.Rect{W: 640, H: 360}
			var d danmakuOverlay
			var ms int64
			view := ui.NewTester(func(c *ui.Context) { d.draw(c, r, tc.cues, ms) }, 640, 360)
			var items []drawnComment
			for len(items) < len(tc.cues) {
				start := tc.cues[len(items)].Start
				// Scrolling labels are still at the right edge at entrance.
				// Count only labels that have actually reached the canvas.
				ms = start + 250
				view.Frame()
				for _, c := range d.Active {
					if c.Start == start && c.Bounds(r, ms).W > 0 && c.Y < r.H {
						items = append(items, c)
					}
				}
				if len(items) < len(tc.cues) && tc.cues[len(items)].Start == start {
					t.Fatalf("lost cue at %d ms", ms)
				}
			}
			if len(items) != len(tc.cues) {
				t.Fatalf("got %d entries, want %d", len(items), len(tc.cues))
			}
			for i, c := range items {
				cue := tc.cues[i]
				if c.Row != cue.Row || c.Body != cue.Body || c.Style != cue.Style || c.Start != cue.Start || c.End != cue.End {
					t.Fatalf("changed order or semantics at index %d", i)
				}
			}
			before := sampleOverlaps(priorLanePositions(items, r.W, r.H), r)
			after := sampleOverlaps(items, r)
			t.Logf("unchanged entrance order, %d/%d shown. Pairs (moving, mixed, fixed), pair-ms and DIP²·ms: %+v -> %+v",
				len(items), len(tc.cues), before, after)
			if before.areaMS == 0 || tc.name != "crowded" && after.areaMS != 0 ||
				tc.name == "crowded" && (after.areaMS == 0 || after.areaMS >= before.areaMS) {
				t.Fatal("expected clear mixed paths when possible, and reduced overlap under saturation")
			}
		})
	}
}

package main

import (
	"bytes"
	"reflect"
	"strconv"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestDanmakuPrewarmKeepsRenderedFrames(t *testing.T) {
	// Use the same device origin, clock, font state and paint hook for both
	// arms. A blank frame isolates the two pixel captures from prior damage.
	cues := benchmarkCues(true, true)
	var control, candidate danmakuOverlay
	var selected *danmakuOverlay
	r := ui.Rect{W: 320, H: 180}
	var ms, frame int64
	view := ui.NewTesterWith(func(c *ui.Context) {
		if selected == nil {
			return
		}
		d := selected
		box := ui.Box(c).Size(r.W, r.H)
		d.draw(c, r, cues, ms)
		revision := d.prewarm.revision
		box.DrawOver(func(p *ui.Painter, bounds ui.Rect) {
			if d == &candidate {
				d.prepareFrame(bounds, p.Scale(), cues, ms, time.UnixMilli(frame), revision)
			}
		})
	}, 450, 300, ui.TesterOptions{Now: time.Unix(1, 0)})
	prepared := false
	for i, at := range []int64{0, 16, 32, 50, 66, 83, 100, 150, 200, 800, 3000, 100, 125, 150, 200, 225, 250} {
		ms, frame = at, int64(i)
		selected = nil
		switch i {
		case 9:
			// Reference the original resize path, which measured every cue again.
			clear(control.measures)
			r.W = 380
		case 10:
			view.SetScale(1.5)
		case 13:
			clear(control.measures)
			r.W = 280
		case 14:
			clear(control.measures)
			r.H = 160
		case 15:
			cues = cues[50:]
			control.invalidateLayout()
			candidate.invalidateLayout()
		}
		view.Frame()
		selected = &control
		view.Frame()
		before := view.Image()
		selected = nil
		view.Frame()
		selected = &candidate
		view.Frame()
		after := view.Image()
		if !reflect.DeepEqual(control.active, candidate.active) {
			t.Fatalf("placement or dimensions differ at frame %d, %d ms", i, at)
		}
		if before.Bounds() != after.Bounds() || !bytes.Equal(before.Pix, after.Pix) {
			t.Fatalf("raster differs at frame %d, %d ms (%v / %v)", i, at, before.Bounds(), after.Bounds())
		}
		prepared = prepared || len(candidate.prewarm.prepared) > 0
	}
	if !prepared {
		t.Fatal("comparison never warmed a measurement")
	}
}

func pendingDanmaku(t *testing.T, n *playback) ([]danmakuCue, ui.Rect, uint64) {
	t.Helper()
	cues := benchmarkCues(false, true)
	for i := range cues {
		cues[i].start += 1100
	}
	rect := ui.Rect{W: 320, H: 180}
	n.danmaku.width, n.danmaku.height = rect.W, rect.H
	n.danmaku.prewarm.setScale(1)
	n.danmaku.prepareUpcoming(cues, 0, func() bool { return true })
	if len(n.danmaku.prewarm.prepared) != danmakuMeasuresPerFrame {
		t.Fatal("test setup did not prepare the upcoming frame")
	}
	return cues, rect, n.danmaku.prewarm.revision
}

func TestDanmakuPrewarmPromotesPreparedDimensions(t *testing.T) {
	n := &playback{}
	cues, _, _ := pendingDanmaku(t, n)
	d := &n.danmaku
	key := cues[0].measureKey()
	want, ok := d.prewarm.prepared[key]
	if !ok {
		t.Fatal("first upcoming cue was not prepared")
	}
	if got := d.measure(cues[0]); got != want || d.measures[key] != want {
		t.Fatal("draw did not use the prepared dimensions")
	}
	if _, ok := d.prewarm.prepared[key]; ok {
		t.Fatal("a consumed entry remained in the speculative cache")
	}
}

func TestDanmakuPrewarmRetains96Dimensions(t *testing.T) {
	const limit = 96
	cues := benchmarkCues(false, true)[:limit+1]
	for i := range cues {
		start := 1000 + int64(i)
		cues[i].end += start - cues[i].start
		cues[i].start = start
	}
	var d danmakuOverlay
	var ms int64
	r := ui.Rect{W: 320, H: 180}
	view := ui.NewTester(func(c *ui.Context) { d.draw(c, r, cues, ms) }, 420, 250)
	view.Frame()
	for range (len(cues) + 3) / 4 {
		d.prepareUpcoming(cues, ms, func() bool { return true })
	}
	if got := len(d.prewarm.prepared); got != limit {
		t.Fatalf("retained %d dimensions, want %d", got, limit)
	}
	if _, ok := d.prewarm.prepared[cues[limit-1].measureKey()]; !ok {
		t.Fatal("96th dimension was not prepared")
	}
	nextKey := cues[limit].measureKey()
	if _, ok := d.prewarm.prepared[nextKey]; ok {
		t.Fatal("97th dimension exceeded the cache limit")
	}

	firstKey := cues[0].measureKey()
	want := d.prewarm.prepared[firstKey]
	ms = cues[0].start
	view.Frame()
	if got, ok := d.measures[firstKey]; !ok || got != want || len(d.prewarm.prepared) != limit-1 {
		t.Fatal("drawing the first cue did not consume its prepared dimension")
	}
	d.prepareUpcoming(cues, ms, func() bool { return true })
	if _, ok := d.prewarm.prepared[nextKey]; !ok || len(d.prewarm.prepared) != limit {
		t.Fatal("97th dimension did not use the slot freed by drawing")
	}
}

func TestDanmakuPrewarmBudgets(t *testing.T) {
	n := &playback{}
	cues, rect, _ := pendingDanmaku(t, n)
	d := &n.danmaku
	d.prewarm.reset()
	visited := 0
	d.prepareUpcoming(cues, 0, func() bool {
		ok := visited == 0
		visited++
		return ok
	})
	if len(d.prewarm.prepared) != 1 {
		t.Fatal("another measurement started after the deadline")
	}

	d.prewarm.reset()
	// Give the retention test enough eligible cues within the lookahead.
	for i := range cues {
		cues[i].start = 100 + int64(i)
	}
	for range 50 {
		d.prepareUpcoming(cues, 0, func() bool { return true })
	}
	if len(d.prewarm.prepared) != danmakuPreparedLimit {
		t.Fatal("prepared cache limit was not applied")
	}

	d.prewarm.reset()
	d.measures = make(map[commentMeasureKey]commentMeasure)
	for _, cue := range cues[:danmakuScanLimit] {
		d.measures[cue.measureKey()] = commentMeasure{fitWidth: d.width}
	}
	visited = 0
	d.prepareUpcoming(cues, 0, func() bool {
		visited++
		return true
	})
	if visited != danmakuScanLimit || len(d.prewarm.prepared) != 0 {
		t.Fatal("cache hits exceeded the lookahead scan limit")
	}

	for i := 200; i < len(cues); i++ {
		cues[i].start += danmakuLookaheadMS
	}
	d.next = 200
	d.prepareUpcoming(cues, 0, func() bool { return true })
	if len(d.prewarm.prepared) != 0 {
		t.Fatal("measured outside the media-time horizon")
	}

	d.next = 0
	revision := d.prewarm.revision
	d.prepareFrame(ui.Rect{W: rect.W + 20, H: rect.H}, 1, cues, 0, time.UnixMilli(16), d.prewarm.revision)
	if len(d.prewarm.prepared) != 0 || revision == d.prewarm.revision {
		t.Fatal("prepared against a stale video rectangle")
	}
}

func TestDanmakuWidthOnlyReusesMovingMeasurements(t *testing.T) {
	for _, tc := range []struct {
		name                      string
		changeHeight, changeScale bool
		wantScroll                bool
	}{
		{name: "width only", wantScroll: true},
		{name: "height", changeHeight: true},
		{name: "DPI then width", changeScale: true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			cues := makeDanmakuCues([]timedComment{
				{Body: "移動", VposMs: 1000},
				{Body: "固定\n複数行", VposMs: 1000, Commands: []string{"ue"}},
			})
			r := ui.Rect{W: 320, H: 180}
			var d danmakuOverlay
			ms := int64(1100)
			view := ui.NewTester(func(c *ui.Context) { d.draw(c, r, cues, ms) }, 440, 260)
			if len(d.active) != 2 || len(d.measures) != 2 {
				t.Fatal("initial geometry was not measured")
			}
			scroll, fixed := cues[0].measureKey(), cues[1].measureKey()
			if scroll.fixed || !fixed.fixed {
				t.Fatal("fixture lacks distinct measurement modes")
			}
			want := d.measures[scroll]
			// Leave both keys outside the seek replay window so misses cannot
			// silently repopulate the cache and hide an unnecessary measurement.
			ms = 20000
			view.Frame()
			if tc.changeScale {
				view.SetScale(1.5)
				view.SetScale(1)
			}
			r.W = 390
			if tc.changeHeight {
				r.H = 220
			}
			view.Frame()
			got, ok := d.measures[scroll]
			if ok != tc.wantScroll || ok && want != got {
				t.Fatalf("moving geometry after resize: present %t, value %v", ok, got)
			}
			if _, ok := d.cachedMeasure(fixed); ok {
				t.Fatal("old fixed geometry accepted at a new width")
			}
			if len(d.active) != 0 {
				t.Fatal("expired comments returned on resize")
			}
		})
	}
}

func TestDanmakuPrewarmsFixedTextAgainAtNewWidth(t *testing.T) {
	cues := makeDanmakuCues([]timedComment{
		{Body: strings.Repeat("固定の長い行", 12) + "\n短い行", VposMs: 2000, Commands: []string{"ue", "big"}},
	})
	var d danmakuOverlay
	r := ui.Rect{W: 220, H: 180}
	ms := int64(2000)
	view := ui.NewTester(func(c *ui.Context) { d.draw(c, r, cues, ms) }, 440, 260)
	key := cues[0].measureKey()
	old, ok := d.cachedMeasure(key)
	if !ok || !key.fixed {
		t.Fatal("fixed text was not measured at the initial width")
	}
	ms, r.W = 100, 390
	view.Frame()
	if _, ok := d.cachedMeasure(key); ok {
		t.Fatal("stale fixed measurement accepted after resize")
	}
	d.prepareUpcoming(cues, ms, func() bool { return true })
	prepared, ok := d.prewarm.prepared[key]
	if !ok || prepared.fitWidth != r.W || prepared.fontSize <= old.fontSize {
		t.Fatalf("did not refit the upcoming lines: old %v, prepared %v", old, prepared)
	}
	ms = 2000
	view.Frame()
	if got, ok := d.cachedMeasure(key); !ok || got != prepared || len(d.measures) != 1 || len(d.prewarm.prepared) != 0 {
		t.Fatal("fixed text did not replace its single cached value")
	}
}

// A whole burst can be inside a moving cue's path before any of its
// fixed labels are due, even beyond the speculative time horizon.
func TestDanmakuFixedReservationBudget(t *testing.T) {
	for _, tc := range []struct {
		moving   int
		at       int64
		distinct bool
	}{
		{1, 3999, true}, {64, 2000, true}, {2, 3000, false},
	} {
		rows := make([]timedComment, nativeCommentLimit)
		for i := range rows {
			if i < tc.moving {
				rows[i] = timedComment{Body: "流れる", VposMs: 1000}
				continue
			}
			body := "固定"
			if tc.distinct {
				body += strconv.Itoa(i)
			}
			rows[i] = timedComment{Body: body, VposMs: tc.at, Commands: []string{"ue"}}
		}
		cues := makeDanmakuCues(rows)
		var d danmakuOverlay
		r := ui.Rect{W: 640, H: 360}
		var frame time.Time
		view := ui.NewTesterWith(func(c *ui.Context) {
			frame = c.Now()
			d.draw(c, r, cues, 0)
		}, 640, 360, ui.TesterOptions{Now: time.Unix(1, 0)})
		view.Frame()
		if len(d.active) != tc.moving || d.next != tc.moving || d.prewarm.frame != frame {
			t.Fatalf("changed entrances or did not charge the frame for %+v", tc)
		}
		d.prepareFrame(r, d.prewarm.scale, cues, 0, frame, d.prewarm.revision)
		want := 2
		if tc.distinct {
			want = 1 + danmakuMeasuresPerFrame
		}
		if len(d.measures) != want || len(d.prewarm.prepared) != 0 {
			t.Fatalf("%+v: measured %d, prepared %d", tc, len(d.measures), len(d.prewarm.prepared))
		}
		for j, b := range d.placement.boxes[tc.moving:] {
			if (b.end != 0) != (j < danmakuMeasuresPerFrame) {
				t.Fatalf("%+v: fixed slot %d was reserved incorrectly", tc, j)
			}
		}
		t.Logf("at %d ms, %d moving and %d future fixed labels: %d reserved, %d distinct future measurements", tc.at, tc.moving, len(rows)-tc.moving, danmakuMeasuresPerFrame, len(d.measures)-1)
	}
}

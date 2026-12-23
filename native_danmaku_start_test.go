package main

import (
	"fmt"
	"slices"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/danmaku"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func openingCues(n int) []danmakuCue {
	rows := make([]timedComment, n)
	for i := range rows {
		rows[i] = timedComment{Body: fmt.Sprintf("弾幕 %04d", i), VposMs: 1000}
		if i%9 < 2 {
			rows[i].Commands = []string{[]string{"ue", "shita"}[i%9]}
		}
	}
	return makeDanmakuCues(rows)
}

func TestOpeningPrefixAndInvalidation(t *testing.T) {
	cs := openingCues(600)
	r := ui.Rect{W: 960, H: 540}
	var d danmakuOverlay
	d.syncSource(cs)
	v := d.openingView(r, 1)
	fresh := func() *openingWork {
		w := &openingWork{view: v, ready: make(chan openingMeasure, openingLimit)}
		d.opening = w
		return w
	}
	extent := func(string, ui.Font, float32, bool) (float32, float32) { return 80, 32 }
	w := fresh()
	w.measure(cs, extent, time.Now().Add(time.Minute))
	b := d.adoptOpening(v)
	if !w.canceled.Load() || b == nil || len(b.Entries) != openingLimit || d.adoptOpening(v) != b {
		t.Fatal("lost bounded prefix")
	}
	for _, view := range []openingView{{960, 540, 2, 26}, {800, 540, 1, 26}, {960, 480, 1, 26}, {960, 540, 1, 32}} {
		w = fresh()
		w.measure(cs[:1], extent, time.Now().Add(time.Minute))
		if d.adoptOpening(view) != nil || !w.canceled.Load() {
			t.Fatal(view)
		}
	}
	cs[2] = cs[1]
	cs[3].Start = openingWindowMS + 1
	w = fresh()
	w.measure(cs, extent, time.Now().Add(time.Minute))
	if len(d.adoptOpening(v).Entries) != 2 {
		t.Fatal("duplicate or late entry")
	}
	for _, invalidate := range []func(){d.rebuildActive, func() { d.syncSource(slices.Clone(cs)) }, func() { d.setFontSize(32) }} {
		w = fresh()
		invalidate()
		if !w.canceled.Load() || d.opening != nil {
			t.Fatal("stale worker")
		}
	}
}

func TestOpeningPlaybackNeverWaits(t *testing.T) {
	cs := openingCues(32)
	d := danmakuOverlay{}
	d.syncSource(cs)
	v := d.openingView(ui.Rect{W: 640, H: 360}, 1)
	w := &openingWork{view: v, ready: make(chan openingMeasure, openingLimit)}
	d.opening = w
	began, release, done := make(chan struct{}), make(chan struct{}), make(chan struct{})
	go func() {
		defer close(done)
		w.measure(cs, func(string, ui.Font, float32, bool) (float32, float32) {
			close(began)
			<-release
			return 80, 32
		}, time.Now().Add(time.Minute))
	}()
	<-began
	if d.adoptOpening(v) != nil || !w.canceled.Load() {
		t.Fatal("waited for missing measurements")
	}
	close(release)
	<-done
	if len(w.ready) != 0 {
		t.Fatal("published a canceled native measurement")
	}
}

func TestOpeningAndColdPositionsMatch(t *testing.T) {
	cs := openingCues(96)
	r := ui.Rect{W: 960, H: 540}
	var cold, early danmakuOverlay
	w := &openingWork{view: early.openingView(r, 1), ready: make(chan openingMeasure, openingLimit)}
	early.opening = w
	w.measure(cs, ui.MeasureTextExtent, time.Now().Add(time.Minute))
	b := early.adoptOpening(w.view)
	if b == nil {
		t.Fatal("empty batch")
	}
	var at int64
	rec := ui.NewRecorder(func(c *ui.Context) {
		cold.Draw(c, r, cs, at, nil)
		early.Draw(c, r, cs, at, b)
	}, ui.RecorderOptions{Width: 960, Height: 540})
	defer rec.Close()
	for i, ms := range []int64{0, 33, 500, 999, 1000, 1500, 3999, 4000} {
		at = ms
		rec.Frame(time.Duration(i) * time.Second / 60)
		if !slices.Equal(cold.Active, early.Active) {
			t.Fatalf("geometry or order changed at %d", ms)
		}
	}
	if len(b.Entries) != 0 {
		t.Fatal("batch was not consumed")
	}
}

func BenchmarkOpeningAvailable(b *testing.B) {
	for _, n := range []int{256, 4200} {
		cs := openingCues(n)
		for _, warm := range []bool{false, true} {
			b.Run(fmt.Sprint(n, "/", warm), func(b *testing.B) {
				r := ui.Rect{W: 960, H: 540}
				b.ReportAllocs()
				for b.Loop() {
					b.StopTimer()
					var d danmakuOverlay
					var batch *danmaku.StartMetrics
					if warm {
						w := &openingWork{view: d.openingView(r, 1), ready: make(chan openingMeasure, openingLimit)}
						d.opening = w
						w.measure(cs, ui.MeasureTextExtent, time.Now().Add(time.Minute))
					}
					rec := ui.NewRecorder(func(c *ui.Context) { d.Draw(c, r, cs, 50, batch) }, ui.RecorderOptions{Width: 960, Height: 540})
					b.StartTimer()
					if warm {
						batch = d.adoptOpening(d.opening.view)
					}
					rec.Frame(0)
					b.StopTimer()
					rec.Close()
					b.StartTimer()
				}
			})
		}
	}
}

func TestStaleLookaheadCannotConsumeOpening(t *testing.T) {
	var d danmakuOverlay
	cues := openingCues(32)
	d.syncSource(cues)
	rev := d.Prewarm.Revision
	d.rebuildActive()
	w := &openingWork{}
	d.opening = w
	d.prepareFrame(ui.Rect{W: 640, H: 360}, 1, cues, 0, time.Now(), rev)
	if d.opening != w || w.canceled.Load() {
		t.Fatal("stale paint discarded the new batch")
	}
}

func TestOpeningCandidateUsesAppearanceTime(t *testing.T) {
	cs := openingCues(4200)
	if openingCandidate(cs) || !openingCandidate(cs[:openingLimit]) || openingCandidate(cs[:7]) {
		t.Fatal("unexpected first-picture batch size")
	}
	for i := range cs {
		cs[i].Start = int64(i * 4)
	}
	if !openingCandidate(cs) {
		t.Fatal("continuous load mistaken for a simultaneous burst")
	}
	for i := range cs {
		cs[i].Start += openingWindowMS
	}
	if openingCandidate(cs) {
		t.Fatal("started a shaper for a sparse opening")
	}
}

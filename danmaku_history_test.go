package main

import (
	"crypto/sha256"
	"fmt"
	"slices"
	"testing"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func checkLiveCues(t *testing.T, cues []danmakuCue, ms int64, got []drawnComment) {
	t.Helper()
	n := 0
	for _, c := range cues {
		if c.start > ms || c.end <= ms {
			continue
		}
		if n >= len(got) || got[n].row != c.row || got[n].start != c.start || got[n].end != c.end ||
			got[n].style != c.style || got[n].body != c.body {
			t.Fatalf("at %d, missing or changed cue %d in slot %d", ms, c.row, n)
		}
		n++
	}
	if n != len(got) {
		t.Fatalf("at %d, got %d live labels, want %d", ms, len(got), n)
	}
}

// Seeking to the end used to shape all 15,000 distinct bodies because
// no two successive entrances are a full lifetime apart.
func TestDanmakuBoundedColdSeek(t *testing.T) {
	rows := make([]timedComment, nativeCommentLimit)
	for i := range rows {
		rows[i] = timedComment{VposMs: 1000 + int64(i)*240, Body: fmt.Sprintf("弾幕 %05d", i)}
	}
	cues := makeDanmakuCues(rows)
	target := cues[len(cues)-1].start + 120
	var d danmakuOverlay
	r := ui.Rect{W: 640, H: 360}
	ms := target
	view := ui.NewTester(func(c *ui.Context) { d.draw(c, r, cues, ms) }, 640, 360)
	view.Frame()
	want := slices.Clone(d.active)
	checkLiveCues(t, cues, target, want)
	if len(want) != 17 || len(d.measures) >= len(want)+placementHistory {
		t.Fatalf("cold seek: %d active, %d measured", len(want), len(d.measures))
	}
	cut := d.placement.cut
	pixels := sha256.Sum256(view.Image().Pix)
	t.Logf("cold seek to %d ms: %d/%d measured, %d live, last cut %d ms", ms, len(d.measures), len(cues), len(want), cut)
	check := func() {
		t.Helper()
		ms = target
		view.Frame()
		if !slices.Equal(d.active, want) || sha256.Sum256(view.Image().Pix) != pixels {
			t.Fatal("playback and cold seek differ")
		}
	}
	// Play through the last boundary without issuing a seek at the cut.
	d = danmakuOverlay{}
	for ms = cut - 1500; ms < target; ms += 100 {
		view.Frame()
		checkLiveCues(t, cues, ms, d.active)
	}
	check()
	ms = cut - 1
	view.Frame()
	check()
	r.W, r.H = 427, 250
	view.Frame()
	checkLiveCues(t, cues, ms, d.active)
	r.W, r.H = 640, 360
	check()
}

func TestDanmakuExpiredFixedInsideLiveRun(t *testing.T) {
	rows := make([]timedComment, nativeCommentLimit)
	for i := range rows[:len(rows)-3] {
		rows[i] = timedComment{VposMs: 250, Body: fmt.Sprintf("固定 %05d", i), Commands: []string{"ue"}}
	}
	copy(rows[len(rows)-3:], []timedComment{
		{VposMs: 1000, Body: "先行"},
		{VposMs: 1550, Body: "後続"},
		{VposMs: 3250, Body: "上", Commands: []string{"ue"}},
	})
	cues := makeDanmakuCues(rows)
	var d danmakuOverlay
	view := ui.NewTester(func(c *ui.Context) { d.draw(c, ui.Rect{W: 640, H: 360}, cues, 3250) }, 640, 360)
	view.Frame()
	checkLiveCues(t, cues, 3250, d.active)
	if len(d.active) != 3 || len(d.measures) != 3 || len(d.placement.fixedOrder) != 1 {
		t.Fatalf("measured %d, live %d, fixed order %d", len(d.measures), len(d.active), len(d.placement.fixedOrder))
	}
	t.Logf("%d fixed labels just expired between live entrances, measured only %d live labels", len(rows)-3, len(d.measures))
}

func TestDanmakuHistoryPlaybackAndSeek(t *testing.T) {
	cues := benchmarkCues(true, true)
	var playing, cold danmakuOverlay
	var ms int64
	r := ui.Rect{W: 427, H: 250}
	view := ui.NewTester(func(c *ui.Context) { playing.draw(c, r, cues, ms) }, 427, 250)
	other := ui.NewTester(func(c *ui.Context) { cold.draw(c, r, cues, ms) }, 427, 250)
	view.Frame()
	if len(playing.placement.cuts) < 2 {
		t.Fatal("mixed fixture did not cross multiple history boundaries")
	}
	for _, at := range playing.placement.cuts {
		for ; ms < at-1; ms = min(ms+500, at-1) {
			view.Frame()
		}
		for _, ms = range []int64{at - 1, at, at + 1} {
			view.Frame()
			checkLiveCues(t, cues, ms, playing.active)
			cold = danmakuOverlay{}
			other.Frame()
			if !slices.Equal(playing.active, cold.active) {
				t.Fatalf("placements or order differ at %d ms", ms)
			}
			live := len(cold.active)
			if len(cold.measures) >= live+max(placementHistory, live)+danmakuMeasuresPerFrame {
				t.Fatalf("at %d ms with %d live, measured %d", ms, live, len(cold.measures))
			}
		}
	}
	t.Logf("mixed playback and cold seeks match around %d cuts: %v", len(playing.placement.cuts), playing.placement.cuts)
}

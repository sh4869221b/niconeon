package main

import (
	"testing"
	"time"
)

type clockSample struct {
	wall        time.Time
	media, span time.Duration
}

// The native clock keeps advancing if the test goroutine is descheduled
// between ConfirmedPosition and time.Now. Bracket two adjacent reads and
// use the narrower interval, independent of the requested or measured rate.
// Both reads must be confirmed. Keep the full span for diagnostics.
func sampleClock(now func() time.Time, position func() (time.Duration, bool)) (clockSample, bool) {
	before := now()
	first, ok1 := position()
	middle := now()
	second, ok2 := position()
	after := now()
	s := clockSample{span: after.Sub(before)}
	if middle.Sub(before) <= after.Sub(middle) {
		s.wall, s.media = before.Add(middle.Sub(before)/2), first
	} else {
		s.wall, s.media = middle.Add(after.Sub(middle)/2), second
	}
	return s, ok1 && ok2
}

func TestRateSampleAcrossSchedulingGap(t *testing.T) {
	// With a 400 ms gap after the first position read, the previous
	// sampler counted 1.2 s of video against only 0.8 s of wall time.
	// Also keep a genuinely stale 1.5x clock distinguishable from 1x.
	for _, rate := range []float64{1, 1.5} {
		for gap := 0; gap <= 4; gap++ {
			var elapsed time.Duration
			now := func() time.Time { return time.Unix(0, int64(elapsed)) }
			reads := 0
			position := func() (time.Duration, bool) {
				media := time.Duration(float64(elapsed) * rate)
				reads++
				if reads == gap {
					elapsed += 400 * time.Millisecond
				}
				return media, true
			}
			start, startOK := sampleClock(now, position)
			elapsed += 800 * time.Millisecond
			end, endOK := sampleClock(now, position)
			if !startOK || !endOK {
				t.Fatalf("gap after read %d: lost confirmed position", gap)
			}
			if got := float64(end.media-start.media) / float64(end.wall.Sub(start.wall)); got != rate {
				t.Errorf("gap after read %d: measured %g×, want %g×", gap, got, rate)
			}
		}
	}
	for _, missing := range []int{1, 2} {
		reads := 0
		_, ok := sampleClock(time.Now, func() (time.Duration, bool) {
			reads++
			return 0, reads != missing
		})
		if ok {
			t.Errorf("accepted unconfirmed read %d", missing)
		}
	}
}

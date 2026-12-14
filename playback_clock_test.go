package main

import (
	"testing"
	"time"
)

const rateWindow = 800 * time.Millisecond

// Two midpoint errors of at most half this span each contribute at most
// 0.10x at 2x over rateWindow. Leave the rest of the 0.2x margin for video.
const maxPictureSpan = rateWindow / 20

type pictureSample struct {
	wall  time.Time
	media time.Duration
	spans []time.Duration
}

// The texture can be acquired anywhere inside the frame and readback.
// Retry once only if the acquisition took too long, regardless of the marker.
func samplePicture(now func() time.Time, acquire func() time.Duration) (pictureSample, bool) {
	var s pictureSample
	for range 2 {
		before := now()
		marker := acquire()
		span := now().Sub(before)
		s.spans = append(s.spans, span)
		if span <= maxPictureSpan {
			s.wall, s.media = before.Add(span/2), marker
			return s, true
		}
	}
	return s, false
}

func TestPictureSampleAcrossAcquisitionDelay(t *testing.T) {
	// Stall before the texture arrives at either endpoint. A timestamp
	// taken before the last acquisition alone would inflate the rate.
	for _, rate := range []float64{1, 1.5} {
		for _, delayed := range []int{1, 2} {
			var elapsed time.Duration
			now := func() time.Time { return time.Unix(0, int64(elapsed)) }
			reads := 0
			acquire := func() time.Duration {
				reads++
				if reads == delayed {
					elapsed += 400 * time.Millisecond
				}
				// Different widths keep an endpoint bias from cancelling.
				half := time.Duration(reads) * 5 * time.Millisecond
				elapsed += half
				marker := time.Duration(float64(elapsed) * rate)
				elapsed += half
				return marker
			}
			start, startOK := samplePicture(now, acquire)
			elapsed += rateWindow
			end, endOK := samplePicture(now, acquire)
			if !startOK || !endOK {
				t.Fatalf("delay at %d: unexpected acquisition spans %v / %v", delayed, start.spans, end.spans)
			}
			got := float64(end.media-start.media) / float64(end.wall.Sub(start.wall))
			t.Logf("delay at %d: spans=%v/%v, rendered %g×", delayed, start.spans, end.spans, got)
			if got != rate || reads != 3 {
				t.Errorf("delay at %d: rendered %g× in %d reads, want %g× in 3", delayed, got, reads, rate)
			}
		}
	}
	var elapsed time.Duration
	now := func() time.Time { return time.Unix(0, int64(elapsed)) }
	s, ok := samplePicture(now, func() time.Duration {
		elapsed += maxPictureSpan + time.Millisecond
		return elapsed
	})
	if ok || len(s.spans) != 2 {
		t.Errorf("two imprecise acquisitions: accepted=%t spans=%v", ok, s.spans)
	}
}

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
			elapsed += rateWindow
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

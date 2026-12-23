package main

import (
	"sync/atomic"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/danmaku"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const (
	openingWindowMS = 5000
	openingLimit    = 256
)

// Only one isolated system-font shaper may be running, even while an
// earlier movie's last native call finishes. Never queue a new movie.
var openingSlot = make(chan struct{}, 1)

type openingView struct {
	width, height, scale float32
	font                 int
}

type openingMeasure struct {
	key   danmaku.MeasureKey
	value danmaku.Metrics
}

type openingWork struct {
	view     openingView
	canceled atomic.Bool
	ready    chan openingMeasure
	// Only the UI thread may use or mutate the transferred batch.
	batch *danmaku.StartMetrics
}

func (d *danmakuOverlay) openingView(r ui.Rect, scale float32) openingView {
	return openingView{r.W, r.H, scale, danmaku.EffectiveFontSize(d.FontSize)}
}

func (d *danmakuOverlay) cancelOpening() {
	if w := d.opening; w != nil {
		w.canceled.Store(true)
		d.opening = nil
	}
}

// The cues are sorted by appearance, including the scrolling lead.
// A partial batch for a larger first picture left the expensive part
// on the UI thread and increased startup work in the native burst trial.
func openingCandidate(cues []danmakuCue) bool {
	return len(cues) >= 8 && cues[7].Start <= openingWindowMS &&
		(len(cues) <= openingLimit || cues[openingLimit].Start > 0)
}

func (d *danmakuOverlay) prepareOpening(r ui.Rect, scale float32) {
	v := d.openingView(r, scale)
	if d.opening != nil && d.opening.view != v {
		d.cancelOpening()
	}
	if d.opening != nil || !openingCandidate(d.cues) || v.width < 10 || v.height < 30 || !ui.CanMeasureSystemTextApart() {
		return
	}
	select {
	case openingSlot <- struct{}{}:
	default:
		return
	}
	w := &openingWork{view: v, ready: make(chan openingMeasure, openingLimit)}
	d.opening = w
	// Cues are immutable. The worker owns its shaper and sends only
	// numeric extents. It never touches a window, TextLabels or Overlay.
	go func(cues []danmakuCue) {
		defer func() { <-openingSlot }()
		if w.canceled.Load() {
			return
		}
		deadline := time.Now().Add(200 * time.Millisecond)
		extent, closeShaper := ui.MeasureSystemTextApart()
		if extent == nil {
			return
		}
		defer closeShaper()
		w.measure(cues, extent, deadline)
	}(d.cues)
}

func (w *openingWork) measure(cues []danmakuCue, extent func(string, ui.Font, float32, bool) (float32, float32), deadline time.Time) {
	seen := make(map[danmaku.MeasureKey]bool)
	for _, c := range cues[:min(len(cues), openingLimit*2)] {
		if c.Start > openingWindowMS || len(seen) >= openingLimit || w.canceled.Load() || !time.Now().Before(deadline) {
			return
		}
		key := c.MeasureKey()
		if seen[key] || len(key.Body) > 1024 || c.End <= 0 {
			continue
		}
		seen[key] = true
		v := w.view
		m := danmaku.Measure(key, v.width, v.height, v.font, extent)
		if w.canceled.Load() {
			return
		}
		if m.Width > 0 && m.Height > 0 && m.Width < 1e6 && m.Height < 1e6 {
			w.ready <- openingMeasure{key, m}
		}
	}
}

// The first drawable frame takes only already published entries. Cancel
// immediately, including when the worker hasn't sent its first result.
func (d *danmakuOverlay) openingBatch(r ui.Rect, scale float32) *danmaku.StartMetrics {
	if d.opening == nil || r.W < 10 || r.H < 30 {
		return nil
	}
	if !ui.CanMeasureSystemTextApart() {
		d.cancelOpening()
		return nil
	}
	return d.adoptOpening(d.openingView(r, scale))
}

func (d *danmakuOverlay) adoptOpening(v openingView) *danmaku.StartMetrics {
	w := d.opening
	if w == nil {
		return nil
	}
	if w.view != v || d.Last > openingWindowMS || w.batch != nil && len(w.batch.Entries) == 0 {
		d.cancelOpening()
		return nil
	}
	if w.batch == nil {
		w.canceled.Store(true)
		n := len(w.ready)
		if n == 0 {
			d.cancelOpening()
			return nil
		}
		w.batch = &danmaku.StartMetrics{Entries: make(map[danmaku.MeasureKey]danmaku.Metrics, n), ThroughMS: openingWindowMS}
		for range n {
			m := <-w.ready
			w.batch.Entries[m.key] = m.value
		}
	}
	return w.batch
}

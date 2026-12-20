package main

import (
	"fmt"
	"math"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/density"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Cached for one immutable, filtered set of cues. Neither the playback
// clock nor the set of comments currently on screen affects the counts.
type commentDensity struct{ density.Histogram }

func (d *commentDensity) update(cues []danmakuCue, duration time.Duration, width float32) {
	// Whole-second intervals, at least three DIPs per column except
	// for the final partial interval. Bound the work on wide monitors.
	columns := min(320, max(2, int(width/3)))
	step := density.Step(duration, columns)
	if d.Duration == duration && d.Step == step {
		return
	}
	// Never pile comments outside the local movie onto its ends.
	d.Histogram = density.Count(duration, step, density.ExcludeEnd, len(cues), func(i int) time.Duration {
		return cues[i].CommentTime()
	})
}

func (d commentDensity) hint(at time.Duration) string {
	i := min(len(d.Counts)-1, int(max(0, at)/d.Step))
	start, end := d.Interval(i)
	return fmt.Sprintf("%s～%s　コメント %d 件（読み込み分）", formatCommentTime(start), formatCommentTime(end), d.Counts[i])
}

// Extend the existing scrub target within the controls row. Drawing on
// the slider itself leaves pointer capture, focus and key handling intact.
func (p *playback) drawCommentDensity(c *ui.Context, slider ui.Element, current, duration time.Duration) string {
	switch {
	// History updates leave the current filtered cues active until a complete
	// replacement is ready; keep showing the density for those same cues.
	case p.pending != nil && (!p.pending.history || len(p.cues) == 0):
		return "コメント取得中…"
	case p.filtering != nil:
		return "コメントを照合中…"
	case len(p.cues) == 0 && len(p.allCues) > 0:
		return "フィルター後のコメント 0 件"
	case len(p.cues) == 0 && p.allCues != nil:
		return "コメント 0 件（読み込み分）"
	case len(p.cues) == 0:
		return "コメント未取得"
	}
	t := c.Theme()
	// ScrubSlider reserves half its five-unit thumb on either side.
	inset := t.Space(2.5)
	// LayoutBounds is the previous frame. Wait for the actual track on
	// first layout and refresh the interval after a resize, even on pause.
	previous := slider.LayoutBounds().W
	width := previous - 2*inset
	if width <= 0 {
		c.Invalidate()
		return "コメント密度を計算中…"
	}
	p.density.update(p.cues, duration, width)
	d := p.density
	if d.Peak == 0 {
		return "動画内のコメント 0 件（読み込み分）"
	}
	rtl := c.Direction() == ui.RightToLeft
	at := current
	if preview, ok := p.scrub.Preview(); ok {
		at = time.Duration(preview * float64(time.Second))
	} else if x, _, over := slider.PointerPosition(); over {
		fraction := max(0, min(1, (x-inset)/width))
		if rtl {
			fraction = 1 - fraction
		}
		at = time.Duration(float64(duration) * float64(fraction))
	}
	// Keep the target within the existing Windows button row (32 DIPs).
	// The first 22 DIPs leave the track, pressed thumb and focus ring clear.
	slider.Height(t.Space(8)).DrawOver(func(painter *ui.Painter, r ui.Rect) {
		if r.W != previous {
			c.Invalidate()
		}
		width := r.W - 2*inset
		if width <= 0 {
			return
		}
		color := ui.RGB(10, 128, 121)
		if t.Dark {
			color = ui.RGB(71, 208, 192)
		}
		for i, count := range d.Counts {
			if count == 0 {
				continue
			}
			start, end := d.Interval(i)
			left, right := width*float32(start)/float32(duration), width*float32(end)/float32(duration)
			if rtl {
				left, right = width-right, width-left
			}
			gap := min(1, (right-left)/4)
			level := float32(math.Sqrt(float64(count) / float64(d.Peak)))
			height := t.Space(0.5 + 2*level)
			bar := ui.Rect{X: r.X + inset + left + gap/2, Y: r.Y + r.H - height, W: max(1, right-left-gap), H: height}
			painter.Fill(bar, color.Mix(t.Background, (1-level)*0.45), 1)
		}
	})
	return d.hint(at)
}

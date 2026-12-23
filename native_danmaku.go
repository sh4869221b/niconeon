package main

import (
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/danmaku"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Font sizes are logical pixels at a video height of 360 logical pixels.
const (
	minDanmakuFontSize     = danmaku.MinFontSize
	defaultDanmakuFontSize = danmaku.DefaultFontSize
	maxDanmakuFontSize     = danmaku.MaxFontSize
)

type danmakuFontSize int

func (s danmakuFontSize) valid() bool { return danmaku.ValidFontSize(int(s)) }

func (s danmakuFontSize) effective() danmakuFontSize {
	return danmakuFontSize(danmaku.EffectiveFontSize(int(s)))
}

func parseCommentStyle(commands []string) danmaku.Style { return danmaku.ParseStyle(commands) }

type danmakuCue = danmaku.Cue

// Tokens are private to this playback. Row is unchanged by entrance
// ordering, skipped blank rows and either filter. Demos have no tokens.
type posterByRow []posterToken

func (rows posterByRow) forCue(c danmakuCue) posterToken {
	if int(c.Row) >= len(rows) {
		return ""
	}
	return rows[c.Row]
}

func makeDanmakuCues(comments []timedComment) []danmakuCue {
	return danmaku.Cues(comments, func(r *timedComment) (string, int64, []string) {
		return r.Body, r.VposMs, r.Commands
	})
}

type danmakuOverlay struct {
	danmaku.Overlay
	drag    posterDrag
	opening *openingWork
	posters posterByRow
	cues    []danmaku.Cue
}

func (d *danmakuOverlay) invalidateLayout() {
	d.cancelOpening()
	d.drag = posterDrag{}
	d.InvalidateLayout()
}

func (d *danmakuOverlay) rebuildActive() {
	d.cancelOpening()
	d.drag = posterDrag{}
	d.RebuildActive()
}

func (d *danmakuOverlay) setFontSize(size danmakuFontSize) {
	if danmaku.EffectiveFontSize(d.FontSize) != int(size.effective()) {
		d.cancelOpening()
		d.drag = posterDrag{}
	}
	d.SetFontSize(int(size))
}

// The filtered slice is immutable. Share its backing array with the
// painter and use the original row for a hit on a filtered index.
func (d *danmakuOverlay) syncSource(cues []danmakuCue) {
	if !d.sameSource(cues) {
		d.invalidateLayout()
		d.cues = cues
	}
}

func (d *danmakuOverlay) draw(c *ui.Context, r ui.Rect, cues []danmakuCue, ms int64) {
	d.syncSource(cues)
	d.Draw(c, r, d.cues, ms, d.openingBatch(r, c.RenderScale()))
}

func (d *danmakuOverlay) sameSource(cues []danmakuCue) bool {
	return len(cues) == len(d.cues) && (len(cues) == 0 || &cues[0] == &d.cues[0])
}

func (d *danmakuOverlay) prepareFrame(r ui.Rect, scale float32, cues []danmakuCue, ms int64, frame time.Time, rev uint64) {
	if d.sameSource(cues) && rev == d.Prewarm.Revision && d.Prewarm.Frame != frame {
		d.PrepareFrame(r, scale, d.cues, ms, frame, rev, d.openingBatch(r, scale))
	}
}

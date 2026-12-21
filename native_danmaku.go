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

type danmakuCue struct {
	danmaku.Cue
	poster posterToken
}

// Row is the original index, even when scrolling cues enter early.
func makeDanmakuCues(comments []timedComment) []danmakuCue {
	shared := danmaku.Cues(comments, func(r *timedComment) (string, int64, []string) {
		return r.Body, r.VposMs, r.Commands
	})
	cues := make([]danmakuCue, len(shared))
	for i, c := range shared {
		cues[i] = danmakuCue{c, comments[c.Row].poster}
	}
	return cues
}

type danmakuOverlay struct {
	danmaku.Overlay
	drag   posterDrag
	source []danmakuCue
	cues   []danmaku.Cue
}

func (d *danmakuOverlay) invalidateLayout() {
	d.drag = posterDrag{}
	d.InvalidateLayout()
}

func (d *danmakuOverlay) rebuildActive() {
	d.drag = posterDrag{}
	d.RebuildActive()
}

func (d *danmakuOverlay) setFontSize(size danmakuFontSize) {
	if danmaku.EffectiveFontSize(d.FontSize) != int(size.effective()) {
		d.drag = posterDrag{}
	}
	d.SetFontSize(int(size))
}

// The filtered list is immutable. Keep poster tokens in the player,
// indexed in exactly the same order as the shared drawing input.
func (d *danmakuOverlay) syncSource(cues []danmakuCue) {
	if !d.sameSource(cues) {
		d.invalidateLayout()
		d.source = cues
		d.cues = overlayCues(cues)
	}
}

func (d *danmakuOverlay) draw(c *ui.Context, r ui.Rect, cues []danmakuCue, ms int64) {
	d.syncSource(cues)
	d.Draw(c, r, d.cues, ms, nil)
}

func (d *danmakuOverlay) sameSource(cues []danmakuCue) bool {
	return len(cues) == len(d.source) && (len(cues) == 0 || &cues[0] == &d.source[0])
}

func overlayCues(cues []danmakuCue) []danmaku.Cue {
	out := make([]danmaku.Cue, len(cues))
	for i := range cues {
		out[i] = cues[i].Cue
	}
	return out
}

func (d *danmakuOverlay) prepareFrame(r ui.Rect, scale float32, cues []danmakuCue, ms int64, frame time.Time, rev uint64) {
	if d.sameSource(cues) {
		d.PrepareFrame(r, scale, d.cues, ms, frame, rev, nil)
	}
}

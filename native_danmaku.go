package main

import (
	"slices"
	"unicode/utf8"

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

type commentPosition = danmaku.Position

const (
	scrollComment  = danmaku.Scroll
	topComment     = danmaku.Top
	bottomComment  = danmaku.Bottom
	scrollLeadMS   = danmaku.ScrollLeadMS
	scrollLifetime = danmaku.ScrollLifetime
	fixedLifetime  = danmaku.FixedLifetime
)

type commentStyle struct {
	position commentPosition
	size     float32 // relative to a 360-DIP video
	rgb      uint32
}

func localStyle(s danmaku.Style) commentStyle {
	return commentStyle{s.Position, s.Size, s.RGB}
}

func parseCommentStyle(commands []string) commentStyle {
	return localStyle(danmaku.ParseStyle(commands))
}

type danmakuCue struct {
	body       string
	start, end int64
	style      commentStyle
	row        uint16 // index in the original time-sorted rows
	poster     posterToken
}

// Row is the original index, even when scrolling cues enter early.
func makeDanmakuCues(comments []timedComment) []danmakuCue {
	shared := danmaku.Cues(comments, func(r *timedComment) (string, int64, []string) {
		return r.Body, r.VposMs, r.Commands
	})
	cues := make([]danmakuCue, len(shared))
	for i, c := range shared {
		cues[i] = danmakuCue{c.Body, c.Start, c.End, localStyle(c.Style), c.Row, comments[c.Row].poster}
	}
	return cues
}

type commentBox struct {
	start, end    int64
	width, height float32
	y             float32
	row           uint16 // original row, stable across seeks
}

func (c commentBox) x(at int64, areaWidth float32) float32 {
	return areaWidth - (areaWidth+c.width)*float32(at-c.start)/float32(c.end-c.start)
}

func (c commentBox) left(at int64, width float32, pos commentPosition) float32 {
	if pos == scrollComment {
		return c.x(at, width)
	}
	return (width - c.width) / 2
}

// The text layout and its painted rectangle share this width allowance.
const labelWidthAllowance = danmaku.LabelWidthAllowance

type drawnComment struct {
	commentBox
	body     string
	fontSize float32
	style    commentStyle
	poster   posterToken
	hitRects *[]ui.Rect // populated on demand for labels with gaps
}

// Both the batch painter and pointer hit testing use the media time of
// the displayed frame, including the moving label's clipped entrance/exit.
func (c *drawnComment) bounds(r ui.Rect, ms int64) ui.Rect {
	x := c.left(ms, r.W, c.style.position)
	if x >= r.W || x+c.width <= 0 {
		return ui.Rect{}
	}
	return ui.Rect{X: r.X + x, Y: r.Y + c.y, W: c.width + labelWidthAllowance, H: c.height}
}

type commentMeasureKey struct {
	body  string
	size  float32
	fixed bool
}

type commentMeasure struct {
	width, height, fontSize float32
	fitWidth                float32 // viewport width used to fit fixed text
}

type danmakuOverlay struct {
	width, height float32
	fontSize      danmakuFontSize
	// Placement and the active paint list both use media time.
	last          int64
	nextExpiry    int64
	next          int
	placement     danmakuPlacement
	glyphEstimate int
	active        []drawnComment
	layouts       []ui.LabelLayout // same order and lifetime as active
	measures      map[commentMeasureKey]commentMeasure
	labels        ui.TextLabels
	drawLabels    func(*ui.Painter, ui.Rect)
	drag          posterDrag
	// A DPI transition can precede the resize notification. Preserve the
	// current positions until geometry changes, then discard the old dimensions.
	metricsScaleChanged bool
	layoutDirty         bool
	prewarm             danmakuPrewarm
}

func (d *danmakuOverlay) invalidateLayout() {
	clear(d.layouts)
	d.placement = danmakuPlacement{}
	d.rebuildActive()
}

func (d *danmakuOverlay) rebuildActive() {
	d.drag = posterDrag{}
	d.prewarm.reset()
	d.layoutDirty = true
}

func (d *danmakuOverlay) setFontSize(size danmakuFontSize) {
	if d.fontSize.effective() == size.effective() {
		return
	}
	d.fontSize = size
	clear(d.measures)
	d.invalidateLayout()
}

func (d *danmakuOverlay) draw(ctx *ui.Context, r ui.Rect, comments []danmakuCue, ms int64) {
	if r.W < 10 || r.H < 30 {
		return
	}
	d.labels = ctx.TextLabels()
	d.prewarm.drawFrame = ctx.Now()
	if d.prewarm.setScale(ctx.RenderScale()) {
		d.metricsScaleChanged = true
	}
	resized := d.width != r.W || d.height != r.H
	if resized {
		if d.height != r.H || d.metricsScaleChanged {
			clear(d.measures)
		}
		d.metricsScaleChanged = false
	}
	var held []ui.LabelLayout
	if resized || d.layoutDirty || len(d.placement.boxes) != len(comments) || d.placement.outside(ms) || ms < d.last || ms-d.last >= scrollLifetime {
		d.prewarm.reset()
		d.layoutDirty = false
		// Smaller bursts usually fit in the shared text cache. Avoid a
		// separate row index for ordinary seeks and font changes.
		if d.height == r.H && len(d.active) >= 1024 {
			held = d.liveLayouts(ms)
		}
		d.width, d.height = r.W, r.H
		d.next = d.placement.restart(comments, ms, resized)
		clear(d.active)
		clear(d.layouts)
		d.layouts = d.layouts[:0]
		d.active = d.active[:0]
	}
	d.last = ms
	// Most frames expire nothing. Only compact the active slice when a
	// comment actually ends, keeping the draw order of simultaneous cues.
	if len(d.active) != 0 && ms >= d.nextExpiry {
		active := d.active[:0]
		for i := range d.active {
			item := &d.active[i]
			if item.end > ms {
				if len(active) == 0 || item.end < d.nextExpiry {
					d.nextExpiry = item.end
				}
				d.layouts[len(active)] = d.layouts[i]
				active = append(active, *item)
			}
		}
		clear(d.active[len(active):])
		clear(d.layouts[len(active):])
		d.layouts = d.layouts[:len(active)]
		d.active = active
	}
	d.glyphEstimate = d.reserveBurst(comments[d.next:], ms)
	for d.next < len(comments) && comments[d.next].start <= ms {
		c := comments[d.next]
		if c.end <= d.placement.cut {
			// A shorter fixed caption can expire before an earlier
			// scrolling one. Skip it even inside the surviving run.
			d.next++
			continue
		}
		m, layout := d.measureLayout(c)
		box := d.placeCue(comments, d.next, m)
		d.next++
		if c.end > ms && box.width > 0 && box.height > 0 {
			if len(d.active) == 0 || c.end < d.nextExpiry {
				d.nextExpiry = c.end
			}
			d.active = append(d.active, drawnComment{
				commentBox: box, body: c.body, fontSize: m.fontSize, style: c.style, poster: c.poster,
			})
			if int(c.row) < len(held) && layout == (ui.LabelLayout{}) {
				layout = held[c.row]
			}
			d.layouts = append(d.layouts, layout)
		}
	}
	if len(d.active) == 0 {
		return
	}
	// Paint the labels as a group. The player handles their input separately
	// without building one UI node per cue.
	if d.drawLabels == nil {
		d.drawLabels = d.paint
	}
	ui.Box(ctx).Absolute().Left(r.X).Top(r.Y).Size(r.W, r.H).IgnoreInput(true).AccessHidden(true).Draw(d.drawLabels)
}

// Shared text cache eviction can otherwise reshape a whole large burst
// on a small seek. Carry only the layouts still alive at ms
// into this rebuild. Placement is independent of these shaped layouts.
func (d *danmakuOverlay) liveLayouts(ms int64) []ui.LabelLayout {
	maxRow := -1
	for i := range d.active {
		c := &d.active[i]
		if c.start <= ms && ms < c.end && d.layouts[i] != (ui.LabelLayout{}) {
			maxRow = max(maxRow, int(c.row))
		}
	}
	if maxRow < 0 {
		return nil
	}
	held := make([]ui.LabelLayout, maxRow+1)
	for i := range d.active {
		c := &d.active[i]
		if c.start <= ms && ms < c.end && int(c.row) < len(held) {
			held[c.row] = d.layouts[i]
		}
	}
	return held
}

// reserveBurst avoids repeated growth and copying when a frame admits
// many labels at once. Each rune can contribute both stroke and fill.
// Limit the hint for long, mostly clipped lines. Painting grows normally
// if more glyphs are needed.
func (d *danmakuOverlay) reserveBurst(pending []danmakuCue, ms int64) int {
	const batch = 64
	if len(pending) < batch || pending[batch-1].start > ms {
		return 0
	}
	count, glyphs := 0, 0
	for i := range pending {
		c := &pending[i]
		if c.start > ms {
			break
		}
		if c.end > ms {
			count++
			glyphs += 2 * min(24, utf8.RuneCountInString(c.body))
		}
	}
	d.active = slices.Grow(d.active, count)
	d.layouts = slices.Grow(d.layouts, count)
	return glyphs
}

func (d *danmakuOverlay) paint(p *ui.Painter, bounds ui.Rect) {
	p.Clip(bounds, 0, func() { d.paintLabels(p, bounds) })
}

func (d *danmakuOverlay) paintLabels(p *ui.Painter, r ui.Rect) {
	labels := d.labels.Painter(p)
	labels.ReserveGlyphs(d.glyphEstimate)
	stroke := 2 * max(1, r.H/280)
	dark, light := ui.NewTextStroke(stroke, ui.RGB(0, 0, 0)), ui.NewTextStroke(stroke, ui.RGB(255, 255, 255))
	font := danmaku.Font(0)
	for i := range d.active {
		item := &d.active[i]
		box := item.bounds(r, d.last)
		if box.W == 0 {
			continue
		}
		rgb := item.style.rgb
		color := ui.RGB(uint8(rgb>>16), uint8(rgb>>8), uint8(rgb))
		border := dark
		if rgb == 0 {
			border = light
		}
		font.Size = item.fontSize
		labels.Draw(&d.layouts[i], box, item.body, font, color, border, item.style.position != scrollComment)
	}
}

// The same text, size and alignment share metrics within a video viewport.
// Cache only numeric geometry for the whole video. Shaped layouts
// live with the active labels above.
func (c danmakuCue) measureKey() commentMeasureKey {
	return commentMeasureKey{c.body, c.style.size, c.style.position != scrollComment}
}

// Moving text depends only on the height. Fixed text can shrink or align
// multiple lines to the available width. Keep at most one value per key.
func (d *danmakuOverlay) cachedMeasure(key commentMeasureKey) (commentMeasure, bool) {
	m, ok := d.measures[key]
	return m, ok && (!key.fixed || m.fitWidth == d.width)
}

func (d *danmakuOverlay) measure(c danmakuCue) commentMeasure {
	m, _ := d.measureLayout(c)
	return m
}

func (d *danmakuOverlay) measureLayout(c danmakuCue) (commentMeasure, ui.LabelLayout) {
	var layout ui.LabelLayout
	key := c.measureKey()
	if m, ok := d.cachedMeasure(key); ok {
		return m, layout
	}
	m, prepared := d.prewarm.prepared[key]
	if prepared {
		delete(d.prewarm.prepared, key)
	} else {
		layout = d.labels.NewLayout()
		m = measureDanmaku(key, d.width, d.height, d.fontSize, layout.Extent)
	}
	// The player owns one cue list (at most 15,000 comments).
	if d.measures == nil {
		d.measures = make(map[commentMeasureKey]commentMeasure)
	}
	d.measures[key] = m
	return m, layout
}

func (d *danmakuOverlay) measureUncached(key commentMeasureKey) commentMeasure {
	return measureDanmaku(key, d.width, d.height, d.fontSize, d.labels.Extent)
}

type danmakuExtent func(string, ui.Font, float32, bool) (float32, float32)

func measureDanmaku(key commentMeasureKey, viewWidth, viewHeight float32, fontSize danmakuFontSize, extent danmakuExtent) commentMeasure {
	m := danmaku.Measure(danmaku.MeasureKey{Body: key.body, Size: key.size, Fixed: key.fixed}, viewWidth, viewHeight, int(fontSize), extent)
	return commentMeasure{m.Width, m.Height, m.FontSize, m.FitWidth}
}

func sharedDanmakuExtent(body string, font ui.Font, width float32, centered bool) (float32, float32) {
	return ui.MeasureTextExtent(body, font, width, centered)
}

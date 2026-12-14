package main

import (
	"cmp"
	"slices"
	"strconv"
	"strings"
	"unicode/utf8"

	"github.com/egoist/mygo/ui"
	"github.com/sh4869221b/niconeon-mygo/internal/commenttext"
)

// Font sizes are logical pixels at a video height of 360 logical pixels.
const (
	minDanmakuFontSize     = 12
	defaultDanmakuFontSize = 26
	maxDanmakuFontSize     = 72
)

type danmakuFontSize int

func (s danmakuFontSize) valid() bool { return s >= minDanmakuFontSize && s <= maxDanmakuFontSize }

func (s danmakuFontSize) effective() danmakuFontSize {
	if !s.valid() {
		return defaultDanmakuFontSize
	}
	return s
}

type commentPosition uint8

const (
	scrollComment commentPosition = iota
	topComment
	bottomComment
	scrollLifetime int64 = 4000
	fixedLifetime  int64 = 3000
)

type commentStyle struct {
	position commentPosition
	size     float32 // relative to a 360-DIP video
	rgb      uint32
}

var commentColors = map[string]uint32{
	"white": 0xffffff, "red": 0xff0000, "pink": 0xff8080, "orange": 0xffcc00,
	"yellow": 0xffff00, "green": 0x00ff00, "cyan": 0x00ffff, "blue": 0x0000ff,
	"purple": 0xc000ff, "black": 0x000000,
	"white2": 0xcccc99, "niconicowhite": 0xcccc99, "red2": 0xcc0033, "truered": 0xcc0033,
	"pink2": 0xff33cc, "orange2": 0xff6600, "passionorange": 0xff6600,
	"yellow2": 0x999900, "madyellow": 0x999900, "green2": 0x00cc66, "elementalgreen": 0x00cc66,
	"cyan2": 0x00cccc, "blue2": 0x3399ff, "marineblue": 0x3399ff,
	"purple2": 0x6633cc, "nobleviolet": 0x6633cc, "black2": 0x666666,
}

func parseCommentStyle(commands []string) commentStyle {
	s := commentStyle{size: defaultDanmakuFontSize, rgb: 0xffffff}
	var position, size, color bool
	for _, raw := range commands {
		cmd := strings.ToLower(strings.TrimSpace(raw))
		if !position {
			switch cmd {
			case "ue":
				s.position, position = topComment, true
			case "shita":
				s.position, position = bottomComment, true
			case "naka":
				position = true
			}
		}
		if !size {
			switch cmd {
			case "big":
				s.size, size = 38, true
			case "small":
				s.size, size = 15, true
			case "medium":
				size = true
			}
		}
		if !color {
			if c, ok := commentColors[cmd]; ok {
				s.rgb, color = c, true
			} else if len(cmd) == 7 && cmd[0] == '#' {
				if c, err := strconv.ParseUint(cmd[1:], 16, 24); err == nil {
					s.rgb, color = uint32(c), true
				}
			}
		}
	}
	return s
}

type danmakuCue struct {
	body       string
	start, end int64
	style      commentStyle
	row        uint16 // index in the original time-sorted rows
	poster     posterToken
}

// makeDanmakuCues consumes rows normalized by nativeComments.
func makeDanmakuCues(comments []timedComment) []danmakuCue {
	cues := make([]danmakuCue, 0, len(comments))
	ordered, byTime := true, true
	fixed := 0
	var previous []string
	style := parseCommentStyle(nil)
	for i := range comments {
		c := &comments[i]
		if i > 0 && c.VposMs < comments[i-1].VposMs {
			byTime = false
		}
		body := commenttext.OverlayForList(c.Body)
		if strings.TrimSpace(body) == "" {
			continue
		}
		if !slices.Equal(c.Commands, previous) {
			style = parseCommentStyle(c.Commands)
			previous = c.Commands
		}
		start, lifetime := c.VposMs, fixedLifetime
		if style.position == scrollComment {
			// The official overlay starts the entrance before the marked comment time.
			start -= 1000
			lifetime = scrollLifetime
		} else {
			fixed++
		}
		if len(cues) > 0 && cues[len(cues)-1].start > start {
			ordered = false
		}
		cues = append(cues, danmakuCue{body, start, start + lifetime, style, uint16(i), c.poster})
	}
	if ordered {
		return cues
	}
	if byTime {
		// Each kind has a constant time offset. Merge the two ordered
		// streams, delaying fixed cues until the moving ones catch up.
		// At equal starts the fixed cue came first in the original list.
		pending := make([]danmakuCue, 0, fixed)
		out := cues[:0]
		for _, cue := range cues {
			if cue.style.position != scrollComment {
				pending = append(pending, cue)
				continue
			}
			for len(pending) > 0 && pending[0].start <= cue.start {
				out = append(out, pending[0])
				pending = pending[1:]
			}
			out = append(out, cue)
		}
		return append(out, pending...)
	}
	slices.SortStableFunc(cues, func(a, b danmakuCue) int {
		return cmp.Compare(a.start, b.start)
	})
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

// A placed box occupies adjacent rows. Remember when its trailing edge
// clears the entrance gap and where that edge ends. A resize resets
// every row, so the viewport is constant over the lifetime of a span.
type laneSpan struct {
	entered, end int64
	tail         float32
	skip         uint16 // preceding rows of this same span (at most 119)
}

func (c commentBox) enteredAt(width, gap float32) int64 {
	// The first check only depends on the box already in a row.
	// Estimate the crossing time, then use the original float32
	// positions at whole milliseconds on both sides of it.
	duration := float32(c.end - c.start)
	at := c.start + int64(min(duration, (c.width+gap)*duration/(width+c.width)))
	for at < c.end && c.x(at, width)+c.width+gap > width {
		at++
	}
	for at > c.start && c.x(at-1, width)+c.width+gap <= width {
		at--
	}
	return at
}

type commentLanes struct {
	rowHeight float32
	rows      [3][]laneSpan
	overflow  [3]int
}

func (l *commentLanes) reset(height float32) {
	l.rowHeight = max(2, height/120)
	n := max(1, int(height/l.rowHeight))
	for i := range l.rows {
		l.rows[i] = slices.Grow(l.rows[i][:0], n)[:n]
		clear(l.rows[i])
	}
	l.overflow = [3]int{}
}

func (l *commentLanes) place(c commentBox, pos commentPosition, width, height float32) float32 {
	rows := l.rows[pos]
	slots := min(len(rows), max(1, int((c.height+2+l.rowHeight-0.001)/l.rowHeight)))
	gap := max(4, height/30)
	conflicts := func(previous *laneSpan) bool {
		if previous.end <= c.start {
			return false
		}
		// Relative motion is linear. Test the gap at both endpoints
		// to rule out catching the preceding comment.
		return pos != scrollComment || c.start < previous.entered || previous.tail > c.x(previous.end, width)
	}
	// A conflict at row k rules out every candidate starting from first
	// through k. Check the far end first so a full lane takes one probe.
search:
	for first := 0; first+slots <= len(rows); {
		end := first + slots
		for k := end - 1; k >= first; k -= 1 + int(rows[k].skip) {
			if conflicts(&rows[k]) {
				first = k + 1
				continue search
			}
		}
		span := laneSpan{end: c.end}
		if pos == scrollComment {
			span.entered = c.enteredAt(width, gap)
			span.tail = c.x(c.end, width) + c.width + gap
		}
		// Cutting through an old span leaves a suffix. Its backward
		// skips must stop at the new boundary. The prefix is unchanged.
		for i := end; i < len(rows) && int(rows[i].skip) > i-end; i++ {
			rows[i].skip = uint16(i - end)
		}
		for i := first; i < end; i++ {
			span.skip = uint16(i - first)
			rows[i] = span
		}
		y := float32(first) * l.rowHeight
		if pos == bottomComment {
			y = height - c.height - y
		}
		return max(0, y)
	}
	// Under saturation, preserve the stream and distribute unavoidable overlaps
	// across the visible area rather than dropping all comments past a fixed count.
	alternatives := max(1, len(rows)/slots)
	offset := float32((l.overflow[pos]%alternatives)*slots) * l.rowHeight
	l.overflow[pos]++
	if pos == bottomComment {
		offset = height - c.height - offset
	}
	return max(0, offset)
}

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
	x := (r.W - c.width) / 2
	if c.style.position == scrollComment {
		x = c.x(ms, r.W)
	}
	if x >= r.W || x+c.width <= 0 {
		return ui.Rect{}
	}
	return ui.Rect{X: r.X + x, Y: r.Y + c.y, W: c.width + 0.5, H: c.height}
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
	// The last video time and next comment allow incremental playback. On a seek,
	// prime the lanes from earlier comments instead of depending on wall-clock time.
	last          int64
	nextExpiry    int64
	next          int
	lanes         commentLanes
	glyphEstimate int
	active        []drawnComment
	layouts       []ui.LabelLayout // same order and lifetime as active
	measures      map[commentMeasureKey]commentMeasure
	labels        ui.TextLabels
	drawLabels    func(*ui.Painter, ui.Rect)
	drag          posterDrag
	// A DPI transition can precede the resize notification. Preserve the
	// current lanes until geometry changes, then discard the old dimensions.
	metricsScaleChanged bool
	layoutDirty         bool
	prewarm             danmakuPrewarm
}

func (d *danmakuOverlay) invalidateLayout() {
	clear(d.layouts)
	d.rebuildLanes()
}

func (d *danmakuOverlay) rebuildLanes() {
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

// The official player lets comments cross the letterbox bars of a narrow
// picture. Expand up to its standard 16:9 canvas without changing video fit.
func danmakuBounds(view, picture ui.Rect) ui.Rect {
	w := min(view.W, max(picture.W, picture.H*16/9))
	picture.X += (picture.W - w) / 2
	picture.W = w
	return picture
}
func (d *danmakuOverlay) draw(ctx *ui.Context, r ui.Rect, comments []danmakuCue, ms int64) {
	if r.W < 10 || r.H < 30 {
		return
	}
	d.labels = ctx.TextLabels()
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
	if resized || d.layoutDirty || ms < d.last || ms-d.last >= scrollLifetime {
		d.prewarm.reset()
		d.layoutDirty = false
		// Smaller bursts usually fit in the shared text cache. Avoid a
		// separate row index for ordinary seeks and font changes.
		if d.height == r.H && len(d.active) >= 1024 {
			held = d.liveLayouts(ms)
		}
		d.width, d.height = r.W, r.H
		d.lanes.reset(r.H)
		clear(d.active)
		clear(d.layouts)
		d.layouts = d.layouts[:0]
		d.active = d.active[:0]
		d.next, _ = slices.BinarySearchFunc(comments, ms-2*scrollLifetime, func(c danmakuCue, t int64) int {
			return cmp.Compare(c.start, t)
		})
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
		d.next++
		style := c.style
		m, layout := d.measureLayout(c)
		width, height := m.width, m.height
		if width <= 0 || height <= 0 {
			continue
		}
		box := commentBox{row: c.row, start: c.start, end: c.end, width: width, height: height}
		box.y = d.lanes.place(box, style.position, r.W, r.H)
		if c.end > ms {
			if len(d.active) == 0 || c.end < d.nextExpiry {
				d.nextExpiry = c.end
			}
			d.active = append(d.active, drawnComment{
				commentBox: box, body: c.body, fontSize: m.fontSize, style: style, poster: c.poster,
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
// into this rebuild. Coordinates and lanes are always calculated anew.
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

func danmakuFont(size float32) ui.Font {
	return ui.Font{Family: "Arial", Size: size, Weight: 700, Lang: "ja", LineHeight: 1.15}
}

func (d *danmakuOverlay) paintLabels(p *ui.Painter, r ui.Rect) {
	labels := d.labels.Painter(p)
	labels.ReserveGlyphs(d.glyphEstimate)
	stroke := 2 * max(1, r.H/280)
	dark, light := ui.NewTextStroke(stroke, ui.RGB(0, 0, 0)), ui.NewTextStroke(stroke, ui.RGB(255, 255, 255))
	font := danmakuFont(0)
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
	sizeAt360 := key.size * float32(fontSize.effective()) / defaultDanmakuFontSize
	size := max(6, sizeAt360*viewHeight/360)
	font := danmakuFont(size)
	width, height := extent(key.body, font, 0, false)
	if key.fixed {
		// Fixed comments should remain readable even when a line is wider than the picture.
		if width > viewWidth-4 || height > viewHeight-4 {
			font.Size *= max(0.15, min((viewWidth-4)/width, (viewHeight-4)/height))
			width, height = extent(key.body, font, 0, false)
		}
		if strings.Contains(key.body, "\n") {
			width, height = extent(key.body, font, width+0.5, true)
		}
	}

	return commentMeasure{width, height, font.Size, viewWidth}
}

func sharedDanmakuExtent(body string, font ui.Font, width float32, centered bool) (float32, float32) {
	return ui.MeasureTextExtent(body, font, width, centered)
}

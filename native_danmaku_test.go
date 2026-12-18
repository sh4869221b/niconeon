package main

import (
	"cmp"
	"slices"
	"strconv"
	"strings"
	"testing"

	"github.com/sh4869221b/niconico-mygo-shared/danmaku"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
	media "github.com/sh4869221b/niconico-mygo-shared/playback"
)

func TestDanmakuCommands(t *testing.T) {
	for _, tc := range []struct {
		command string
		want    commentStyle
	}{
		{"", commentStyle{scrollComment, 26, 0xffffff}},
		{"UE big red", commentStyle{topComment, 38, 0xff0000}},
		{"shita small marineblue", commentStyle{bottomComment, 15, 0x3399ff}},
		{"naka medium #31A2DE", commentStyle{scrollComment, 26, 0x31a2de}},
		{"ue shita small big pink orange", commentStyle{topComment, 15, 0xff8080}},
		{"184 #ab invalid", commentStyle{scrollComment, 26, 0xffffff}},
	} {
		if got := parseCommentStyle(strings.Fields(tc.command)); got != tc.want {
			t.Errorf("%q: got %+v, want %+v", tc.command, got, tc.want)
		}
	}
}

// Inject fractional text metrics independently of installed fonts.
func placeMeasured(width, height float32, items ...plannedComment) []plannedComment {
	d, cues := measuredOverlay(width, height, items)
	for i, cue := range cues {
		d.placeCue(cues, i, d.measure(cue))
	}
	return d.placement.boxes
}

func measuredOverlay(width, height float32, items []plannedComment) (danmakuOverlay, []danmakuCue) {
	cues := make([]danmakuCue, len(items))
	d := danmakuOverlay{width: width, height: height, measures: make(map[commentMeasureKey]commentMeasure)}
	for i, item := range items {
		cues[i] = danmakuCue{body: strconv.Itoa(i), row: uint16(i), start: item.start, end: item.end,
			style: commentStyle{position: item.position}}
		d.measures[cues[i].measureKey()] = commentMeasure{width: item.width, height: item.height, fitWidth: width}
	}
	d.placement.restart(cues, 0, true)
	return d, cues
}

func (p *danmakuPlacement) addBand(top, bottom float32, crosses bool) {
	p.include(coverage{{y: top, delta: 1}, {y: bottom, delta: -1}}, !crosses)
}

func TestDanmakuScrollAvoidsOvertake(t *testing.T) {
	a := commentBox{start: 0, end: scrollLifetime, width: 64, height: 26.125}
	b := commentBox{start: 800, end: 800 + scrollLifetime, width: 350, height: 26}
	c := commentBox{start: 1800, end: 1800 + scrollLifetime, width: 50, height: 26}
	if b.x(b.start, 640) <= a.x(b.start, 640)+a.width || b.x(a.end, 640) >= 0 {
		t.Fatal("test setup: expected a clear entrance followed by a pass")
	}
	boxes := placeMeasured(640, 360, plannedComment{commentBox: a}, plannedComment{commentBox: b}, plannedComment{commentBox: c})
	if boxes[0].y != 0 || boxes[1].y != a.height+2*float32(360)/280 || boxes[2].y != 0 {
		t.Fatalf("expected exact measured offset for catch-up and reuse for safe motion: %+v", boxes)
	}
	if a.x(a.start, 640) != 640 || a.x(a.end, 640) != -a.width {
		t.Fatal("wrong timeline endpoints")
	}
}

func TestDanmakuFixedStackAndSaturation(t *testing.T) {
	top := plannedComment{position: topComment, commentBox: commentBox{end: fixedLifetime, width: 85, height: 30}}
	bottom := top
	bottom.position = bottomComment
	items := []plannedComment{top, bottom, top, bottom}
	bottom.start, bottom.end = fixedLifetime, 2*fixedLifetime
	for range 100 {
		items = append(items, bottom)
	}
	boxes := placeMeasured(640, 360, items...)
	if boxes[0].y != 0 || boxes[1].y != 330 || boxes[2].y < 30 || boxes[3].y > 300 || boxes[4].y != 330 {
		t.Fatalf("fixed anchors, stacking or expiry changed: %+v", boxes[:5])
	}
	for _, b := range boxes {
		if b.y < 0 || b.y+b.height > 360 {
			t.Fatalf("overflow clipped: %+v", b)
		}
	}
}

func TestDanmakuFixedDuringCrossing(t *testing.T) {
	move := plannedComment{commentBox: commentBox{end: scrollLifetime, width: 80, height: 35}}
	top := plannedComment{position: topComment, commentBox: commentBox{start: 500, end: 3500, width: 100, height: 40}}
	// The moving label passes entirely through the fixed one. Both endpoints
	// are clear, but the boxes would coincide at 2 s if placed at the same Y.
	boxes := placeMeasured(640, 360, move, top)
	if boxes[0].y < top.height || boxes[1].y != 0 {
		t.Fatalf("a later fixed label should have the top and a clear path: %+v", boxes)
	}
	top.start, top.end = 3300, 6300
	boxes = placeMeasured(640, 360, move, top)
	if boxes[0].y != 0 || boxes[1].y != 0 {
		t.Fatalf("disjoint paths did not share a band: %+v", boxes)
	}
}

func TestDanmakuCrossesPillarbox(t *testing.T) {
	view := ui.Rect{X: 10, Y: 15, W: 700, H: 360}
	picture := media.VideoBounds(view, 320, 240)
	got := danmaku.Bounds(view, picture)
	if got.X != 40 || got.Y != 15 || got.W != 640 || got.H != 360 {
		t.Fatalf("4:3 canvas: %+v", got)
	}
	hd := media.VideoBounds(view, 1920, 1080)
	if got := danmaku.Bounds(view, hd); got != hd {
		t.Fatalf("16:9 canvas: %+v, want %+v", got, hd)
	}
	narrow := ui.Rect{X: 0, Y: 0, W: 420, H: 360}
	if got := danmaku.Bounds(narrow, media.VideoBounds(narrow, 320, 240)); got.X != 0 || got.W != 420 {
		t.Fatalf("overflowed viewport: %+v", got)
	}
}

func TestDanmakuEntranceAndOrder(t *testing.T) {
	cues := makeDanmakuCues([]timedComment{
		{Body: "top", VposMs: 1500, Commands: []string{"ue"}},
		{Body: "scroll", VposMs: 2100},
		{Body: "bottom", VposMs: 2400, Commands: []string{"shita"}},
	})
	if len(cues) != 3 || cues[0].body != "scroll" || cues[0].start != 1100 || cues[0].end != 5100 || cues[1].start != 1500 || cues[2].end != 5400 {
		t.Fatalf("unexpected cue schedule: %+v", cues)
	}
}

func TestDanmakuCueStyleChangesAndListLimits(t *testing.T) {
	var rows []timedComment
	for i, commands := range [][]string{
		nil, {}, {"184"}, {"184"}, {" UE ", "big", "red"}, {" UE ", "big", "red"},
		{"shita", "small", "blue"}, {"ue", "small", "blue"}, {"ue", "big", "blue"},
		{"naka", "medium", "#123456"}, nil,
	} {
		body := "　歌詞\t\r\n\x00文字"
		if i == 6 {
			body = strings.Repeat("あ", 241)
		} else if i == 9 {
			body = strings.Repeat("歌\n", 13)
		}
		rows = appendNativeComment(rows, timedComment{Body: body, Commands: commands, VposMs: int64(i * 2000)})
	}
	rows = append(rows, timedComment{Body: " ", VposMs: 26000})
	cues := makeDanmakuCues(rows)
	if len(cues) != len(rows)-1 {
		t.Fatalf("got %d cues, want %d", len(cues), len(rows)-1)
	}
	for i, cue := range cues {
		want := "　歌詞　\n文字"
		if i == 6 {
			want = strings.Repeat("あ", 240)
		} else if i == 9 {
			want = strings.Repeat("歌\n", 11) + "歌"
		}
		if cue.body != want || cue.style != parseCommentStyle(rows[i].Commands) {
			t.Fatalf("cue %d lost its own body or commands: %+v", i, cue)
		}
	}
}

func TestDanmakuTextKeepsOutlineAndClip(t *testing.T) {
	var overlay danmakuOverlay
	r := ui.Rect{X: 20, Y: 10, W: 140, H: 105}
	cues := makeDanmakuCues([]timedComment{{Body: "TEST", VposMs: 0, Commands: []string{"ue", "red", "big"}}})
	img := ui.Render(func(ctx *ui.Context) {
		ui.Box(ctx).Fill().Background(ui.RGB(255, 255, 255)).Children(func() {
			overlay.draw(ctx, r, cues, 500)
		})
	}, 180, 125, 1)
	red, dark := 0, 0
	for y := 0; y < 125; y++ {
		for x := 0; x < 180; x++ {
			c := img.RGBAAt(x, y)
			isRed := c.R > 180 && c.G < 90 && c.B < 90
			isDark := c.R < 90 && c.G < 90 && c.B < 90
			if !isRed && !isDark {
				continue
			}
			if x < 20 || x >= 160 || y < 10 || y >= 115 {
				t.Fatalf("comment pixel escaped its clip at %d,%d", x, y)
			}
			if isRed {
				red++
			}
			if isDark {
				dark++
			}
		}
	}
	if red == 0 || dark == 0 {
		t.Fatalf("expected red fill and black outline, got %d and %d pixels", red, dark)
	}
}

// Exhaust all patterns of holes in a short viewport. For integer heights,
// all slope changes occur at integer coordinates. Score every pixel as
// an independent reference for both the free fit and the overflow rule.
func TestDanmakuFreeBandAndLeastOverlap(t *testing.T) {
	const height = 8
	var p danmakuPlacement
	for mask := 0; mask < 1<<height; mask++ {
		p.edges = p.edges[:0]
		for k := height - 1; k >= 0; k-- {
			if mask&(1<<k) != 0 {
				p.addBand(float32(k), float32(k+1), true)
			}
		}
		for h := 1; h <= height; h++ {
			want, least := 0, height+1
			for y := 0; y+h <= height; y++ {
				overlap, margin := 0, true
				for k := range height {
					if mask&(1<<k) == 0 {
						continue
					}
					if k >= y && k < y+h {
						overlap++
					}
					if k >= y-2 && k < y+h+2 {
						margin = false
					}
				}
				if margin {
					want = y
					break
				}
				if overlap < least {
					want, least = y, overlap
				}
			}
			if got := p.chooseY(float32(h), height); got != float32(want) {
				t.Fatalf("mask %08b height %d: got y=%g, want %d", mask, h, got, want)
			}
		}
	}
	// Account for every caption in a crowded band, including overflows.
	p.edges = p.edges[:0]
	p.addBand(0, 5, true)
	p.addBand(0, 5, true)
	p.addBand(5, 8, true)
	if y := p.chooseY(4, height); y != 4 {
		t.Fatalf("overlapping the crowded edge, got y=%g", y)
	}
	p.edges = p.edges[:0]
	p.addBand(0, 4, false)
	p.addBand(4, 8, true)
	if y := p.chooseY(4, height); y != 0 {
		t.Fatalf("did not give up a margin to prevent an actual collision, got y=%g", y)
	}
}

func TestDanmakuMergePreservesStableTies(t *testing.T) {
	for _, reverse := range []bool{false, true} {
		var rows []timedComment
		for i := range 480 {
			row := timedComment{VposMs: int64(i/3) * 50, Body: strconv.Itoa(i)}
			if i%3 == 0 {
				row.Commands = []string{"ue"}
			} else if i%7 == 0 {
				row.Commands = []string{"shita"}
			}
			if i%19 == 0 {
				row.Body = " "
			}
			rows = append(rows, row)
		}
		if reverse {
			slices.Reverse(rows)
		}
		var want []danmakuCue
		for i := range rows {
			for _, c := range makeDanmakuCues(rows[i : i+1]) {
				c.row = uint16(i)
				want = append(want, c)
			}
		}
		slices.SortStableFunc(want, func(a, b danmakuCue) int { return cmp.Compare(a.start, b.start) })
		if got := makeDanmakuCues(rows); !slices.Equal(got, want) {
			t.Fatalf("mixed cue order changed, reversed=%t", reverse)
		}
	}
}

func TestSharedDanmakuExtentMatchesShapedText(t *testing.T) {
	var labels ui.TextLabels
	ui.NewTester(func(c *ui.Context) { labels = c.TextLabels() }, 320, 180).Frame()
	font := ui.Font{Family: "Arial", Size: 29, Weight: 700, Lang: "ja", LineHeight: 1.15}
	for _, body := range []string{"  固定　コメント  ", "音符 🎵\n歌詞 e\u0301\n👩‍💻 مرحبا", "aaa\n　　\n短い行"} {
		for _, width := range []float32{0, 180, 601.5} {
			for _, centered := range []bool{false, true} {
				var w, h float32
				if centered {
					layout := ui.ShapeRichTextWith([]ui.Span{{Text: body}}, font, ui.TextShape{Width: width, Align: ui.Center})
					for _, line := range layout.Lines() {
						w = max(w, line.Rect.X+line.Rect.W)
						h = max(h, line.Rect.Y+line.Rect.H)
					}
				} else {
					w, h = ui.ShapeText(body, font, width).Size()
				}
				if gotW, gotH := sharedDanmakuExtent(body, font, width, centered); gotW != w || gotH != h {
					t.Fatalf("%q at %v centered=%t: got %v x %v, want %v x %v", body, width, centered, gotW, gotH, w, h)
				}
				for range 2 {
					if gotW, gotH := labels.Extent(body, font, width, centered); gotW != w || gotH != h {
						t.Fatalf("cached %q at %v centered=%t: got %v x %v, want %v x %v", body, width, centered, gotW, gotH, w, h)
					}
				}
			}
		}
	}
}

// Check the relative-motion predicate against the actual positions at every
// media millisecond, including fractional widths and a late timestamp.
func TestDanmakuHorizontalGap(t *testing.T) {
	const at = 86_399_000
	for _, width := range []float32{640, 853.375, 1920, 3840} {
		for _, w := range []float32{0.25, 52, 317.625, 640, 1920, 24448.5} {
			prev := plannedComment{commentBox: commentBox{start: at, end: at + scrollLifetime, width: w}}
			for _, offset := range []int64{0, 800, 1999, 3000, 3999} {
				moving := plannedComment{commentBox: commentBox{start: at + offset, end: at + offset + scrollLifetime, width: 350}}
				crosses := false
				for ms := moving.start; ms < prev.end; ms++ {
					x, y := moving.x(ms, width), prev.x(ms, width)
					if x < y+w && y < x+moving.width {
						crosses = true
						break
					}
				}
				indexed := offset < max(prev.clearance(width, 0), moving.clearance(width, 0))
				if indexed != crosses || (moving.horizontalGap(prev, width) < 0) != crosses {
					t.Fatalf("viewport %g, text %g, offset %d: sampled crossing %t", width, w, offset, crosses)
				}
			}
		}
	}
}

// Same start does not imply identical widths. Later labels can pass
// through part of a burst while clearing the rest of it.
func TestDanmakuBurstIndividualPositions(t *testing.T) {
	var items []plannedComment
	for _, at := range []int64{-1000, 0, 91, 950, 2300, 3200, 4500} {
		for i := range 31 {
			pos, lifetime := scrollComment, scrollLifetime
			if i < 5 && at >= 0 {
				pos, lifetime = topComment, fixedLifetime
				if i%2 == 1 {
					pos = bottomComment
				}
			}
			items = append(items, plannedComment{position: pos, commentBox: commentBox{
				start: at, end: at + lifetime, width: float32(1+i*157%9600) / 8, height: float32(53+i*17%297) / 4,
			}})
		}
	}
	for _, height := range []float32{180, 360, 480.125} {
		got := placeMeasured(853.375, height, items...)
		want := individualPositions(853.375, height, items)
		for i, b := range got {
			if b.commentBox != want[i].commentBox {
				t.Fatalf("height %g row %d: burst %+v, individual %+v", height, i, b.commentBox, want[i].commentBox)
			}
		}
	}
}

// Independently sort by placement priority, then inspect every previous
// caption. A moving label yields to the next four fixed labels. The
// entrance and paint order is unchanged.
func individualPositions(width, height float32, items []plannedComment) []plannedComment {
	boxes := slices.Clone(items)
	order, priority := make([]int, len(items)), make([]int, len(items))
	fixed := 0
	for i := range boxes {
		boxes[i].row = uint16(i)
		order[i] = i
		if boxes[i].position == scrollComment {
			priority[i] = 2*(fixed+4) + 1
		} else {
			fixed++
			priority[i] = 2 * fixed
		}
	}
	slices.SortStableFunc(order, func(i, j int) int { return cmp.Compare(priority[i], priority[j]) })
	var p danmakuPlacement
	for n, i := range order {
		c := boxes[i]
		if c.height >= height {
			continue
		}
		p.edges = p.edges[:0]
		for _, j := range order[:n] {
			b := boxes[j]
			if b.end <= c.start || b.start >= c.end {
				continue
			}
			if gap := c.horizontalGap(b, width); gap < max(4, height/30) {
				top, bottom := b.y, b.y+b.height
				if c.position == bottomComment {
					top, bottom = height-bottom, height-top
				}
				p.addBand(top, bottom, gap < labelWidthAllowance)
			}
		}
		y := p.chooseY(c.height, height)
		if c.position == bottomComment {
			y = height - c.height - y
		}
		boxes[i].y = y
	}
	return boxes
}

func TestDanmakuLaterFixedAvoidsMoving(t *testing.T) {
	move := plannedComment{commentBox: commentBox{end: scrollLifetime, width: 80, height: 35}}
	fixed := plannedComment{position: bottomComment, commentBox: commentBox{start: 1000, end: 4000, width: 90, height: 30}}
	top := fixed
	top.position = topComment
	boxes := placeMeasured(640, 360, move, fixed, fixed, fixed, fixed, top)
	if len(boxes) != 6 || boxes[0].y != 0 || boxes[5].y < move.height || boxes[5].y >= 100 {
		t.Fatalf("fifth fixed caption did not avoid the earlier crossing: %+v", boxes)
	}
}

func TestDanmakuIndexAfterSeek(t *testing.T) {
	var items []plannedComment
	for i := range 480 {
		at := int64((i/160)*13000 + (i%160)*30)
		pos, life := scrollComment, scrollLifetime
		if i%5 == 1 {
			pos, life = topComment, fixedLifetime
		}
		if i%7 == 3 {
			pos, life = bottomComment, fixedLifetime
		}
		items = append(items, plannedComment{position: pos, commentBox: commentBox{
			row: uint16(i), start: at, end: at + life, width: float32(303+i*791%9100) / 8, height: float32(122+i*37%230) / 8,
		}})
	}
	const width, height = 640, 360
	want := individualPositions(width, height, items)
	d, cues := measuredOverlay(width, height, items)
	for _, ms := range []int64{28700, 2100, 3300, 14300, 8000, 19000, 34000, 1000, 30270} {
		first := d.placement.restart(cues, ms, false)
		for i := first; i < len(cues) && cues[i].start <= ms; i++ {
			got := d.placeCue(cues, i, d.measure(cues[i]))
			if got != want[i].commentBox {
				t.Fatalf("at %d ms row %d: indexed %+v, individual %+v", ms, i, got, want[i].commentBox)
			}
		}
	}
}

// Check coverage size rather than wall clock. Include nearby starts,
// where some earlier widths are clear but others still block the path.
func TestDanmakuFullBurstPlacement(t *testing.T) {
	for _, staggered := range []bool{false, true} {
		cues := make([]danmakuCue, nativeCommentLimit)
		for i := range cues {
			var at int64
			if staggered {
				at = int64(i*400/len(cues)) * 10
			}
			cues[i] = danmakuCue{row: uint16(i), start: at, end: at + scrollLifetime}
		}
		d := danmakuOverlay{width: 640, height: 360}
		d.placement.restart(cues, 0, true)
		peak := 0
		for i, cue := range cues {
			w := float32(100)
			if staggered {
				w = float32(64+i*791%9100) / 8
			}
			b := d.placeCue(cues, i, commentMeasure{width: w, height: 26})
			if b.row != cue.row || b.end != cue.end || b.y < 0 || b.y+b.height > d.height {
				t.Fatalf("missing or clipped placement at %d: %+v", i, b)
			}
			peak = max(peak, len(d.placement.edges))
			if i >= 512 && peak >= i {
				t.Fatalf("re-expanded earlier captions at %d: %d edges", i, peak)
			}
		}
		t.Logf("%d boxes placed at 640x360, staggered=%t, peak %d vertical edges", len(cues), staggered, peak)
	}
}

// In the simultaneous case the short fixed labels start after the
// moving label has passed them. Wide labels still cross its path.
// The second case varies both times and widths.
func mixedFixedCues(n int, staggered bool) []plannedComment {
	items := make([]plannedComment, 2*n)
	for i := range n {
		start, at := int64(0), int64(3600)
		width, fixedWidth := float32(100), float32(48)
		if i%2 != 0 {
			fixedWidth = 624
		}
		if staggered {
			start = int64(i * 400 / n)
			at = 3400 + start
			width = float32(64 + i*31%310)
			fixedWidth = float32(16 + i*131%610)
		}
		items[i] = plannedComment{commentBox: commentBox{start: start, end: start + scrollLifetime, width: width, height: 26}}
		items[n+i] = plannedComment{position: topComment, commentBox: commentBox{start: at, end: at + fixedLifetime, width: fixedWidth, height: 26}}
	}
	return items
}

func TestDanmakuMixedFixedWidths(t *testing.T) {
	for _, staggered := range []bool{false, true} {
		sample := mixedFixedCues(96, staggered)
		want := individualPositions(640, 360, sample)
		for i, b := range placeMeasured(640, 360, sample...) {
			if b.commentBox != want[i].commentBox {
				t.Fatalf("staggered=%t row %d: indexed %+v, individual %+v", staggered, i, b.commentBox, want[i].commentBox)
			}
		}
		items := mixedFixedCues(nativeCommentLimit/2, staggered)
		d, cues := measuredOverlay(640, 360, items)
		for i, cue := range cues {
			b := d.placeCue(cues, i, d.measure(cue))
			if b.row != cue.row || b.start != cue.start || b.end != cue.end || b.y < 0 || b.y+b.height > d.height {
				t.Fatalf("lost or clipped mixed cue %d: %+v", i, b)
			}
		}
		if !staggered {
			// Later fixed labels query the whole moving group at once.
			for _, g := range d.placement.scrolling {
				if g.child[0] != nil {
					t.Fatal("re-expanded identical moving paths")
				}
			}
			// Check the reverse query independently of the lookahead cap.
			// Each aggregate splits at most once into all-wide and
			// all-narrow groups. The paint list retains the input order.
			d.placement.edges = d.placement.edges[:0]
			for _, g := range d.placement.fixed {
				g.collect(&d.placement, d.placement.boxes[0], len(cues), 640, 12)
				if len(g.rows) > 1 && (g.child[0] == nil || g.child[1] == nil || g.child[0].child[0] != nil || g.child[1].child[0] != nil ||
					g.child[0].maxWidth != 48 || g.child[1].minWidth != 624) {
					t.Fatalf("width partition failed for %d fixed captions", len(g.rows))
				}
			}
		}
		t.Logf("placed %d scrolling and %d fixed boxes, staggered=%t, %d fixed groups", len(cues)/2, len(cues)/2, staggered, len(d.placement.fixed))
	}
}

// A single second of entrances. The fixed captions have been fitted
// from different original lengths to the same width. Count merged edges
// independently of runner speed and ensure every painted height is exact.
func TestDanmakuFittedHeightBound(t *testing.T) {
	for _, n := range []int{4000, 8000, nativeCommentLimit} {
		t.Run(strconv.Itoa(n), func(t *testing.T) {
			items := make([]plannedComment, n)
			for i := range items {
				at := int64(i * 1000 / n)
				c := &items[i]
				c.commentBox = commentBox{start: at, end: at + scrollLifetime, width: 100, height: 26}
				if i%2 == 1 {
					c.position = topComment
					if i%4 == 3 {
						c.position = bottomComment
					}
					c.width, c.height = 636, 26*636/(680+float32(i)/8)
					c.end = at + fixedLifetime
				}
			}
			d, cues := measuredOverlay(640, 360, items)
			peak := 0
			for i, cue := range cues {
				b := d.placeCue(cues, i, d.measure(cue))
				band := d.placement.boxes[i].band
				if b.row != cue.row || b.start != cue.start || b.end != cue.end || b.width != items[i].width ||
					b.height != items[i].height || b.y < 0 || b.y+b.height > d.height {
					t.Fatalf("lost or changed label %d: %+v", i, b)
				}
				if band.top > b.y || band.bottom < b.y+b.height || i < exactReservations &&
					(band.top != b.y || band.bottom != b.y+b.height) {
					t.Fatalf("bad reservation %d: %+v for %+v", i, band, b)
				}
				peak = max(peak, len(d.placement.edges))
			}
			// Two exact endpoints per initial reservation and at most
			// one additional set of shared boundaries in this lifetime.
			if peak > 3*exactReservations+1 {
				t.Fatalf("%d fitted heights expanded to %d edges", n/2, peak)
			}
			t.Logf("%d placements with %d fitted heights: peak %d edges", n, n/2, peak)
			if n == nativeCommentLimit {
				want := slices.Clone(d.placement.boxes)
				first := d.placement.restart(cues, 999, true)
				for i := first; i < n; i++ {
					d.placeCue(cues, i, d.measure(cues[i]))
				}
				if first != 0 || !slices.Equal(want, d.placement.boxes) {
					t.Fatal("cold placement did not reproduce the full burst")
				}
			}
		})
	}
}

package main

import (
	"cmp"
	"slices"
	"strconv"
	"strings"
	"testing"

	"github.com/egoist/mygo/ui"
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

func TestDanmakuScrollAvoidsOvertake(t *testing.T) {
	var l commentLanes
	l.reset(360)
	a := commentBox{start: 0, end: scrollLifetime, width: 64, height: 26}
	b := commentBox{start: 800, end: 800 + scrollLifetime, width: 350, height: 26}
	y := l.place(a, scrollComment, 640, 360)
	if b.x(b.start, 640) <= a.x(b.start, 640)+a.width {
		t.Fatal("test setup: no initial gap")
	}
	if b.x(a.end, 640) >= 4 {
		t.Fatal("test setup: does not overtake")
	}
	if got := l.place(b, scrollComment, 640, 360); got < y+a.height {
		t.Fatalf("catch-up in same lane: y=%v", got)
	}
	c := commentBox{start: 1800, end: 1800 + scrollLifetime, width: 50, height: 26}
	if got := l.place(c, scrollComment, 640, 360); got != y {
		t.Fatalf("available first lane not reused: y=%v", got)
	}
	if a.x(a.start, 640) != 640 || a.x(a.end, 640) != -a.width {
		t.Fatal("wrong timeline endpoints")
	}
}

func TestDanmakuFixedStackAndSaturation(t *testing.T) {
	var l commentLanes
	l.reset(360)
	a := commentBox{start: 0, end: fixedLifetime, width: 85, height: 30}
	top := l.place(a, topComment, 640, 360)
	bottom := l.place(a, bottomComment, 640, 360)
	if top != 0 || bottom != 330 {
		t.Fatalf("fixed anchors top=%v bottom=%v", top, bottom)
	}
	if got := l.place(a, topComment, 640, 360); got < a.height {
		t.Fatalf("fixed overlap y=%v", got)
	}
	if got := l.place(a, bottomComment, 640, 360); got+a.height > bottom {
		t.Fatalf("fixed overlap y=%v", got)
	}
	last := a
	last.start, last.end = a.end, a.end+fixedLifetime
	if got := l.place(last, bottomComment, 640, 360); got != bottom {
		t.Fatalf("expired fixed lane not reused: y=%v", got)
	}
	for range 100 {
		if got := l.place(last, bottomComment, 640, 360); got < 0 || got+last.height > 360 {
			t.Fatalf("overflow clipped y=%v", got)
		}
	}
}

func TestDanmakuCrossesPillarbox(t *testing.T) {
	view := ui.Rect{X: 10, Y: 15, W: 700, H: 360}
	picture := videoBounds(view, 320, 240)
	got := danmakuBounds(view, picture)
	if got.X != 40 || got.Y != 15 || got.W != 640 || got.H != 360 {
		t.Fatalf("4:3 canvas: %+v", got)
	}
	hd := videoBounds(view, 1920, 1080)
	if got := danmakuBounds(view, hd); got != hd {
		t.Fatalf("16:9 canvas: %+v, want %+v", got, hd)
	}
	narrow := ui.Rect{X: 0, Y: 0, W: 420, H: 360}
	if got := danmakuBounds(narrow, videoBounds(narrow, 320, 240)); got.X != 0 || got.W != 420 {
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

// Exhaust every pattern of holes in a short lane, including end-of-array
// fits. First-fit and the fallback offset are observable on a saturated video.
func TestDanmakuFirstFreeRun(t *testing.T) {
	const rows = 8
	for mask := 0; mask < 1<<rows; mask++ {
		for slots := 2; slots <= rows; slots++ {
			var lanes commentLanes
			lanes.reset(16)
			for k := range lanes.rows[topComment] {
				if mask&(1<<k) != 0 {
					lanes.rows[topComment][k].end = 100
				}
			}
			want := -1
			for i := 0; i+slots <= rows; i++ {
				if mask&(((1<<slots)-1)<<i) == 0 {
					want = i
					break
				}
			}
			box := commentBox{start: 0, end: 100, width: 16, height: float32(slots*2 - 2)}
			y := lanes.place(box, topComment, 64, 16)
			if want < 0 {
				if lanes.overflow[topComment] != 1 || y != 0 {
					t.Fatalf("mask %08b, slots %d: missing overflow", mask, slots)
				}
			} else if y != float32(want*2) || lanes.overflow[topComment] != 0 {
				t.Fatalf("mask %08b, slots %d: got y=%v, want %d", mask, slots, y, want*2)
			}
		}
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

// A rounded estimate alone can be one millisecond early or late.
// Include exact ties, fractional widths and the largest valid timestamp.
func TestDanmakuLaneEntryMatchesPosition(t *testing.T) {
	for _, width := range []float32{10, 640, 853.375, 1920, 3840} {
		for _, gap := range []float32{4, 12, 18.75, 72} {
			for _, w := range []float32{0.25, 52, 64, 317.625, 640, 1920, 24448.5} {
				c := commentBox{start: 86_399_000, end: 86_399_000 + scrollLifetime, width: w}
				at := c.enteredAt(width, gap)
				for ms := c.start; ms < c.end; ms++ {
					if (ms < at) != (c.x(ms, width)+w+gap > width) {
						t.Fatalf("width %g, gap %g, text %g at %d, entered %d", width, gap, w, ms, at)
					}
				}
			}
		}
	}
}

// Compare to the original two position tests on each row independently.
// Varying heights split existing spans on both sides of the inserted box.
func TestDanmakuLaneSpans(t *testing.T) {
	const w, h = float32(853.375), float32(480)
	gap := max(4, h/30)
	var lanes commentLanes
	for _, step := range []int64{0, 10, 25, 167, 473} {
		lanes.reset(h)
		rows := make([]commentBox, len(lanes.rows[scrollComment]))
		overflow := 0
		for i := range 3400 {
			at := int64(i)*step - 1000
			c := commentBox{start: at, end: at + scrollLifetime, width: float32(1+i*157%9600) / 8, height: float32(5 + i*17%95)}
			n := min(len(rows), max(1, int((c.height+2+lanes.rowHeight-0.001)/lanes.rowHeight)))
			first, free := 0, 0
			for _, prev := range rows {
				if prev.end > at && (prev.x(at, w)+prev.width+gap > w || prev.x(prev.end, w)+prev.width+gap > c.x(prev.end, w)) {
					first += free + 1
					free = 0
					continue
				}
				if free++; free == n {
					break
				}
			}
			if free < n {
				first = (overflow % (len(rows) / n)) * n
				overflow++
			} else {
				for k := first; k < first+n; k++ {
					rows[k] = c
				}
			}
			got := lanes.place(c, scrollComment, w, h)
			if got != float32(first)*lanes.rowHeight || lanes.overflow[scrollComment] != overflow {
				t.Fatalf("step %d item %d: y=%g, want row %d, overflow %d, want %d", step, i, got, first, lanes.overflow[scrollComment], overflow)
			}
		}
	}
}

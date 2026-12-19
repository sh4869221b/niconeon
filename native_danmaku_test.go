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
		{"", commentStyle{Position: scrollComment, Size: 26, RGB: 0xffffff}},
		{"UE big red", commentStyle{Position: topComment, Size: 38, RGB: 0xff0000}},
		{"shita small marineblue", commentStyle{Position: bottomComment, Size: 15, RGB: 0x3399ff}},
		{"naka medium #31A2DE", commentStyle{Position: scrollComment, Size: 26, RGB: 0x31a2de}},
		{"ue shita small big pink orange", commentStyle{Position: topComment, Size: 15, RGB: 0xff8080}},
		{"184 #ab invalid", commentStyle{Position: scrollComment, Size: 26, RGB: 0xffffff}},
	} {
		if got := parseCommentStyle(strings.Fields(tc.command)); got != tc.want {
			t.Errorf("%q: got %+v, want %+v", tc.command, got, tc.want)
		}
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
	if len(cues) != 3 || cues[0].Body != "scroll" || cues[0].Start != 1100 || cues[0].End != 5100 || cues[1].Start != 1500 || cues[2].End != 5400 {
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
		if cue.Body != want || cue.Style != parseCommentStyle(rows[i].Commands) {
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
				c.Row = uint16(i)
				want = append(want, c)
			}
		}
		slices.SortStableFunc(want, func(a, b danmakuCue) int { return cmp.Compare(a.Start, b.Start) })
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

type drawnComment = danmaku.Label
type commentBox = danmaku.Box

const (
	danmakuMeasuresPerFrame = danmaku.MeasuresPerFrame
	danmakuPreparedLimit    = danmaku.PreparedLimit
	danmakuScanLimit        = danmaku.ScanLimit
	danmakuLookaheadMS      = danmaku.LookaheadMS
)

type commentPosition = danmaku.Position

const (
	scrollComment  = danmaku.Scroll
	topComment     = danmaku.Top
	bottomComment  = danmaku.Bottom
	scrollLeadMS   = danmaku.ScrollLeadMS
	scrollLifetime = danmaku.ScrollLifetime
	fixedLifetime  = danmaku.FixedLifetime
)

type commentStyle = danmaku.Style
type commentMeasure = danmaku.Metrics
type commentMeasureKey = danmaku.MeasureKey
type cueData = danmaku.Cue

const labelWidthAllowance = danmaku.LabelWidthAllowance

func (d *danmakuOverlay) prepareUpcoming(cues []danmakuCue, ms int64, budget func() bool) {
	d.PrepareUpcoming(overlayCues(cues), ms, budget, nil)
}

func (d *danmakuOverlay) reserveBurst(cues []danmakuCue, ms int64) int {
	return d.ReserveBurst(overlayCues(cues), ms)
}

func (d *danmakuOverlay) measure(c danmakuCue) commentMeasure { return d.MeasureCue(c.Cue) }

func sharedDanmakuExtent(body string, font ui.Font, width float32, centered bool) (float32, float32) {
	return ui.MeasureTextExtent(body, font, width, centered)
}

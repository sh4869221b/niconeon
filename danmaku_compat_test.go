package main

import (
	"bytes"
	_ "embed"
	"image"
	"slices"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Two synthetic nvComment forks, also served to the extracted Windows EXE.
// Source IDs can be absent or repeated. Ties are in response order.
//
//go:embed testdata/danmaku.json
var danmakuThreads string

func TestGuestDanmakuCommandsAndOrder(t *testing.T) {
	key := newPosterKey()
	result, err := syntheticGuestWithKey(testWatch, danmakuThreads, key)(t.Context(), "sm9")
	if err != nil || !result.cacheable {
		t.Fatalf("incomplete synthetic reply: %v", err)
	}
	author, err := key.identify("sm9", testAccount, nil)
	if err != nil || author == "" {
		t.Fatal("missing synthetic author")
	}
	// row is the stable index by vposMs, while painting is by entrance.
	// Row 3 enters before its fixed peers. Rows 6 and 7 enter *with*
	// them, after the fixed rows, and must survive as two identical cues.
	want := []danmakuCue{
		{Body: "直前", Start: 2000, End: 5000, Style: commentStyle{Position: topComment, Size: 26, RGB: 0x000000}, Row: 0},
		{Body: "TEST", Start: 4000, End: 8000, Style: commentStyle{Position: scrollComment, Size: 26, RGB: 0xff00ff}, Row: 3},
		{Body: "TEST\nT", Start: 5000, End: 8000, Style: commentStyle{Position: topComment, Size: 38, RGB: 0xffff00}, Row: 1},
		{Body: "TEST", Start: 5000, End: 8000, Style: commentStyle{Position: bottomComment, Size: 15, RGB: 0x00ff00}, Row: 2},
		{Body: "TEST", Start: 5000, End: 8000, Style: commentStyle{Position: topComment, Size: 15, RGB: 0xff0000}, Row: 4},
		{Body: "TEST", Start: 5000, End: 8000, Style: commentStyle{Position: bottomComment, Size: 38, RGB: 0x3399ff}, Row: 5},
		{Body: "同じ♪", Start: 5000, End: 9000, Style: commentStyle{Position: scrollComment, Size: 26, RGB: 0xffffff}, Row: 6},
		{Body: "同じ♪", Start: 5000, End: 9000, Style: commentStyle{Position: scrollComment, Size: 26, RGB: 0xffffff}, Row: 7},
		{Body: "長い日本語のコメントが画面の右から左へ流れていきます　★🎵", Start: 9000, End: 13000, Style: commentStyle{Position: scrollComment, Size: 26, RGB: 0xffffff}, Row: 9},
		{Body: "次の場面", Start: 10000, End: 13000, Style: commentStyle{Position: topComment, Size: 26, RGB: 0x00ffff}, Row: 8},
	}
	check := func(source string, rows []timedComment) {
		t.Helper()
		prepared := prepareComments(rows)
		got, posters := prepared.allCues, prepared.posters
		if len(got) != len(want) {
			t.Fatalf("%s: %d cues, want %d", source, len(got), len(want))
		}
		for i, cue := range got {
			var token posterToken
			if i == 4 {
				token = author
			}
			if posters.forCue(cue) != token {
				t.Fatalf("%s cue %d: wrong poster", source, i)
			}
			if cue != want[i] {
				t.Errorf("%s cue %d: got %+v, want %+v", source, i, cue, want[i])
			}
		}
	}
	check("guest", result.rows)
	snapshot := commentSnapshot{"sm9", time.Now().UTC(), result.rows}
	data, err := snapshot.encode(key)
	if err != nil {
		t.Fatal(err)
	}
	saved, err := decodeCommentCache("sm9", data, key)
	if err != nil {
		t.Fatal(err)
	}
	check("cache", saved.rows)
}

// The test movie is blank. Identify these fills independently of the
// scheduler's calculated offsets and the particular fonts on the runner.
func guestFills(img *image.RGBA) (fixed, moving, white image.Rectangle) {
	for y := range img.Bounds().Dy() {
		for x := range img.Bounds().Dx() {
			c := img.RGBAAt(x, y)
			if c.R < 210 {
				continue
			}
			dot := image.Rect(x, y, x+1, y+1)
			switch {
			case c.G > 210 && c.B < 40:
				fixed = fixed.Union(dot)
			case c.G < 40 && c.B > 210:
				moving = moving.Union(dot)
			case c.G > 210 && c.B > 210:
				white = white.Union(dot)
			}
		}
	}
	return
}

func TestGuestDanmakuReproducesPicture(t *testing.T) {
	a := newApplication()
	defer a.close()
	updates := make(chan func(), 1)
	a.post = func(f func()) { updates <- f }
	a.fetch = syntheticGuestWithKey(testWatch, danmakuThreads, newPosterKey())
	a.replace(testStream(t), "合成 [sm9].mp4", false)
	p := a.current
	p.loadComments(a)
	waitFor(t, updates)()
	// One static movie frame. Only the overlay can change these pixels.
	view := ui.NewTester(func(c *ui.Context) {
		ui.Column(c).Fill().Children(func() { p.drawVideo(c) })
	}, 640, 360)
	check := func(ms int64, rows ...uint16) {
		t.Helper()
		view.Frame()
		at := time.Duration(ms) * time.Millisecond
		if p.stream.Position() != at {
			t.Fatalf("media at %v, want %v", p.stream.Position(), at)
		}
		checkSeekRows(t, p, at, rows...)
	}
	p.seek(3999 * time.Millisecond)
	check(3999, 0)
	view.Advance(time.Millisecond)
	check(4000, 0, 3)
	view.Advance(999 * time.Millisecond)
	check(4999, 0, 3)
	view.Advance(time.Millisecond)
	check(5000, 3, 1, 2, 4, 5, 6, 7)
	top, scroll, entering := guestFills(view.Image())
	view.Advance(500 * time.Millisecond)
	check(5500, 3, 1, 2, 4, 5, 6, 7)
	fixed, moving, defaults := guestFills(view.Image())
	if top.Empty() || fixed != top || scroll.Empty() || moving.Empty() || moving.Min.X >= scroll.Min.X ||
		!entering.Empty() || defaults.Empty() || defaults.Min.X <= moving.Max.X {
		t.Fatalf("unexpected motion: fixed %v -> %v, scroll %v -> %v, white %v -> %v",
			top, fixed, scroll, moving, entering, defaults)
	}
	picture := slices.Clone(view.Image().Pix)
	same := func(stage string) {
		t.Helper()
		check(5500, 3, 1, 2, 4, 5, 6, 7)
		if !bytes.Equal(view.Image().Pix, picture) {
			t.Fatalf("%s changed the rendered overlay at 5500 ms", stage)
		}
	}
	p.toggle()
	// As in the player controls, draw the pause before time advances.
	// The single-frame decoder accounts for elapsed time on its next draw.
	same("first paused frame")
	view.Advance(time.Second)
	same("pause")
	p.setVisible(false)
	view.Frame()
	if bytes.Equal(view.Image().Pix, picture) {
		t.Fatal("no visible difference with the overlay disabled")
	}
	p.setVisible(true)
	same("off/on")
	p.seek(7999 * time.Millisecond)
	check(7999, 3, 1, 2, 4, 5, 6, 7)
	p.seek(8 * time.Second)
	check(8000, 6, 7)
	p.seek(9 * time.Second)
	check(9000, 9)
	p.seek(10 * time.Second)
	check(10000, 9, 8)
	p.seek(13 * time.Second)
	check(13000)
	p.seek(5500 * time.Millisecond)
	same("backward seek")
	p.seek(5500 * time.Millisecond)
	same("repeated seek")
	p.seek(0)
	check(0)
	p.seek(5500 * time.Millisecond)
	same("forward seek")
	p.seek(5 * time.Second)
	if !p.setRate(2) || !p.stream.Paused() {
		t.Fatal("could not select 2× while paused")
	}
	p.toggle()
	view.Frame()
	view.Advance(250 * time.Millisecond)
	same("2× playback")

	// Hide one multiline label and one of the identical TEST bodies.
	// The other rows retain their source identities and entrance order.
	p.toggle()
	a.filters.rules = testFilters(t, "^TEST\\nT$")
	a.posters.entries = []posterToken{p.posters.forCue(p.allCues[4])}
	p.filterText(a)
	waitFor(t, updates)()
	check(5500, 3, 2, 5, 6, 7)
	p.seek(10 * time.Second)
	check(10000, 9, 8)
	p.seek(5500 * time.Millisecond)
	check(5500, 3, 2, 5, 6, 7)
	a.filters.rules, a.posters.entries = nil, nil
	p.filterText(a)
	same("removing filters")
}

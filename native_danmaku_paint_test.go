package main

import (
	"bytes"
	"fmt"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestDanmakuHeldLayoutsExpireWithLabels(t *testing.T) {
	cues := makeDanmakuCues([]timedComment{
		{Body: "流れる", VposMs: 0},
		{Body: "上", VposMs: 0, Commands: []string{"ue"}},
		{Body: "残る", VposMs: 1200},
	})
	var d danmakuOverlay
	ms := int64(1500)
	rec := ui.NewRecorder(func(c *ui.Context) {
		d.draw(c, ui.Rect{W: 640, H: 360}, cues, ms)
	}, ui.RecorderOptions{Width: 640, Height: 360})
	defer rec.Close()
	rec.Frame(0)
	old := d.Layouts
	if len(old) != 3 || slices.Contains(old, ui.LabelLayout{}) {
		t.Fatal("missing active layouts")
	}
	last := old[2]
	ms = 3000
	rec.Frame(time.Second)
	if len(d.Layouts) != 1 || d.Active[0].Body != "残る" || d.Layouts[0] != last ||
		old[1] != (ui.LabelLayout{}) || old[2] != (ui.LabelLayout{}) {
		t.Fatal("compaction lost a visible layout or held expired labels")
	}
	d.invalidateLayout()
	if old[0] != (ui.LabelLayout{}) {
		t.Fatal("invalidated layout retained")
	}
	ms = 1500
	rec.Frame(2 * time.Second)
	if len(d.Layouts) != 3 || slices.Contains(d.Layouts, ui.LabelLayout{}) {
		t.Fatal("did not restore layouts on seek")
	}
	ms = 4300
	rec.Frame(3 * time.Second)
	if len(d.Layouts) != 0 || len(d.Active) != 0 {
		t.Fatal("labels remained after all cues expired")
	}
}

func TestDanmakuBurstGrowsForAdmittedLabelsOnly(t *testing.T) {
	cues := make([]danmakuCue, 200)
	for i := range cues {
		cues[i] = danmakuCue{Cue: cueData{Body: "123弾", Start: int64(i), End: int64(i + 70)}}
	}
	var d danmakuOverlay
	hint := d.reserveBurst(cues, 99)
	if hint != 70*4*2 || len(d.Active) != 0 || len(d.Layouts) != 0 || cap(d.Active) < 70 || cap(d.Layouts) < 70 {
		t.Fatal("expected storage for the 70 live labels")
	}
	if d.reserveBurst(cues, 0) != 0 || d.reserveBurst(cues, 500) != 0 {
		t.Fatal("reserved for a single cue or expired burst")
	}
}

// Use one tester and blank frames between captures so glyphs have the
// same device origin, font state and backdrop. Cover saturation, trailing
// spaces, paragraph direction, clipping, resize, seeks and font changes.
func TestDanmakuPaintMatchesTextElements(t *testing.T) {
	rows := []timedComment{
		{Body: "白い文字　１２３  ", VposMs: 0},
		{Body: "  歌詞　\n二行目  ", VposMs: 0, Commands: []string{"ue", "big", "red"}},
		{Body: "🧑‍💻 مرحبا\nabc", VposMs: 0, Commands: []string{"shita", "black"}},
		{Body: "שלום مرحبا", VposMs: 900, Commands: []string{"small", "cyan"}},
		{Body: "ABC\u2028  test e\u0301  ", VposMs: 1010},
		{Body: strings.Repeat("i", 117), VposMs: 50, Commands: []string{"small", "yellow"}},
		{Body: strings.Repeat("長い　", 15) + "\n固定", VposMs: 180, Commands: []string{"ue", "big", "#abcdef"}},
		{Body: "一行目\n\n三行目", VposMs: 100, Commands: []string{"ue", "yellow"}},
		{Body: strings.Repeat("abc مرحبا\n", 12) + "最終行", VposMs: 170, Commands: []string{"shita", "small"}},
		{Body: "頭\n" + strings.Repeat("i", 114) + "\n末尾", VposMs: 400, Commands: []string{"small", "ue"}},
	}
	for i := range 30 {
		rows = append(rows, timedComment{Body: fmt.Sprintf("流れる %d", i%7), VposMs: int64(20 * i), Commands: []string{"pink"}})
	}
	cues := makeDanmakuCues(rows)
	var d danmakuOverlay
	r := ui.Rect{X: 8.25, Y: 12.75, W: 317.5, H: 179.25}
	var phase int
	var ms int64
	view := ui.NewTesterWith(func(c *ui.Context) {
		ui.Box(c).Fill().Background(ui.RGB(10, 20, 30)).Children(func() {
			switch phase {
			case 1:
				d.draw(c, r, cues, ms)
			case 2:
				drawDanmakuElements(c, r, &d, ms)
			}
		})
	}, 420, 250, ui.TesterOptions{Now: time.Unix(1, 0)})
	for i, at := range []int64{0, 16, 50, 179, 450, 1001, 2666, 2999, 3011, 3990, 4010, 444, 500, 500, 3200, 4200, 1200, 1250, 2998, 3001, 990, 995} {
		ms = at
		phase = 0
		switch i {
		case 3:
			view.SetScale(1.25)
		case 7:
			r.W = 362.75
		case 8:
			r.H = 190
		case 10:
			view.SetScale(1.5)
		case 11:
			d.setFontSize(39)
		case 12:
			view.SetDirection(ui.RightToLeft)
		case 15:
			d.setFontSize(12)
		case 17:
			view.SetDirection(ui.LeftToRight)
			view.SetScale(2)
			d.setFontSize(maxDanmakuFontSize)
		case 19:
			d.setFontSize(minDanmakuFontSize)
		case 20:
			view.SetScale(1)
			d.setFontSize(defaultDanmakuFontSize)
		}
		view.Frame()
		phase = 1
		view.Frame()
		got := slices.Clone(view.Image().Pix)
		phase = 0
		view.Frame()
		phase = 2
		view.Frame()
		if !bytes.Equal(got, view.Image().Pix) {
			t.Fatalf("different pixels at frame %d, %d ms", i, at)
		}
	}
}

// Reference path used before the overlay was batched.
func drawDanmakuElements(ctx *ui.Context, r ui.Rect, d *danmakuOverlay, ms int64) {
	// The toolkit draws a single cached stroke glyph and a fill. Its width
	// includes both sides of the outline, so double the old outward offset.
	stroke := 2 * max(1, r.H/280)
	ui.Box(ctx).Absolute().Left(r.X).Top(r.Y).Size(r.W, r.H).Clip().IgnoreInput(true).AccessHidden(true).Children(func() {
		for i := range d.Active {
			item := &d.Active[i]
			x := (r.W - item.Width) / 2
			if item.Style.Position == scrollComment {
				x = item.X(ms, r.W)
			}
			if x >= r.W || x+item.Width <= 0 {
				continue
			}
			rgb := item.Style.RGB
			color := ui.RGB(uint8(rgb>>16), uint8(rgb>>8), uint8(rgb))
			border := ui.RGB(0, 0, 0)
			if rgb == 0 {
				border = ui.RGB(255, 255, 255)
			}
			// Reuse the box measured for lane placement so moving the label
			// does not ask layout for its natural height again.
			label := ui.Text(ctx, item.Body).Absolute().Left(x).Top(item.Y).Size(item.Width+0.5, item.Height).
				Font("Arial").FontSize(item.FontSize).FontWeight(700).Lang("ja").LineHeight(1.15).
				NoWrap().TextColor(color).TextStroke(stroke, border).IgnoreInput(true)
			if item.Style.Position != scrollComment {
				label.TextAlign(ui.Center)
			}
		}
	})
}

package main

import (
	"fmt"
	"image"
	"slices"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestFontSizeInput(t *testing.T) {
	for _, raw := range []string{"", " ", "0", "11", "73", "-26", "+26", "26.5", "1e2", "26%", "26px", "２６", "123", "9999999999999999999999"} {
		if _, ok := parseFontSize(raw); ok {
			t.Errorf("accepted %q", raw)
		}
	}
	for raw, want := range map[string]danmakuFontSize{"12": 12, " 26 ": 26, "39": 39, "72": 72} {
		if got, ok := parseFontSize(raw); !ok || got != want {
			t.Errorf("parsed %q as %d, accepted=%t", raw, got, ok)
		}
	}
}

func TestFontSizeEditor(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.settings.save = func(playerSettings) error { t.Error("unexpected save"); return nil }
	a.post = func(func()) {}
	a.replace(testStream(t), "A.mp4", true)
	p := a.current
	p.stream.Pause()
	view := ui.NewTester(a.draw, 640, 400)
	view.SetScale(1.5)
	keyboardMenu(t, view, "文字サイズ 26", ui.KeySpace)
	editor := settingsView(t, a, view)
	for _, raw := range []string{"123", "11", "73", "26.5", "26%"} {
		if !editor.Focused("標準文字サイズ") {
			t.Fatalf("missing input focus: %q", editor.Texts())
		}
		editor.Type(raw)
		editor.Key(0, ui.KeyEnter)
		if !editor.HasText("範囲内の半角整数を入力してください。") || !p.stream.Paused() ||
			a.settings.values.DanmakuFontSize != 26 || a.settings.queue != nil {
			t.Fatalf("rejection of %q changed playback or preferences: %q", raw, editor.Texts())
		}
	}
	for _, name := range []string{"標準文字サイズ", "適用", "既定値に戻す（26）", "閉じる"} {
		if el, ok := editor.Access(name); !ok || el.Offscreen || el.Bounds.W < 15 || el.Bounds.H < 15 ||
			el.Bounds.X+el.Bounds.W > settingsTestWidth || el.Bounds.Y+el.Bounds.H > settingsTestHeight {
			t.Errorf("inaccessible %q: %+v", name, el)
		}
	}
	editor.Type("39")
	dismissSettings(t, a, view, editor)
	if !controlFocused(view, "メニュー") {
		t.Fatal("Escape did not return to the original size")
	}
	chooseMenu(t, view, "文字サイズ 26")
	editor = settingsView(t, a, view)
	if el, ok := editor.Access("標準文字サイズ"); !ok || el.Value != "26" {
		t.Fatalf("cancelled draft retained: %+v", el)
	}
	click(t, editor, "適用")
	dismissSettings(t, a, view, editor)
	if a.settings.queue != nil || !p.stream.Paused() {
		t.Fatal("unchanged size caused a write or resumed playback")
	}
}

// The three moving labels have the same text, each with its own solid
// fill. Measure their actual device pixels independently of layout.
func movingTextBounds(img *image.RGBA) [3]image.Rectangle {
	var boxes [3]image.Rectangle
	for y := 0; y < img.Bounds().Dy(); y++ {
		for x := 0; x < img.Bounds().Dx(); x++ {
			p := img.RGBAAt(x, y)
			var i int
			switch {
			case p.R > 200 && p.G < 40 && p.B < 40:
				i = 0
			case p.R < 40 && p.G > 200 && p.B < 40:
				i = 1
			case p.R < 40 && p.G > 200 && p.B > 200:
				i = 2
			default:
				continue
			}
			boxes[i] = boxes[i].Union(image.Rect(x, y, x+1, y+1))
		}
	}
	return boxes
}

func TestFontSizeAtMediaTime(t *testing.T) {
	for _, scale := range []float32{1, 1.25, 1.5, 2} {
		t.Run(fmt.Sprint(scale), func(t *testing.T) {
			a := newApplication()
			defer a.close()
			a.replace(testStream(t), "A.mp4", false)
			p := a.current
			p.cues = makeDanmakuCues([]timedComment{
				{Body: "old", VposMs: 2000, Commands: []string{"ue"}},
				{Body: "TEST", VposMs: 4000, Commands: []string{"red"}},
				{Body: "TEST", VposMs: 4000, Commands: []string{"big", "green"}},
				{Body: "TEST", VposMs: 4000, Commands: []string{"small", "cyan"}},
				{Body: "bottom", VposMs: 4900, Commands: []string{"shita", "#123456"}},
				{Body: "next", VposMs: 5001, Commands: []string{"shita"}},
			})
			original := slices.Clone(p.cues)
			d := &p.danmaku
			// Inspect each rebuild, including the one that accepted the edit.
			view := ui.NewTester(func(c *ui.Context) {
				a.draw(c)
				ms := p.stream.Position().Milliseconds()
				for _, item := range d.Active {
					want := max(6, item.Style.Size*float32(a.settings.values.DanmakuFontSize)/26*d.Height/360)
					if d.Last != ms || item.Start > ms || item.End <= ms || item.FontSize != want {
						t.Fatalf("media=%d overlay=%d want size=%g, got %+v", ms, d.Last, want, item)
					}
				}
			}, 1060, 720)
			if scale >= 1.5 {
				view.SetSize(640, 400)
			}
			view.SetScale(scale)
			click(t, view, "一時停止")
			p.seek(5 * time.Second)
			view.Frame()
			checkSeekRows(t, p, 5*time.Second, 1, 2, 3, 4)
			before := slices.Clone(d.Active)
			pixels := movingTextBounds(view.Image())
			chooseMenu(t, view, "文字サイズ 26")
			editor := settingsView(t, a, view)
			editor.Type("39")
			editor.Key(0, ui.KeyEnter)
			dismissSettings(t, a, view, editor)
			checkSeekRows(t, p, 5*time.Second, 1, 2, 3, 4)
			if !p.stream.Paused() || p.stream.Position() != 5*time.Second || !controlFocused(view, "メニュー") {
				t.Fatalf("size edit: time=%v, paused=%t, focus on trigger=%t",
					p.stream.Position(), p.stream.Paused(), controlFocused(view, "メニュー"))
			}
			larger := movingTextBounds(view.Image())
			t.Logf("device pixel bounds (normal, big, small) %v -> %v", pixels, larger)
			for i, box := range larger {
				if pixels[i].Empty() || box.Dx() <= pixels[i].Dx() || box.Dy() <= pixels[i].Dy() || i > 0 && box.Min.Y < larger[i-1].Max.Y {
					t.Fatalf("label %d did not grow or overlaps another label", i)
				}
			}
			for i, base := range []float32{26, 38, 15, 26} {
				old, item := before[i], d.Active[i]
				if old.FontSize != base*d.Height/360 || item.Style != old.Style || item.Width <= old.Width ||
					item.Height <= old.Height || item.FontSize != base*1.5*d.Height/360 {
					t.Fatalf("size or style mismatch: %+v -> %+v", old, item)
				}
				t.Logf("scale=%g viewport=%.1fx%.1f row=%d font=%.2f -> %.2f y=%.2f -> %.2f color=#%06x",
					scale, d.Width, d.Height, item.Row, old.FontSize, item.FontSize, old.Y, item.Y, item.Style.RGB)
			}
			if d.Active[0].X(5000, d.Width) >= before[0].X(5000, d.Width) ||
				d.Active[1].Y < d.Active[0].Height || d.Active[2].Y < d.Active[1].Y+d.Active[1].Height ||
				d.Active[3].Y != d.Height-d.Active[3].Height {
				t.Fatal("moving or fixed labels did not reflow")
			}
			editSetting(t, a, view, "文字サイズ 39", "", "既定値に戻す（26）")
			if !slices.Equal(d.Active, before) || !p.stream.Paused() || movingTextBounds(view.Image()) != pixels {
				t.Fatal("reset did not restore the paused geometry")
			}
			click(t, view, "再生")
			chooseMenu(t, view, "文字サイズ 26")
			editor = settingsView(t, a, view)
			editor.Type("32")
			view.Advance(time.Millisecond)
			click(t, editor, "適用")
			dismissSettings(t, a, view, editor)
			checkSeekRows(t, p, 5001*time.Millisecond, 1, 2, 3, 4, 5)
			view.Advance(1999 * time.Millisecond)
			view.Frame()
			checkSeekRows(t, p, 7*time.Second, 4, 5)
			if !p.stream.Playing() || p.stream.Position() != 7*time.Second || d.FontSize != 32 || !slices.Equal(p.cues, original) {
				t.Fatal("edit interrupted playback or modified the source cues")
			}
		})
	}
}

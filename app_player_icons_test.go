package main

import (
	"image/color"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// A missing symbol or a color-only difference cannot pass this check.
// Compare silhouettes with the same foreground at the actual icon sizes.
func TestPlayerSymbolShapes(t *testing.T) {
	for _, size := range []int{22, 33} {
		seen := map[string]string{}
		for name, symbol := range map[string]*ui.SVG{
			"open": openSymbol, "menu": menuSymbol, "show": hiddenCommentsSymbol, "hide": commentsSymbol,
			"start": startSymbol, "back": backFiveSymbol, "forward": forwardFiveSymbol,
			"play": playSymbol, "pause": pauseSymbol, "fullscreen": fullScreenSymbol, "restore": restoreSymbol,
			"zero": volumeZeroSymbol, "low": volumeLowSymbol, "high": volumeSymbol, "mute": mutedSymbol,
		} {
			img := symbol.Image(size, size, color.Black)
			var mask []byte
			pixels := 0
			for y := range size {
				for x := range size {
					alpha := img.RGBAAt(x, y).A >> 7
					mask = append(mask, alpha)
					pixels += int(alpha)
				}
			}
			if pixels < size || pixels > size*size/2 || len(symbol.Unsupported()) > 0 {
				t.Fatalf("%s at %d px: %d opaque pixels, unsupported: %v", name, size, pixels, symbol.Unsupported())
			}
			if other := seen[string(mask)]; other != "" {
				t.Fatalf("%s and %s have the same silhouette at %d px", name, other, size)
			}
			seen[string(mask)] = name
		}
	}
}

func TestPlayerIconControls(t *testing.T) {
	a := newApplication()
	defer a.close()
	s := testStream(t)
	a.replace(s, "テスト.mp4", true)
	v := ui.NewTester(a.draw, 640, 400)
	for _, scale := range []float32{1, 1.5} {
		v.SetScale(scale)
		v.SetDark(scale > 1)
		for _, want := range []struct {
			name, tip string
			role      ui.Role
		}{
			{"開く", "動画を開く（Ctrl+O）", ui.RoleButton},
			{"弾幕", "弾幕を非表示にする", ui.RoleCheckBox},
			{"メニュー", "メニュー（右クリック / Shift+F10）", ui.RoleMenuButton},
			{"一時停止", "一時停止（Space）", ui.RoleButton},
			{"先頭へ戻る", "先頭へ戻る（0:00）", ui.RoleButton},
			{"5秒戻る", "5秒戻る", ui.RoleButton},
			{"5秒進む", "5秒進む", ui.RoleButton},
			{"消音", "消音（M）", ui.RoleButton},
			{"全画面にする", "全画面にする（F11）", ui.RoleButton},
		} {
			item, ok := v.AccessByRole(want.role, want.name)
			r := item.Bounds
			if !ok || item.Description != want.tip || !item.Focusable || item.Offscreen || item.Disabled ||
				r.W < 36 || r.W > 40 || r.H < 32 || r.X < 0 || r.X+r.W > 640 || r.Y+r.H > 400 {
				t.Fatalf("scale %g: unusable %s: %+v", scale, want.name, item)
			}
			v.Move(r.X+r.W/2, r.Y+r.H/2)
			v.Advance(time.Second)
			v.Frame()
			if _, ok := v.AccessByRole(ui.RoleTooltip, want.tip); !ok {
				t.Fatalf("scale %g: missing tooltip %q, got %q", scale, want.tip, v.Texts())
			}
		}
		v.Move(320, 160)
	}
	tabToControl(t, v, "一時停止")
	v.Key(0, ui.KeySpace)
	v.KeyRepeat(0, ui.KeySpace)
	if !s.Paused() || !controlFocused(v, "再生") {
		t.Fatal("Space changed focus or toggled playback twice")
	}
	seek, _ := v.Access("再生位置")
	v.Key(0, ui.KeyTab)
	if !controlFocused(v, "再生位置") {
		t.Fatal("Tab skipped the seek bar")
	}
	tabToControl(t, v, "消音")
	v.Key(0, ui.KeyEnter)
	v.KeyRepeat(0, ui.KeyEnter)
	if !s.Muted() || !controlFocused(v, "消音解除") {
		t.Fatal("Enter changed focus or toggled mute twice")
	}
	v.Key(0, ui.KeySpace)
	if s.Muted() || !s.Paused() || !controlFocused(v, "消音") {
		t.Fatal("Space on the speaker leaked to the movie")
	}
	click(t, v, "弾幕")
	if box, ok := v.Access("弾幕"); !ok || box.Checked || box.Description != "弾幕を表示する" || a.current.visible {
		t.Fatalf("wrong hidden comment state: %+v", box)
	}
	click(t, v, "再生速度")
	click(t, v, "2×")
	click(t, v, "再生")
	after, _ := v.Access("再生位置")
	if !v.HasText(" / 1:00") || !v.HasText("2×") || s.Rate() != 2 || !s.Playing() || after.Bounds != seek.Bounds {
		t.Fatalf("value lost or seek moved: %+v -> %+v, %q", seek, after, v.Texts())
	}
}

func TestPlayerTimelineWidth(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "架空.mp4", true)
	// Client area of the 940 px window used by the packaged file test.
	v := ui.NewTester(a.draw, 924, 520)
	track, ok := v.Access("再生位置")
	if !ok || track.Bounds.W <= 500 {
		t.Fatalf("seek track squeezed by buttons: %+v", track)
	}
}

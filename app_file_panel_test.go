package main

import (
	"image"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func fileDivider(t *testing.T, v *ui.Tester) ui.AccessInfo {
	t.Helper()
	v.Frame()
	d, ok := v.AccessByRole(ui.RoleSplitter, "")
	panel, shown := v.AccessByRole(ui.RoleRegion, "ファイル一覧")
	if !ok || !shown || panel.Bounds.X != 0 || panel.Bounds.W < 150 || !d.Focusable ||
		d.Bounds.W < 4 || !d.Bounds.Contains(panel.Bounds.W, 100) {
		t.Fatalf("missing left panel or usable divider: panel=%+v divider=%+v", panel, d)
	}
	return d
}

func TestFilePanelPlayback(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.volume = 0.37
	s := testStream(t)
	a.replace(s, "テスト.mp4", true)
	p := a.current
	v := ui.NewTester(a.draw, 1060, 720)
	initial := p.viewport
	if _, ok := v.AccessByRole(ui.RoleSplitter, ""); ok || initial.W != 1060 {
		t.Fatal("expected a full-width player at startup")
	}
	click(t, v, "再生速度")
	click(t, v, "2×")
	v.Advance(500 * time.Millisecond)
	check := func(want time.Duration, playing, visible, muted bool) {
		t.Helper()
		v.Frame()
		if a.current != p || p.stream != s || s.Position() != want || s.Rate() != 2 || s.Playing() != playing ||
			s.Volume() != 0.37 || s.Muted() != muted || p.visible != visible ||
			visible && (p.danmaku.Last != want.Milliseconds() || len(p.danmaku.Active) == 0) {
			t.Fatalf("clock=%v rate=%g playing=%t volume=%g muted=%t visible=%t overlay=%d",
				s.Position(), s.Rate(), s.Playing(), s.Volume(), s.Muted(), p.visible, p.danmaku.Last)
		}
	}
	check(time.Second, true, true, false)
	v.RightClickAt(600, 280)
	if item, ok := v.Access("ファイルパネル"); !ok || item.Checked {
		t.Fatal("missing unchecked toggle on video right click")
	}
	if err := v.ChooseMenuItem("ファイルパネル"); err != nil {
		t.Fatal(err)
	}
	d := fileDivider(t, v)
	if p.viewport.W >= initial.W || p.viewport.H != initial.H {
		t.Fatalf("player was not resized alongside panel: %+v", p.viewport)
	}
	check(time.Second, true, true, false)
	x := d.Bounds.X + d.Bounds.W/2
	v.Press(x, 280)
	v.Move(x+70, 280)
	v.Advance(500 * time.Millisecond)
	v.Release(x+70, 280)
	moved := fileDivider(t, v)
	if !moved.Focused || moved.Now != d.Now+70 {
		t.Fatalf("drag did not move the divider: %+v -> %+v", d, moved)
	}
	v.Key(0, ui.KeyLeft)
	width := fileDivider(t, v).Now
	if width >= moved.Now {
		t.Fatal("left arrow did not resize the focused divider")
	}
	check(2*time.Second, true, true, false)
	v.Key(ui.Shift, ui.KeyF10)
	if item, ok := v.Access("ファイルパネル"); !ok || !item.Checked {
		t.Fatal("missing checked toggle from the focused divider")
	}
	v.Key(0, ui.KeyEscape)
	keyboardMenu(t, v, "ファイルパネル", ui.KeyEnter)
	check(2*time.Second, true, true, false)
	if _, ok := v.Access("ファイル一覧"); ok || p.viewport != initial {
		t.Fatalf("hidden panel still takes space: %+v -> %+v", initial, p.viewport)
	}
	v.Key(0, ui.KeySpace)
	v.Key(0, ui.KeyM)
	click(t, v, "弾幕")
	keyboardMenu(t, v, "ファイルパネル", ui.KeySpace)
	if fileDivider(t, v).Now != width {
		t.Fatal("forgot the adjusted width when reopening")
	}
	tabToControl(t, v, "ファイルパネルを隠す")
	v.Key(0, ui.KeyTab)
	if !fileDivider(t, v).Focused {
		t.Fatal("divider is not reachable between the panel and player")
	}
	v.Key(0, ui.KeyRight)
	if fileDivider(t, v).Now != moved.Now {
		t.Fatal("right arrow did not resize the focused divider")
	}
	v.Advance(time.Second)
	check(2*time.Second, false, false, true)
	v.Key(ui.Shift, ui.KeyTab)
	v.Key(0, ui.KeySpace)
	if _, ok := v.Access("ファイル一覧"); ok {
		t.Fatal("Space on the hide button did not close the panel")
	}
	check(2*time.Second, false, false, true)
	keyboardMenu(t, v, "ファイルパネル", ui.KeyEnter)
	check(2*time.Second, false, false, true)
	click(t, v, "弾幕")
	check(2*time.Second, false, true, true)

	// An outstanding seek preview belongs to the old slider. Opening the
	// menu from the keyboard must not leave a stale preview or seek on release.
	for _, open := range []bool{false, true} {
		slider, _ := v.Access("再生位置")
		r := slider.Bounds
		x, y := r.X+r.W*0.7, r.Y+r.H/2
		v.Press(x, y)
		if _, held := p.scrub.Preview(); !held {
			t.Fatal("seek preview did not start")
		}
		keyboardMenu(t, v, "ファイルパネル", ui.KeyEnter)
		v.Release(x, y)
		if _, held := p.scrub.Preview(); held || a.panel.open != open {
			t.Fatalf("panel open=%t, stale preview=%t", a.panel.open, held)
		}
		check(2*time.Second, false, true, true)
	}
}

func TestFilePanelNarrowWindow(t *testing.T) {
	a := newApplication()
	defer a.close()
	v := ui.NewTester(a.draw, 1060, 720)
	v.SetDirection(ui.RightToLeft)
	chooseMenu(t, v, "ファイルパネル")
	d := fileDivider(t, v)
	if _, ok := v.Access("動画を開く"); !ok {
		t.Fatal("missing file picker on initial screen")
	}
	v.SetDirection(ui.LeftToRight)
	s, err := ui.NewVideoPlayer(longDensityVideo{testVideo{image.NewRGBA(image.Rect(0, 0, 64, 36))}})
	if err != nil {
		t.Fatal(err)
	}
	a.replace(s, strings.Repeat("長い動画名", 24)+".mp4", true)
	v.Frame()
	click(t, v, "一時停止")
	v.SetScale(1.5)
	// The 640 x 400 minimum Windows size includes the non-client frame.
	for _, w := range []int{620, 640, 720, 800, 860, 1060, 1920} {
		v.SetSize(w, 360)
		divider := fileDivider(t, v)
		for _, name := range []string{"開く", "弾幕", "メニュー", "再生", "再生位置", "先頭へ戻る", "5秒戻る", "5秒進む", "再生速度", "消音", "音量", "全画面にする"} {
			item, ok := v.Access(name)
			r := item.Bounds
			if !ok || item.Disabled || item.Offscreen || r.X < divider.Bounds.X+divider.Bounds.W ||
				r.W < 36 || r.H < 16 || r.X+r.W > float32(w) || r.Y+r.H > 360 || name == "再生位置" && r.W < 90 {
				t.Fatalf("width %d: unusable %q: %+v", w, name, item)
			}
		}
		if a.current.viewport.H < 120 || !s.Paused() || s.Position() != 0 {
			t.Fatalf("width %d: viewport=%+v position=%v", w, a.current.viewport, s.Position())
		}
		if w == 620 && divider.Now >= d.Now || w >= 1060 && divider.Now != d.Now {
			t.Fatalf("width %d: panel did not adapt and recover: %g -> %g", w, d.Now, divider.Now)
		}
	}
	v.SetSize(620, 360)
	play, _ := v.Access("再生")
	for _, name := range []string{"先頭へ戻る", "5秒戻る", "5秒進む", "再生速度", "消音", "音量", "全画面にする"} {
		control, _ := v.Access(name)
		r := control.Bounds
		v.Move(r.X+r.W/2, r.Y+r.H/2)
		v.Advance(time.Second)
		v.Frame()
		tip, ok := v.AccessByRole(ui.RoleTooltip, control.Description)
		if !ok || r.Y < play.Bounds.Y+play.Bounds.H || tip.Bounds.Y+tip.Bounds.H > play.Bounds.Y {
			t.Fatalf("wrapped %s tooltip %+v, first row %+v", name, tip, play.Bounds)
		}
	}
	r := checkDensityHint(t, v, "0:00～")
	v.ClickAt(r.X+r.W/2, r.Y+r.H/2)
	v.Key(0, ui.KeyRight)
	if !s.Paused() || s.Position() != time.Hour+5*time.Second {
		t.Fatalf("seek missed after resize: %v", s.Position())
	}
	// Drag well beyond each stop. The divider owns the gesture even
	// when the pointer is released on the player's side.
	for _, end := range []float32{30, 580} {
		d := fileDivider(t, v)
		v.Press(d.Bounds.X+d.Bounds.W/2, 130)
		v.Move(end, 130)
		v.Release(end, 130)
		stop := fileDivider(t, v)
		if stop.Max <= stop.Min || end < 100 && stop.Now != stop.Min || end > 500 && stop.Now != stop.Max ||
			!s.Paused() || s.Position() != time.Hour+5*time.Second {
			t.Fatalf("divider at %g: %+v, position=%v", end, stop, s.Position())
		}
	}
}

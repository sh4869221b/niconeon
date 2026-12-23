package main

import (
	"errors"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/danmaku"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// At 5 s the two LAYER lines coincide. Make the moving box taller than
// the picture so this remains a genuine unavoidable overlap. Its last
// line is outside the clip. The fixed comment still paints last.
func dragPosterReply() string {
	const rows = `{"body":"FIRST","vposMs":0,"commands":["ue","yellow","big"],"userId":"` + testAccount + `"},
{"body":"LAYER\n\n\n\n\n\n\n\n\n\n\nX","vposMs":4000,"commands":["cyan","big","184"],"userId":"` + testAnonymous + `"},
{"body":"LAYER","vposMs":4000,"commands":["ue","yellow","big"],"userId":"` + testAccount + `"},
{"body":"OTHER","vposMs":10000,"commands":["ue","cyan","big","184"],"userId":"` + testAnonymous + `"},
{"body":"FIRST","vposMs":15000,"commands":["ue","yellow","big"]}`
	return guestThreads(strings.Replace(mainThread, liveRow, rows, 1), ownerThread)
}

func TestPosterDragAndUndo(t *testing.T) {
	a := newApplication()
	defer a.close()
	updates := make(chan func(), 5)
	a.post = func(f func()) { updates <- f }
	a.fetch = syntheticGuestWithKey(testWatch, dragPosterReply(), newPosterKey())
	save := func([]posterToken) error { return nil }
	deny := func([]posterToken) error { return errors.New("private path") }
	a.posters.save = save
	a.replace(testStream(t), "[sm9].mp4", false)
	p := a.current
	const scale = 1.5
	view := ui.NewTester(a.draw, 640, 400)
	view.SetScale(scale)
	waitFor(t, updates)()
	p.stream.Pause()
	p.seek(5 * time.Second)
	view.Frame()
	checkSeekRows(t, p, 5*time.Second, 1, 2)
	if p.danmaku.Active[0].Y != p.danmaku.Active[1].Y || p.danmaku.Active[0].Height <= p.danmaku.Height {
		t.Fatal("drag must target an actual overlap")
	}
	first, second := p.posters.forCue(p.allCues[0]), p.posters.forCue(p.allCues[1])

	// Drive the actual player from the rendered color, independent of the
	// label geometry and the height of the controls and error banner.
	point := func(yellow bool) (float32, float32) {
		t.Helper()
		img := view.Image()
		for y := 0; y < img.Bounds().Dy(); y++ {
			for x := 0; x < img.Bounds().Dx(); x++ {
				c := img.RGBAAt(x, y)
				if c.G > 220 && (yellow && c.R > 220 && c.B < 40 || !yellow && c.B > 220 && c.R < 40) {
					return (float32(x) + 0.5) / scale, (float32(y) + 0.5) / scale
				}
			}
		}
		t.Fatal("no painted cue of the expected color")
		return 0, 0
	}
	target := func() (float32, float32) {
		t.Helper()
		el, ok := view.Access("メニュー")
		r := el.Bounds
		if !ok || el.Disabled || el.Offscreen || r.X+r.W > 640 || r.Y+r.H > 400 {
			t.Fatal("missing or inaccessible NG target")
		}
		return r.X + r.W/2, r.Y + r.H/2
	}
	drag := func(yellow bool) {
		t.Helper()
		view.Press(point(yellow))
		view.Move(target())
		if !view.HasText("NGにドロップ") {
			t.Fatal("missing drag feedback")
		}
		view.Release(target())
		view.Move(320, 180) // Keep the menu tooltip off the next cue.
	}
	commit := func() {
		t.Helper()
		waitFor(t, updates)()
		view.Frame()
	}
	check := func(undo posterToken, entries ...posterToken) {
		t.Helper()
		if a.posters.writing || !slices.Equal(a.posters.entries, entries) || a.posters.undo != undo ||
			hasMenuItem(t, view, "NG登録を取り消す") != (undo != "") || a.comments != nil || len(updates) != 0 {
			t.Fatal("unexpected NG list, undo, dialog or pending edit")
		}
	}

	// Don't let a keyboard menu replace the panel layout in the middle
	// of a comment drag. Both the menu and the next drag must still work.
	chooseMenu(t, view, "ファイルパネル")
	view.Press(point(true))
	view.Move(330, 160)
	view.Key(0, ui.KeyContextMenu)
	if len(view.Menu()) != 0 || !p.danmaku.drag.moving {
		t.Fatal("keyboard menu interrupted the active drag")
	}
	view.Release(330, 160)
	if p.danmaku.drag.moving || a.posters.writing || !p.stream.Paused() {
		t.Fatal("releasing on the picture did not finish the drag cleanly")
	}
	keyboardMenu(t, view, "ファイルパネル", ui.KeyEnter)

	view.RightClickAt(point(true))
	if !slices.Contains(view.Menu(), "コメント一覧・NGユーザー") || p.danmaku.drag.held || !p.stream.Paused() {
		t.Fatal("right click on an identifiable comment toggled or dragged the movie")
	}
	view.Key(0, ui.KeyEscape)
	drag(true)
	if !a.posters.writing || !view.HasText("NG保存中…") || len(p.cues) != 5 || a.posters.undo != "" {
		t.Fatal("missing save status or changed the overlay or undo before publication")
	}
	commit()
	check(first, first)
	checkSeekRows(t, p, 5*time.Second, 1)
	if p.danmaku.posters.forCue(p.danmaku.cues[p.danmaku.Active[0].Index]) != second {
		t.Fatal("blocked the lower moving label instead of the top label")
	}
	a.changePoster(first, true)
	a.changePoster("", true)
	check(first, first)

	// A miss on the video, Escape, capture loss, a blank press, and
	// disabled comments must not replace the working undo or seek/play.
	x, y := point(false)
	view.Press(x, y)
	view.Move(320, 180)
	view.Release(320, 180)
	view.Press(x, y)
	view.Move(target())
	view.Key(0, ui.KeyEscape)
	view.Release(target())
	view.Press(x, y)
	view.Move(target())
	view.CancelPress()
	view.Press(320, 180)
	view.Move(target())
	view.Release(target())
	click(t, view, "弾幕")
	view.Press(x, y)
	view.Move(target())
	view.Release(target())
	click(t, view, "弾幕")
	check(first, first)
	if !p.stream.Paused() || p.stream.Position() != 5*time.Second {
		t.Fatal("a canceled, missed or hidden drag changed playback")
	}

	a.posters.save = deny
	drag(false)
	commit()
	check(first, first)
	checkSeekRows(t, p, 5*time.Second, 1)
	if !view.HasText(posterSaveNotice) {
		t.Fatal("unreported registration failure")
	}
	a.posters.save = save
	drag(false)
	commit()
	check(second, first, second)
	checkSeekRows(t, p, 5*time.Second)
	a.changePoster(first, true)
	check(second, first, second)
	a.posters.save = deny
	chooseMenu(t, view, "NG登録を取り消す")
	commit()
	check(second, first, second)
	checkSeekRows(t, p, 5*time.Second)
	if !view.HasText(posterSaveNotice) {
		t.Fatal("unreported undo failure")
	}
	a.posters.save = save
	chooseMenu(t, view, "NG登録を取り消す")
	commit()
	check("", first)
	checkSeekRows(t, p, 5*time.Second, 1)

	// Keep the original press as the source even as the scrolling label
	// moves away. A simple click still toggles the movie.
	view.Press(point(false))
	view.Release(point(false))
	if !p.stream.Playing() {
		t.Fatal("ordinary click on a comment no longer plays the video")
	}
	view.Press(point(false))
	view.Advance(2100 * time.Millisecond)
	view.Frame()
	if len(p.danmaku.Active) != 0 {
		t.Fatal("expected the selected cue to have left the picture")
	}
	view.Move(target())
	view.Release(target())
	commit()
	check(second, first, second)
	if !p.stream.Playing() || p.stream.Position() != 7100*time.Millisecond {
		t.Fatal("a drag interrupted playback")
	}
}

func TestPosterHitClippingAndUnknownTop(t *testing.T) {
	token, _ := newPosterKey().identify("sm9", testAccount, nil)
	box := commentBox{Start: 0, End: 4000, Width: 100, Height: 18, Y: 12}
	d := danmakuOverlay{posters: posterByRow{token, ""}, cues: []danmakuCue{{}, {Row: 1}}, Overlay: danmaku.Overlay{Width: 300, Height: 200, Last: 500,
		Active: []drawnComment{{Box: box}}}}
	if d.posterAt(275, 15) != token || d.posterAt(300, 15) != "" || d.posterAt(240, 15) != "" || d.posterAt(275, 30) != "" {
		t.Fatal("incorrect hit region at the right clip edge")
	}
	d.Last = 3500
	if d.posterAt(25, 15) != token || d.posterAt(-1, 15) != "" || d.posterAt(55, 15) != "" {
		t.Fatal("incorrect hit region at the left clip edge")
	}
	d.Active = append(d.Active, drawnComment{Box: box, Index: 1})
	if d.posterAt(25, 15) != "" {
		t.Fatal("an unidentified foreground comment leaked through to another poster")
	}
}

func TestPosterHitThroughBlankSpace(t *testing.T) {
	first, _ := newPosterKey().identify("sm9", testAccount, nil)
	second, _ := newPosterKey().identify("sm9", testAnonymous, nil)
	top := drawnComment{Body: "A　　　B\n\nMMMMM", Index: 1, FontSize: 26, Style: commentStyle{Position: topComment}}
	top.Width, top.Height = ui.MeasureTextExtent(top.Body, danmaku.Font(top.FontSize), 0, false)
	d := danmakuOverlay{posters: posterByRow{first, second}, cues: []danmakuCue{{}, {Row: 1}}, Overlay: danmaku.Overlay{Width: 640, Height: 360, Active: []drawnComment{
		{Box: top.Box, Body: "MMMMM", Style: top.Style},
		top,
	}}}
	if d.posterAt(320, top.Height/6) != first || d.posterAt(320, top.Height/2) != first ||
		d.posterAt(320, top.Height*5/6) != second {
		t.Fatal("a foreground label intercepted a gap or missed its visible text")
	}
}

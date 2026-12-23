package main

import (
	"image"
	"os"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestCommentDensityRecordedTimes(t *testing.T) {
	cues := makeDanmakuCues([]timedComment{
		{Body: "zero"},
		{Body: "fixed", VposMs: 3999, Commands: []string{"ue"}},
		{Body: "moving", VposMs: 4000},
		{Body: "moving", VposMs: 4000},
		{Body: "bottom", VposMs: 4999, Commands: []string{"shita"}},
		{Body: "partial", VposMs: 5249},
		{Body: "end", VposMs: 5250},
		{Body: "outside", VposMs: 60000},
	})
	original := slices.Clone(cues)
	var d commentDensity
	const duration = 5250 * time.Millisecond
	d.update(cues, duration, 400)
	if d.Step != time.Second || d.Peak != 3 || !slices.Equal(d.Counts, []int{1, 0, 0, 1, 3, 1}) ||
		!slices.Equal(original, cues) {
		t.Fatalf("unexpected counts or reordered cues: %+v", d)
	}
	for at, prefix := range map[time.Duration]string{
		0:                       "0:00～0:01　コメント 1 件",
		3999 * time.Millisecond: "0:03～0:04　コメント 1 件",
		4 * time.Second:         "0:04～0:05　コメント 3 件",
		duration:                "0:05～0:05.250　コメント 1 件",
	} {
		if got := d.hint(at); got != prefix+"（読み込み分）" {
			t.Fatalf("at %s: %s", at, got)
		}
	}
	d.update(cues, 400*time.Millisecond, 400)
	if !slices.Equal(d.Counts, []int{1}) || !strings.HasPrefix(d.hint(0), "0:00～0:00.400") {
		t.Fatalf("shorter movie retained previous bins: %+v", d)
	}
}

func TestCommentDensityBoundedAndReused(t *testing.T) {
	cues := make([]danmakuCue, nativeCommentLimit)
	for i := range cues {
		cues[i].Start = (24*time.Hour - time.Millisecond).Milliseconds() - scrollLeadMS
	}
	var d commentDensity
	for _, width := range []float32{30, 340, 4096} {
		d.update(cues, 24*time.Hour, width)
		if len(d.Counts) > 320 || d.Peak != nativeCommentLimit || d.Counts[len(d.Counts)-1] != d.Peak {
			t.Fatalf("width %g: %+v", width, d)
		}
		before := &d.Counts[0]
		d.update(cues, 24*time.Hour, width)
		if &d.Counts[0] != before {
			t.Fatal("rebuilt unchanged counts")
		}
	}
}

func checkDensityHint(t *testing.T, v *ui.Tester, want string) ui.Rect {
	t.Helper()
	v.Frame()
	s, ok := v.Access("再生位置")
	if !ok || !strings.HasPrefix(s.Description, want) || !strings.Contains(s.Description, "Home・End") {
		t.Fatalf("want %q and shortcuts on seek slider, got %+v", want, s)
	}
	return s.Bounds
}

func TestCommentDensitySeekAndVisibility(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "A.mp4", true)
	p := a.current
	v := ui.NewTester(a.draw, 1060, 720)
	click(t, v, "一時停止")
	initial := p.viewport
	for _, width := range []int{1060, 800} {
		v.SetSize(width, 540)
		v.SetDark(width == 800)
		v.Frame()
		s, _ := v.Access("再生位置")
		r := s.Bounds
		// Point at the bars themselves, below the native track. Only
		// the 4 s bin contains the three moving cues that enter at 3 s.
		x := func(sec float32) float32 { return r.X + 10 + (r.W-20)*sec/60 }
		y := r.Y + r.H - 3
		v.Move(x(3.5), y)
		checkDensityHint(t, v, "0:03～0:04　コメント 0 件")
		v.Move(x(4.5), y)
		v.Advance(time.Second)
		checkDensityHint(t, v, "0:04～0:05　コメント 3 件")
		if !v.HasText("0:04～0:05　コメント 3 件（読み込み分）") {
			t.Fatalf("no visible hover count: %q", v.Texts())
		}
		v.Press(x(4.5), y)
		v.Move(x(30), y)
		if p.stream.Position() != 0 || !v.HasText("0:30 / 1:00") {
			t.Fatal("drag changed the clock or lost its preview")
		}
		v.Release(x(30), y)
		if p.stream.Position() != 30*time.Second || !controlFocused(v, "再生位置") {
			t.Fatal("release or slider focus lost")
		}
		v.Move(5, 5)
		v.Key(0, ui.KeyHome)
		v.Key(0, ui.KeyRight)
		checkDensityHint(t, v, "0:05～0:06　コメント 1 件")
		v.Key(0, ui.KeyLeft)
		if p.stream.Position() != 0 || !p.stream.Paused() {
			t.Fatal("keys or resize changed pause")
		}
	}
	v.SetSize(1060, 720)
	click(t, v, "弾幕")
	checkDensityHint(t, v, "0:00～0:01　コメント 1 件")
	chooseMenu(t, v, "設定")
	editor := settingsView(t, a, v)
	click(t, editor, "コメント密度")
	checkDensityHint(t, v, "矢印")
	if p.visible || !a.settings.values.CommentDensityHidden || !p.stream.Paused() {
		t.Fatal("independent visibility changed playback")
	}
	click(t, v, "弾幕")
	v.Frame()
	if p.viewport != initial {
		t.Fatalf("density changed video bounds: %+v to %+v", initial, p.viewport)
	}
	click(t, editor, "コメント密度")
	dismissSettings(t, a, v, editor)
	click(t, v, "再生速度")
	click(t, v, "2×")
	click(t, v, "再生")
	v.Advance(2 * time.Second)
	checkDensityHint(t, v, "0:04～0:05　コメント 3 件")
	if !p.visible || !p.stream.Playing() || p.stream.Rate() != 2 || p.stream.Position() != 4*time.Second {
		t.Fatal("toggling density interrupted the media clock or overlay")
	}
}

type longDensityVideo struct{ testVideo }

func (longDensityVideo) Duration() time.Duration { return 2 * time.Hour }

func TestCommentDensityLongClock(t *testing.T) {
	a := newApplication()
	defer a.close()
	s, err := ui.NewVideoPlayer(longDensityVideo{testVideo{image.NewRGBA(image.Rect(0, 0, 64, 36))}})
	if err != nil {
		t.Fatal(err)
	}
	a.replace(s, "long.mp4", true)
	v := ui.NewTester(a.draw, 640, 400)
	click(t, v, "一時停止")
	before, _ := v.Access("再生位置")
	r := before.Bounds
	v.Press(r.X+10, r.Y+5)
	v.Move(r.X+10+(r.W-20)*0.75, r.Y+5)
	after, _ := v.Access("再生位置")
	if r.W < 80 || r != after.Bounds || !v.HasText("1:30:00 / 2:00:00") {
		t.Fatalf("seek range moved or clock lost: %+v -> %+v (%q)", r, after.Bounds, v.Texts())
	}
}

func TestCommentDensitySourcesAndLateReplies(t *testing.T) {
	base := commentCache(t.TempDir())
	saved := fixtureSnapshot("sm9", 0, "CACHE")
	if err := base.save(saved); err != nil {
		t.Fatal(err)
	}
	a, updates := fallbackPlayer(t, base)
	a.cache.save = nil
	a.files = commentFileSource{os.Open, newPosterKey()}
	a.settings.values.DanmakuHidden = true
	a.fetch = unexpectedGuest(t)
	a.replace(testStream(t), "A [sm9].mp4", false)
	v := ui.NewTester(a.draw, 1060, 720)
	check := func(want string) { t.Helper(); checkDensityHint(t, v, want) }
	check("コメント未取得")
	chooseMenu(t, v, "設定")
	editor := settingsView(t, a, v)
	click(t, editor, "コメント密度")
	check("矢印")
	click(t, editor, "コメント密度")
	dismissSettings(t, a, v, editor)
	p := a.current
	if !p.autoFetch || p.pending != nil || len(updates) != 0 {
		t.Fatal("density started a deferred lookup")
	}
	chooseMenu(t, v, offlineControl)
	check("コメント取得中")
	waitFor(t, updates)()
	check("0:00～0:01　コメント 1 件")
	p.selectComments(a, []string{writeComments(t, "broken.json", "[")}, nil)
	check("コメント取得中")
	waitFor(t, updates)()
	check("0:00～0:01　コメント 1 件") // Failed replacement retains the current source.
	p.selectComments(a, []string{ytComments}, nil)
	waitFor(t, updates)()
	p.seek(4 * time.Second)
	check("0:04～0:05　コメント 1 件")
	a.filters.rules = testFilters(t, "^予告|^THIRD$")
	p.filterText(a)
	check("コメントを照合中")
	waitFor(t, updates)()
	check("0:04～0:05　コメント 0 件")
	p.filterPosters([]posterToken{p.posters.forCue(p.allCues[0])})
	check("フィルター後のコメント 0 件")
	a.filters.rules = nil
	p.filterText(a)
	check("0:04～0:05　コメント 1 件")
	chooseMenu(t, v, "保存分を表示")
	check("コメント取得中")
	late := waitFor(t, updates)
	a.replace(testStream(t), "B.mp4", false)
	late()
	check("コメント未取得")
	chooseMenu(t, v, offlineControl)
	a.fetch = syntheticGuest(testWatch, guestThreads(mainThread, ownerThread))
	a.current.request("sm9", a)
	late = waitFor(t, updates)
	a.fetch = syntheticGuest(testWatch, emptyThreads)
	a.current.request("sm9", a)
	waitFor(t, updates)()
	late()
	check("コメント 0 件（読み込み分）")
	if a.current.density.Peak != 0 || !a.current.stream.Playing() || a.current.visible {
		t.Fatal("late response displaced empty result or interrupted the movie")
	}
}

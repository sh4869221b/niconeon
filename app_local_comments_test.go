package main

import (
	"context"
	"errors"
	"os"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestLocalCommentsAtMediaTime(t *testing.T) {
	a, updates := fallbackPlayer(t, commentCache(t.TempDir()))
	a.files = commentFileSource{os.Open, newPosterKey()}
	a.settings.values.Offline = true
	a.replace(testStream(t), "別名.mp4", false)
	p := a.current
	view := ui.NewTesterWith(a.draw, 640, 400, ui.TesterOptions{Now: time.Unix(1, 0)})
	view.SetScale(1.5)
	view.Key(ui.Shift, ui.KeyF10)
	if button, ok := view.Access("コメントを開く"); !ok || button.Disabled || button.Offscreen ||
		button.Bounds.X+button.Bounds.W > 640 || button.Bounds.Y+button.Bounds.H > 400 {
		t.Fatalf("inaccessible picker: %+v", button)
	}
	view.Key(0, ui.KeyEscape)
	click(t, view, "一時停止")
	p.setRate(2)
	p.seek(5 * time.Second)
	p.selectComments(a, []string{ytComments}, nil)
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("ファイル 4 件（動画ID未照合）") || p.id != "" || p.editing || len(p.danmaku.Active) != 1 ||
		p.danmaku.Active[0].Body != "予告12" || !p.stream.Paused() || p.stream.Position() != 5*time.Second || p.stream.Rate() != 2 {
		t.Fatalf("wrong paused frame or source: %q, %+v", view.Texts(), p.danmaku.Active)
	}
	moving := p.danmaku.Active[0]
	x := moving.X(p.danmaku.Last, p.danmaku.Width)
	click(t, view, "弾幕")
	p.seek(0)
	view.Frame()
	click(t, view, "弾幕")
	click(t, view, "再生")
	view.Frame()
	view.Advance(2500 * time.Millisecond)
	view.Frame()
	if !p.stream.Playing() || p.danmaku.Last != 5000 || len(p.danmaku.Active) != 1 ||
		p.danmaku.Active[0].X(p.danmaku.Last, p.danmaku.Width) != x || p.danmaku.Active[0].Style != moving.Style {
		t.Fatal("2x playback and seek disagreed at 5 seconds")
	}

	// A bad replacement must leave the current source and its filter data
	// intact, even if the original comment is hidden at the time.
	all, bodies := slices.Clone(p.allCues), slices.Clone(p.bodies)
	for _, tc := range []struct {
		name, data string
		want       error
	}{
		{"empty.json", "[]", errCommentFileEmpty},
		{"broken.json", `[{"body":"partial","vposMs":1},`, errCommentFileFormat},
		{"invisible.json", `[{"body":"` + strings.Repeat(" ", 241) + `x","vposMs":1}]`, errCommentFileRow},
		{"[sm1] [nm2].json", "[]", errCommentFileID},
	} {
		p.selectComments(a, []string{writeComments(t, tc.name, tc.data)}, nil)
		waitFor(t, updates)()
		view.Frame()
		if !view.HasText(tc.want.Error()) || !view.HasText("ファイル 4 件（動画ID未照合）") ||
			!slices.Equal(p.cues, all) || !slices.Equal(p.bodies, bodies) || !p.stream.Playing() ||
			p.stream.Position() != 5*time.Second || p.stream.Rate() != 2 || len(p.danmaku.Active) != 1 {
			t.Fatalf("lost state after %s: %q", tc.name, view.Texts())
		}
	}
	a.filters.rules = testFilters(t, "^予告")
	p.filterText(a)
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("本文で非表示 1 件") || len(p.danmaku.Active) != 0 || a.cache.queue != nil {
		t.Fatal("file data was not filtered in place")
	}
	p.selectComments(a, nil, errors.New("private details"))
	p.selectComments(a, nil, nil)
	if p.fileStatus != "ファイル選択画面を開けませんでした" || !slices.Equal(all, p.allCues) || len(p.cues) != 3 {
		t.Fatal("dialog failure or cancellation replaced filtered comments")
	}
	view.Advance(500 * time.Millisecond)
	view.Frame()
	if p.stream.Position() != 6*time.Second {
		t.Fatal("a rejected import interrupted playback")
	}
}

func TestLocalCommentsSupersedeRequests(t *testing.T) {
	a, updates := fallbackPlayer(t, commentCache(t.TempDir()))
	a.fetch = syntheticGuest(testWatch, guestThreads(mainThread, ownerThread))
	a.files = commentFileSource{os.Open, newPosterKey()}
	a.replace(testStream(t), "動画 [sm9].mp4", false)
	p := a.current
	view := ui.NewTester(a.draw, 800, 500)
	guest := waitFor(t, updates)
	read := func(path string) func() {
		t.Helper()
		p.selectComments(a, []string{path}, nil)
		return waitFor(t, updates)
	}
	stale := read(ytComments)
	fresh := read(writeComments(t, "最新 [SM9].json", `[{"vposMs":0,"body":"NEW","commands":["ue"]}]`))
	p.selectComments(a, nil, nil)
	fresh()
	stale()
	guest()
	view.Frame()
	if !view.HasText("ファイル 1 件（動画ID一致）") || len(p.cues) != 1 || p.cues[0].Body != "NEW" ||
		p.pending != nil || p.autoFetch || p.saving != nil || a.cache.queue != nil {
		t.Fatalf("accepted earlier selection or guest reply: %q", view.Texts())
	}
	a.fetch = func(context.Context, string) (fetchedComments, error) {
		t.Error("unexpected external request")
		return fetchedComments{}, errors.New("unexpected")
	}
	chooseMenu(t, view, offlineControl)
	chooseMenu(t, view, offlineControl)
	chooseMenu(t, view, offlineControl)
	read(writeComments(t, "[nm9].json", `[]`))()
	view.Frame()
	if !view.HasText(errCommentFileID.Error()) || !hasMenuItem(t, view, "保存分を表示") ||
		len(p.cues) != 1 || p.cues[0].Body != "NEW" || !p.stream.Playing() || len(updates) != 0 {
		t.Fatalf("mode change or wrong ID replaced the file: %q", view.Texts())
	}
	stale = read(ytComments)
	chooseMenu(t, view, "保存分を表示")
	waitFor(t, updates)()
	stale()
	view.Frame()
	if p.fileSource != "" || p.fileStatus != "" || len(p.cues) != 0 || !view.HasText("オフライン・動画のみ（保存分なし）") {
		t.Fatalf("late file replaced explicit ID lookup for same video: %q", view.Texts())
	}
	stale = read(ytComments)
	a.replace(testStream(t), "switch.mp4", true)
	stale()
	view.Frame()
	if hasMenuItem(t, view, "コメントを開く") || a.current.fileSource != "" || len(a.current.cues) != len(demoCues()) {
		t.Fatal("local comments followed a video switch")
	}
}

func TestLocalCommentsFilterAtDelivery(t *testing.T) {
	a, updates := fallbackPlayer(t, commentCache(t.TempDir()))
	a.files = commentFileSource{os.Open, newPosterKey()}
	a.replace(testStream(t), "local.mp4", false)
	p := a.current
	p.selectComments(a, []string{ytComments}, nil)
	first := waitFor(t, updates)
	a.filters.rules = testFilters(t, ".*")
	first()
	stale := waitFor(t, updates)
	p.selectComments(a, []string{ytComments}, nil)
	second := waitFor(t, updates)
	a.filters.rules = testFilters(t, "^予告")
	second()
	matched := waitFor(t, updates)
	a.posters.entries = []posterToken{p.posters.forCue(p.allCues[0])}
	matched()
	stale()
	if len(p.allCues) != 4 || len(p.textCues) != 3 || len(p.cues) != 1 || p.cues[0].Body != "THIRD" {
		t.Fatal("an old filter result won or a more recent poster edit was lost")
	}
	p.selectComments(a, []string{ytComments}, nil)
	late := waitFor(t, updates)
	a.close()
	late()
	if p.fileSource != "" || p.cues != nil || a.cache.queue != nil {
		t.Fatal("accepted file data during shutdown")
	}
}

func TestLocalCommentsWhileHidden(t *testing.T) {
	a, updates := fallbackPlayer(t, commentCache(t.TempDir()))
	a.files = commentFileSource{os.Open, newPosterKey()}
	a.settings.values.DanmakuHidden = true
	a.fetch = func(context.Context, string) (fetchedComments, error) {
		t.Error("file selection revived an automatic request")
		return fetchedComments{}, errors.New("unexpected")
	}
	a.replace(testStream(t), "動画 sm9 so9.mp4", false)
	view := ui.NewTester(a.draw, 640, 400)
	p := a.current
	p.selectComments(a, []string{ytComments}, nil)
	if !strings.Contains(p.fileStatus, "複数の動画ID") || p.pending != nil {
		t.Fatal("ambiguous video filename treated as missing identity")
	}
	a.replace(testStream(t), "動画 [sm9].mp4", false)
	view.Frame()
	p = a.current
	if !p.autoFetch || p.visible {
		t.Fatal("expected hidden video with deferred guest request")
	}
	p.selectComments(a, []string{ytComments}, nil)
	result := waitFor(t, updates)
	chooseMenu(t, view, offlineControl)
	chooseMenu(t, view, offlineControl)
	result()
	view.Frame()
	if p.visible || p.autoFetch || len(p.cues) != 4 || p.pending != nil || !p.stream.Playing() {
		t.Fatal("file changed visibility or was discarded during mode changes")
	}
	p.selectComments(a, []string{writeComments(t, "wrong [nm9].json", "[]")}, nil)
	waitFor(t, updates)()
	view.Frame()
	if p.visible || !view.HasText(errCommentFileID.Error()) || len(p.cues) != 4 {
		t.Fatal("wrong ID cleared or revealed the hidden file")
	}
	click(t, view, "弾幕")
	view.Frame()
	if len(p.danmaku.Active) != 1 || p.danmaku.Active[0].Body != "START" || p.pending != nil || a.cache.queue != nil {
		t.Fatal("showing the overlay lost the manual source")
	}
}

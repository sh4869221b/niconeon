package main

import (
	"context"
	"errors"
	"fmt"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func filterReply() string {
	const rows = `{"body":"予告12","vposMs":0,"commands":["ue","yellow","big"],"userId":"` + testAccount + `"},
{"body":"予告編","vposMs":5000,"commands":["ue","cyan","big"],"userId":"` + testAccount + `"},
{"body":"続き","vposMs":10000,"commands":["ue","yellow","big","184"],"userId":"` + testAnonymous + `"},
{"body":"予告99","vposMs":15000,"commands":["ue","cyan","big"]}`
	return guestThreads(strings.Replace(mainThread, liveRow, rows, 1), ownerThread)
}

func TestTextFilterEditorAndPausedPicture(t *testing.T) {
	a := newApplication()
	defer a.close()
	updates := make(chan func(), 5)
	a.post = func(f func()) { updates <- f }
	a.fetch = syntheticGuestWithKey(testWatch, filterReply(), newPosterKey())
	var saves int
	save := func(textFilters) error { saves++; return nil }
	a.filters.save = save
	view := ui.NewTester(a.draw, 640, 400)
	view.SetScale(1.5)
	chooseMenu(t, view, "本文フィルター")
	if !view.Focused("正規表現") {
		t.Fatalf("missing input focus: %q", view.Texts())
	}
	view.Type("仮入力")
	view.Key(0, ui.KeyEscape)
	a.replace(testStream(t), "日本語 [sm9].mp4", false)
	view.Frame()
	p := a.current
	deliver := func() {
		t.Helper()
		waitFor(t, updates)()
		view.Frame()
	}
	deliver()
	p.stream.Pause()
	p.setRate(1.5)
	p.seek(0)
	view.Frame()
	full := slices.Clone(p.allCues)
	chooseMenu(t, view, "本文フィルター")
	if a.filters.draft != "" || !view.Focused("正規表現") || len(full) != 4 {
		t.Fatalf("wrong initial state: %q", view.Texts())
	}
	view.Compose("予告", 2)
	view.Type("予告[0-9]+")
	view.Key(0, ui.KeyEnter)
	if !a.filters.writing || len(a.filters.rules) != 0 || !slices.Equal(p.cues, full) {
		t.Fatal("uncommitted change affected playback")
	}
	deliver() // written list
	deliver() // new visible cues
	if !view.HasText("式を追加しました。") || len(a.filters.rules) != 1 || !slices.Equal(p.cues, full[1:3]) ||
		!slices.Equal(p.allCues, full) || len(p.danmaku.Active) != 0 || saves != 1 {
		t.Fatalf("added rule did not hide matching known and unknown posters: %q", view.Texts())
	}
	original := a.filters.rules[0]
	for _, name := range []string{"正規表現", "追加", "式 1 を編集", "式 1 を削除", "閉じる"} {
		el, ok := view.Access(name)
		if !ok || el.Offscreen || el.Disabled || el.Bounds.W < 15 || el.Bounds.H < 15 ||
			el.Bounds.X+el.Bounds.W > 640 || el.Bounds.Y+el.Bounds.H > 400 {
			t.Fatalf("inaccessible %q: %+v", name, el)
		}
	}
	click(t, view, "式 1 を編集")
	if value, ok := view.Access("正規表現"); !ok || value.Value != original.String() {
		t.Fatalf("wrong edit value: %+v", value)
	}
	replace := func(text string) {
		t.Helper()
		click(t, view, "正規表現")
		view.Key(ui.Ctrl, ui.KeyA)
		view.Type(text)
		click(t, view, "変更を保存")
		deliver()
	}
	replace("[")
	if !view.HasText("正規表現に閉じ角括弧 ] がありません。") {
		t.Fatalf("missing reason: %q", view.Texts())
	}
	replace(strings.Repeat("長", 500))
	if !view.HasText("正規表現は 128 文字以内で入力してください。") || saves != 1 {
		t.Fatalf("long input was truncated into a saved filter: %q", view.Texts())
	}
	a.filters.save = func(textFilters) error { return errors.New("private details") }
	replace("続き")
	if !view.HasText(filterSaveNotice) || a.filters.rules[0] != original || !slices.Equal(p.cues, full[1:3]) ||
		p.filtering != nil || a.settings.queue != nil {
		t.Fatal("failed edit changed compiled list, display or settings")
	}
	a.filters.save = save
	click(t, view, "変更を保存")
	deliver()
	deliver()
	click(t, view, "閉じる")
	if !view.HasText("本文で非表示 1 件") || len(p.danmaku.Active) != 1 || p.danmaku.Active[0].Body != "予告12" ||
		!p.stream.Paused() || p.stream.Position() != 0 || p.stream.Rate() != 1.5 || saves != 2 {
		t.Fatal("retry failed to restore the paused picture at the same rate")
	}
	chooseMenu(t, view, "本文フィルター")
	click(t, view, "式 1 を削除")
	deliver()
	click(t, view, "閉じる")
	if !slices.Equal(p.cues, full) || len(a.filters.rules) != 0 || saves != 3 || len(updates) != 0 {
		t.Fatal("deletion failed to restore the exact original sequence")
	}
}

func TestTextFiltersIgnoreStaleResultsAndPreservePosterUndo(t *testing.T) {
	a := newApplication()
	defer a.close()
	updates := make(chan func(), 5)
	a.post = func(f func()) { updates <- f }
	a.fetch = syntheticGuestWithKey(testWatch, filterReply(), newPosterKey())
	a.filters.save = func(textFilters) error { return nil }
	a.posters.save = func([]posterToken) error { return nil }
	a.replace(testStream(t), "[sm9].mp4", false)
	p := a.current
	view := ui.NewTester(a.draw, 800, 500)
	lateReply := waitFor(t, updates)
	a.changeTextFilter(0, ".*", false)
	waitFor(t, updates)()
	lateReply()
	stale := waitFor(t, updates)
	view.Frame()
	if len(p.cues) != 0 || len(p.danmaku.Active) != 0 || len(p.allCues) != 4 {
		t.Fatal("unfiltered frame while matching the in-flight reply")
	}
	a.changeTextFilter(1, "^予告[0-9]+$", false)
	waitFor(t, updates)()
	match := waitFor(t, updates)
	token := p.posters.forCue(p.allCues[0])
	a.changePoster(token, true)
	waitFor(t, updates)()
	match()
	stale()
	view.Frame()
	if !view.HasText("本文で非表示 2 件") || !view.HasText("NG非表示 1 件") || !view.HasText("コメント 4 件") ||
		a.posters.undo != token || len(p.cues) != 1 || p.cues[0].Body != "続き" {
		t.Fatalf("stale match or duplicate hidden count: %q", view.Texts())
	}
	a.changePoster(token, false)
	waitFor(t, updates)()
	if !slices.Equal(p.cues, p.allCues[1:3]) {
		t.Fatal("author undo resurrected text-filtered rows")
	}
	a.changeTextFilter(1, ".*", false)
	waitFor(t, updates)()
	lateMatch := waitFor(t, updates)
	a.setOffline(true)
	lateMatch()
	if p.cues != nil || p.allCues != nil || p.filtering != nil || p.bodies != nil {
		t.Fatal("offline mode change accepted old results")
	}
	a.replace(testStream(t), "demo.mp4", true)
	view.Frame()
	if len(a.current.cues) != len(demoCues()) {
		t.Fatal("filtered the sync demo")
	}
}

func TestTextFiltersAtCommentLimit(t *testing.T) {
	a := newApplication()
	defer a.close()
	updates := make(chan func(), 2)
	a.post = func(f func()) { updates <- f }
	patterns := make([]string, maxTextFilters)
	for i := range patterns {
		patterns[i] = fmt.Sprintf("^テスト%d$", i)
	}
	a.filters.rules = testFilters(t, patterns...)
	a.fetch = func(context.Context, string) (fetchedComments, error) {
		rows := make([]timedComment, nativeCommentLimit)
		for i := range rows {
			rows[i] = timedComment{Body: "テスト31", VposMs: int64(i)}
		}
		return fetchedComments{rows: rows}, nil
	}
	a.replace(testStream(t), "[sm9].mp4", false)
	view := ui.NewTester(a.draw, 800, 500)
	waitFor(t, updates)()
	p := a.current
	view.Advance(500 * time.Millisecond)
	view.Frame()
	if p.filtering == nil || p.stream.Position() != 500*time.Millisecond || !p.stream.Playing() {
		t.Fatal("waiting for a match blocked playback")
	}
	waitFor(t, updates)()
	view.Frame()
	if len(p.cues) != 0 || len(p.allCues) != nativeCommentLimit || !view.HasText("本文で非表示 15000 件") || hasMenuItem(t, view, "再取得") {
		t.Fatal("a fully filtered result was treated as empty or failed")
	}
}

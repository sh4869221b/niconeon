package main

import (
	"errors"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const posterRows = `{"body":"FIRST","vposMs":0,"commands":["ue","yellow","big"],"userId":"` + testAccount + `"},
{"body":"SECOND","vposMs":5000,"commands":["ue","yellow","big"],"userId":"` + testAccount + `"},
{"body":"OTHER","vposMs":10000,"commands":["ue","cyan","big","184"],"userId":"` + testAnonymous + `"},
{"body":"FIRST","vposMs":15000,"commands":["ue","yellow","big"]}`

func posterReply() string {
	return guestThreads(strings.Replace(mainThread, liveRow, posterRows, 1), ownerThread)
}

func TestPosterEditorAndPlayback(t *testing.T) {
	a := newApplication()
	defer a.close()
	updates := make(chan func(), 5)
	a.post = func(f func()) { updates <- f }
	a.fetch = syntheticGuestWithKey(testWatch, posterReply(), newPosterKey())
	a.posters.save = func([]posterToken) error { return nil }
	a.replace(testStream(t), "[sm9].mp4", false)
	p := a.current
	view := ui.NewTester(a.draw, 640, 400)
	view.SetScale(1.5)
	waitFor(t, updates)()
	view.Frame()
	p.stream.Pause()
	p.setRate(1.5)
	p.seek(0)
	view.Frame()
	if len(p.cues) != 4 || len(p.danmaku.Active) != 1 {
		t.Fatal("missing starting overlay")
	}
	full := slices.Clone(p.cues)
	chooseMenu(t, view, commentMenu)
	editor := commentView(t, a, view)
	for _, button := range []string{"コメント 1 の投稿者を登録", "登録済み一覧", "閉じる"} {
		if el, ok := editor.Access(button); !ok || el.Disabled || el.Offscreen || el.Bounds.X+el.Bounds.W > commentTestWidth ||
			el.Bounds.Y+el.Bounds.H > commentTestHeight || el.Bounds.W < 15 || el.Bounds.H < 15 {
			t.Errorf("inaccessible control %q: %+v", button, el)
		}
	}
	click(t, editor, "コメント 1 の投稿者を登録")
	commit := waitFor(t, updates)
	if !a.posters.writing || len(a.posters.entries) != 0 || len(p.cues) != 4 {
		t.Fatal("changed the display before successful publication")
	}
	commit()
	view.Frame()
	editor.Frame()
	if !editor.HasText("NGユーザーを登録しました。") || editor.HasText("SECOND") || !editor.HasText("NG非表示 2 件") || len(a.posters.entries) != 1 || a.posters.undo != p.posters.forCue(full[0]) ||
		!slices.Equal(p.cues, full[2:]) || !slices.Equal(p.allCues, full) || len(p.danmaku.Active) != 0 {
		t.Fatal("the edit did not filter exactly one poster on the paused picture")
	}
	if el, ok := editor.Access("コメント 4 の投稿者を登録"); !ok || !el.Disabled {
		t.Fatal("unidentified comment was eligible for registration")
	}
	click(t, editor, "閉じる")
	view.Frame()
	if !view.HasText("NG非表示 2 件") || p.stream.Position() != 0 || !p.stream.Paused() || p.stream.Rate() != 1.5 {
		t.Fatal("lost hidden count, pause, position or rate")
	}
	p.seek(5 * time.Second)
	view.Frame()
	if len(p.danmaku.Active) != 0 {
		t.Fatal("a second cue by the same poster survived a seek")
	}
	chooseMenu(t, view, commentMenu)
	editor = commentView(t, a, view)
	click(t, editor, "登録済み一覧")
	click(t, editor, "登録 1 を解除")
	waitFor(t, updates)()
	view.Frame()
	click(t, editor, "閉じる")
	view.Frame()
	if len(p.danmaku.Active) != 1 || p.danmaku.Active[0].Body != "SECOND" || !slices.Equal(p.cues, full) ||
		!p.stream.Paused() || p.stream.Rate() != 1.5 || p.stream.Position() != 5*time.Second ||
		len(a.posters.entries) != 0 || a.posters.undo != "" || len(updates) != 0 || a.cache.queue != nil {
		t.Fatal("unblocking did not immediately restore the paused frame in place")
	}
}

func TestPosterEditFailureAndLateDelivery(t *testing.T) {
	key := newPosterKey()
	token, _ := key.identify("sm9", testAccount, nil)
	a := newApplication()
	defer a.close()
	updates := make(chan func(), 5)
	a.post = func(f func()) { updates <- f }
	a.fetch = syntheticGuestWithKey(testWatch, posterReply(), key)
	a.posters.entries = []posterToken{token}
	a.posters.save = func([]posterToken) error { return errors.New("private path") }
	view := ui.NewTester(a.draw, 800, 500)
	chooseMenu(t, view, commentMenu)
	editor := commentView(t, a, view)
	click(t, editor, "登録済み一覧")
	click(t, editor, "登録 1 を解除")
	waitFor(t, updates)()
	view.Frame()
	editor.Frame()
	if !editor.HasText(posterSaveNotice) || !slices.Equal(a.posters.entries, []posterToken{token}) {
		t.Fatal("failed removal was not reported or changed the list")
	}
	click(t, editor, "閉じる")
	view.Frame()
	a.replace(testStream(t), "[sm9].mp4", false)
	view.Frame()
	reply := waitFor(t, updates)
	a.posters.save = func([]posterToken) error { return nil }
	a.changePoster(token, false)
	waitFor(t, updates)()
	reply()
	view.Frame()
	if len(a.current.cues) != 4 || len(a.posters.entries) != 0 {
		t.Fatal("late delivery used obsolete rules")
	}
	a.changePoster(token, true)
	saved := waitFor(t, updates)
	a.replace(testStream(t), "[sm9].mp4", false)
	view.Frame()
	waitFor(t, updates)()
	saved()
	view.Advance(500 * time.Millisecond)
	view.Frame()
	p := a.current
	if !p.stream.Playing() || p.stream.Position() != 500*time.Millisecond ||
		len(p.cues) != 2 || p.cues[0].Body != "OTHER" || len(p.danmaku.Active) != 0 {
		t.Fatal("completed edit applied to the old player or stopped the clock")
	}
	a.changePoster("", true)
	a.changePoster(token, true)
	if a.posters.writing {
		t.Fatal("saved an invalid or duplicate entry")
	}
}

func TestPosterPartialHiddenDoesNotFallback(t *testing.T) {
	a := newApplication()
	defer a.close()
	key := newPosterKey()
	token, _ := key.identify("sm9", testAccount, nil)
	a.posters.entries = []posterToken{token}
	updates := make(chan func(), 2)
	a.post = func(f func()) { updates <- f }
	partial := guestThreads(strings.Replace(mainThread, liveRow, strings.Split(posterRows, ",\n")[0], 1))
	a.fetch = syntheticGuestWithKey(testWatch, partial, key)
	a.cache.load = func(string) (commentSnapshot, error) {
		t.Error("read a stale snapshot for an all-hidden live result")
		return commentSnapshot{}, errInvalidCommentCache
	}
	a.cache.save = func(commentSnapshot, *commentWrites) error {
		t.Error("published a partial reply")
		return nil
	}
	a.replace(testStream(t), "[sm9].mp4", false)
	view := ui.NewTester(a.draw, 800, 500)
	waitFor(t, updates)()
	view.Frame()
	p := a.current
	if !view.HasText("コメント 1 件") || !view.HasText("NG非表示 1 件") || hasMenuItem(t, view, "再取得") ||
		len(p.cues) != 0 || len(p.allCues) != 1 || p.savedNotice != "" || a.cache.queue != nil {
		t.Fatal("treated filtered live data as a failure or authoritative zero")
	}
}

func TestPosterRowsSurviveFilterUndoAndHistory(t *testing.T) {
	rows := []timedComment{
		{Body: " ", poster: "skip"},
		{Body: "same", VposMs: 1000, Commands: []string{"ue"}, poster: "fixed"},
		{Body: "same", VposMs: 1000, poster: "moving"},
		{Body: "same", VposMs: 1000, poster: "other"},
	}
	p := playback{}
	for round := 0; round < 2; round++ {
		p.clearComments()
		p.allCues, p.bodies, p.posters = prepareComments(rows)
		p.textCues = p.allCues
		original := slices.Clone(p.allCues)
		for _, blocked := range [][]posterToken{nil, {"moving"}, nil} {
			p.filterPosters(blocked)
			d := &p.danmaku
			d.syncSource(p.cues)
			rev := d.Prewarm.Revision
			d.syncSource(p.cues)
			if &d.cues[0] != &p.cues[0] || d.Prewarm.Revision != rev || !slices.Equal(original, p.allCues) {
				t.Fatal("copied or mutated immutable input")
			}
			var got []posterToken
			for _, c := range d.cues {
				got = append(got, d.posters.forCue(c))
			}
			want := []posterToken{"moving", "other", "fixed"}
			if len(blocked) != 0 {
				want = want[1:]
			}
			if round == 1 {
				want = append([]posterToken{"history"}, want...)
			}
			if !slices.Equal(got, want) {
				t.Fatal(round, got, want)
			}
		}
		rows = append([]timedComment{{Body: "earlier", poster: "history"}}, rows...)
	}
}

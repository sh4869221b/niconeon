package main

import (
	"bytes"
	"context"
	"errors"
	"net/http"
	"os"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const emptyThreads = `{"meta":{"status":200},"data":{"threads":[{"id":"1","fork":"main","comments":[],"commentCount":0},{"id":"1","fork":"owner","comments":[]}]}}`

func syntheticGuest(watch, threads string) fetchComments {
	return syntheticGuestWithKey(watch, threads, posterKey{})
}

func syntheticGuestWithKey(watch, threads string, key posterKey) fetchComments {
	return (commentSource{key: key, transport: transportFunc(func(r *http.Request) (*http.Response, error) {
		if r.Header.Get("Cookie") != "" || r.Header.Get("Authorization") != "" {
			return nil, errors.New("unexpected credentials")
		}
		switch r.URL.Path {
		case "/api/watch/v3_guest/sm9":
			res := response(200, watch)
			res.Header.Set("Set-Cookie", "do-not-store=private; Path=/")
			return res, nil
		case "/v1/threads":
			return response(200, threads), nil
		}
		return response(404, ""), nil
	})}).fetch
}

func TestCommentCacheGuestAcceptance(t *testing.T) {
	store := commentCache(t.TempDir())
	started := time.Now().UTC()
	app := newApplication()
	defer app.close()
	updates := make(chan func(), 2)
	app.post = func(f func()) { updates <- f }
	app.fetch = syntheticGuest(testWatch, strings.Replace(testThreads, `"cyan"`, `"cyan","discard-me"`, 1))
	app.cache.load, app.cache.save = store.load, store.write
	app.replace(testStream(t), "個人名 [SM9].mp4", false)
	view := ui.NewTester(app.draw, 800, 500)
	reply := waitFor(t, updates)
	if app.cache.queue != nil {
		t.Fatal("saved before the UI accepted the response")
	}
	gotAt := time.Now().UTC()
	reply()
	view.Frame()
	if !view.HasText("コメント 3 件") || !app.current.stream.Playing() {
		t.Fatal("lost public comments or stopped video")
	}
	cues := app.current.cues
	app.close()
	waitFor(t, app.cache.done)
	got, err := store.load("sm9")
	if err != nil || got.fetchedAt.Before(started) || got.fetchedAt.After(gotAt) || !slices.Equal(cues, makeDanmakuCues(got.rows)) {
		t.Fatalf("saved wrong cues or used write time for fetch: %v", err)
	}
	path := cacheFile(store, "sm9")
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	for _, unexpected := range []string{"個人名", ".mp4", "cookie", "private", "threadKey", "synthetic", "userId", "ignored", "discard-me", "除外", "nicovideo.jp"} {
		if bytes.Contains(raw, []byte(unexpected)) {
			t.Fatal("saved more than the validated guest data")
		}
	}
	for name, threads := range map[string]string{
		"not JSON": "bad", "interrupted": testThreads[:len(testThreads)-2],
		"no threads":                `{"meta":{"status":200},"data":{"threads":[]}}`,
		"missing comments":          strings.Replace(emptyThreads, `,"comments":[]`, "", 1),
		"null thread":               strings.Replace(emptyThreads, `{"id":"1","fork":"owner","comments":[]}`, "null", 1),
		"reported comments missing": strings.Replace(emptyThreads, `"commentCount":0`, `"commentCount":1`, 1),
		"null comments":             strings.Replace(emptyThreads, `"comments":[]`, `"comments":null`, 1),
		"unknown thread":            strings.Replace(testThreads, `"id":"1"`, `"id":"2"`, 1),
		"duplicate thread":          strings.Replace(testThreads, `"owner"`, `"main"`, 1),
		"partial response":          strings.Replace(emptyThreads, `,{"id":"1","fork":"owner","comments":[]}`, "", 1),
		"duplicate body":            strings.Replace(testThreads, `"body":"早い"`, `"body":"x","BODY":"早い"`, 1),
		"partial status":            strings.Replace(testThreads, `"status":200`, `"status":206`, 1),
		"invalid UTF8":              strings.Replace(testThreads, "早い", "\xff", 1),
		"filtered":                  strings.Replace(emptyThreads, `"comments":[]`, `"comments":[{"vposMs":-1,"body":"ignored"}]`, 1),
	} {
		t.Run(name, func(t *testing.T) {
			a := newApplication()
			defer a.close()
			a.cache.load, a.cache.save = store.load, store.write
			a.fetch, a.post = syntheticGuest(testWatch, threads), app.post
			a.replace(testStream(t), "same [sm9].mp4", false)
			view := ui.NewTester(a.draw, 800, 500)
			waitFor(t, updates)()
			view.Frame()
			if a.cache.queue != nil || !a.current.stream.Playing() || !slices.Equal(a.current.cues, cues) ||
				!view.HasText("保存済みコメント 3 件") || !hasMenuItem(t, view, "再取得") {
				t.Fatalf("unusable response did not preserve and show the saved cues: %q", view.Texts())
			}
		})
	}
	if after, err := os.ReadFile(path); err != nil || !bytes.Equal(raw, after) {
		t.Fatal("lost original cache")
	}
	a := newApplication()
	a.cache.load, a.cache.save = store.load, store.write
	a.fetch, a.post = syntheticGuest(testWatch, emptyThreads), app.post
	a.replace(testStream(t), "same [sm9].mp4", false)
	view = ui.NewTester(a.draw, 800, 500)
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("表示できるコメントはありません") || len(a.current.cues) != 0 || a.current.savedNotice != "" {
		t.Fatal("a successful zero revived previous comments")
	}
	a.close()
	waitFor(t, a.cache.done)
	if empty, err := store.load("sm9"); err != nil || empty.rows == nil || len(empty.rows) != 0 || !empty.fetchedAt.After(got.fetchedAt) {
		t.Fatalf("legitimate empty response: %v", err)
	}
}

const (
	liveRow     = `{"vposMs":0,"body":"LIVE","commands":["ue","yellow","big"],"userId":"ignored"}`
	mainThread  = `{"id":"1","fork":"main","comments":[` + liveRow + `]}`
	ownerThread = `{"id":"1","fork":"owner","comments":[]}`
)

func guestThreads(threads ...string) string {
	return `{"meta":{"status":200},"data":{"threads":[` + strings.Join(threads, ",") + `]}}`
}

func TestCommentCachePartialLiveDisplay(t *testing.T) {
	store := commentCache(t.TempDir())
	previous := fixtureSnapshot("sm9", 0, "saved")
	if err := store.save(previous); err != nil {
		t.Fatal(err)
	}
	refresh := func(t *testing.T, threads string, wantSave bool) {
		t.Helper()
		a := newApplication()
		defer a.close()
		updates := make(chan func(), 2)
		a.post = func(update func()) { updates <- update }
		a.cache.load = func(string) (commentSnapshot, error) {
			t.Error("consulted the cache despite a usable live reply")
			return previous, nil
		}
		a.cache.save = store.write
		a.fetch = syntheticGuest(testWatch, threads)
		a.replace(testStream(t), "[sm9].mp4", false)
		view := ui.NewTester(a.draw, 800, 500)
		waitFor(t, updates)()
		view.Frame()
		p := a.current
		if !p.stream.Playing() || !view.HasText("コメント 1 件") || p.savedNotice != "" || len(p.cues) != 1 || p.cues[0].Body != "LIVE" {
			t.Fatalf("lost usable live comment or showed bad data: %s", p.notice)
		}
		if (a.cache.queue != nil) != wantSave {
			t.Fatal("unexpected save decision")
		}
		a.close()
		if wantSave {
			waitFor(t, a.cache.done)
		}
		got, err := store.load("sm9")
		if err != nil || len(got.rows) != 1 {
			t.Fatalf("could not reopen previous or refreshed file: %v", err)
		}
		if wantSave {
			if !got.fetchedAt.After(previous.fetchedAt) || got.rows[0].Body != "LIVE" {
				t.Fatal("complete reply failed to refresh the snapshot")
			}
		} else if !got.fetchedAt.Equal(previous.fetchedAt) || got.rows[0].Body != "saved" {
			t.Fatal("partial live reply changed the saved snapshot")
		}
	}
	for name, threads := range map[string]string{
		"omitted owner":       guestThreads(mainThread),
		"missing comments":    guestThreads(mainThread, `{"id":"1","fork":"owner"}`),
		"missing fork":        guestThreads(mainThread, `{"id":"1","comments":[`+liveRow+`]}`),
		"missing id":          guestThreads(mainThread, `{"fork":"owner","comments":[`+liveRow+`]}`),
		"legacy threads":      guestThreads(`{"comments":[` + liveRow + `]}`),
		"contradictory count": guestThreads(mainThread, `{"id":"1","fork":"owner","comments":[],"commentCount":1}`),
		"null thread":         guestThreads(mainThread, "null"),
	} {
		t.Run(name, func(t *testing.T) { refresh(t, threads, false) })
	}
	for name, row := range map[string]string{
		"missing time": `{"body":"no time"}`, "null time": `{"vposMs":null,"body":"no time"}`,
		"missing body": `{"vposMs":23}`, "null body": `{"vposMs":23,"body":null}`, "null row": "null",
	} {
		// Keep a good row in the same fork as the malformed one.
		threads := guestThreads(strings.Replace(mainThread, liveRow, row+","+liveRow, 1), ownerThread)
		t.Run(name, func(t *testing.T) { refresh(t, threads, false) })
	}
	t.Run("complete", func(t *testing.T) { refresh(t, guestThreads(mainThread, ownerThread), true) })
}

func TestCommentCacheStaleDeliveryAndShutdown(t *testing.T) {
	app := newApplication()
	defer app.close()
	updates := make(chan func(), 4)
	app.post = func(f func()) { updates <- f }
	started, unblock := make(chan struct{}), make(chan struct{})
	defer close(unblock)
	var saved []string
	app.cache.save = func(s commentSnapshot, session *commentWrites) error {
		if len(saved) == 0 {
			close(started)
			<-unblock
		}
		saved = append(saved, s.id+" "+s.rows[0].Body)
		return nil
	}
	fetch := func(result string) fetchComments {
		return func(context.Context, string) (fetchedComments, error) {
			return fetchedComments{rows: []timedComment{{Body: result}}, cacheable: true}, nil
		}
	}
	app.fetch = fetch("old")
	app.replace(testStream(t), "old [sm9].mp4", false)
	view := ui.NewTester(app.draw, 800, 500)
	oldFile := waitFor(t, updates)
	app.replace(testStream(t), "demo [sm10].mp4", true)
	view.Frame()
	oldFile()
	if app.cache.queue != nil || len(updates) != 0 {
		t.Fatal("saved a demo or stale video")
	}
	app.replace(testStream(t), "local.mp4", false)
	p := app.current
	p.request("SM9", app)
	oldRequest := waitFor(t, updates)
	app.fetch = fetch("new")
	p.request("sm9", app)
	waitFor(t, updates)()
	oldRequest()
	waitFor(t, started)
	p.request(" NM2 ", app)
	waitFor(t, updates)()
	p.request("so3", app)
	afterClose := waitFor(t, updates)
	app.close()
	afterClose()
	app.cache.wait(time.Millisecond)
	select {
	case <-app.cache.done:
		t.Fatal("blocked save did not respect deadline")
	default:
	}
	unblock <- struct{}{}
	waitFor(t, app.cache.done)
	if !slices.Equal(saved, []string{"sm9 new", "nm2 new"}) {
		t.Fatalf("wrong accepted saves: %v", saved)
	}
}

func TestCommentCacheFailureDoesNotChangePlayback(t *testing.T) {
	app := newApplication()
	defer app.close()
	updates := make(chan func(), 2)
	app.post = func(f func()) { updates <- f }
	app.fetch = syntheticGuest(testWatch, testThreads)
	app.cache.save = func(commentSnapshot, *commentWrites) error { return errors.New("private/path") }
	app.replace(testStream(t), "[sm9].mp4", false)
	view := ui.NewTester(app.draw, 800, 500)
	waitFor(t, updates)()
	failed := waitFor(t, updates)
	p := app.current
	p.request("sm9", app)
	waitFor(t, updates)()
	failed()
	if p.notice != "コメント 3 件" {
		t.Fatal("old save failure replaced a newer status")
	}
	waitFor(t, updates)()
	view.Frame()
	if !p.stream.Playing() || len(p.cues) != 3 || p.notice != "コメント 3 件"+cacheSaveNotice {
		t.Fatal("save failure affected video, hid comments or leaked an error path")
	}
	app.close()
	waitFor(t, app.cache.done)
}

func TestCommentCacheReplyDuringClose(t *testing.T) {
	a := newApplication()
	updates := make(chan func(), 1)
	a.post = func(update func()) { updates <- update }
	a.fetch = syntheticGuest(testWatch, testThreads)
	a.cache.save = func(commentSnapshot, *commentWrites) error { return nil }
	a.current = &playback{}
	a.current.request("sm9", a)
	reply := waitFor(t, updates)
	// Model delivery from a nested event loop in discardCandidate,
	// while a.close has marked the window closed but p.pending is live.
	a.closed = true
	reply()
	if a.cache.queue != nil || a.current.pending == nil || len(a.current.cues) != 0 {
		t.Error("accepted a reply after shutdown began")
	}
	a.closed = false
	a.close()
}

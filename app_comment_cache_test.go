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

	"github.com/egoist/mygo/ui"
)

const emptyThreads = `{"meta":{"status":200},"data":{"threads":[{"id":"1","fork":"main","comments":[],"commentCount":0},{"id":"1","fork":"owner","comments":[]}]}}`

func syntheticGuest(watch, threads string) fetchComments {
	return (commentSource{transportFunc(func(r *http.Request) (*http.Response, error) {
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
	app.cache.save = store.save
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
		"missing fork":              strings.Replace(testThreads, `,"fork":"main"`, "", 1),
		"duplicate thread":          strings.Replace(testThreads, `"owner"`, `"main"`, 1),
		"partial response":          strings.Replace(emptyThreads, `,{"id":"1","fork":"owner","comments":[]}`, "", 1),
		"duplicate body":            strings.Replace(testThreads, `"body":"早い"`, `"body":"x","BODY":"早い"`, 1),
		"missing time":              strings.Replace(testThreads, `"vposMs":500,`, "", 1),
		"null time":                 strings.Replace(testThreads, `"vposMs":500`, `"vposMs":null`, 1),
		"partial status":            strings.Replace(testThreads, `"status":200`, `"status":206`, 1),
		"invalid UTF8":              strings.Replace(testThreads, "早い", "\xff", 1),
		"filtered":                  strings.Replace(emptyThreads, `"comments":[]`, `"comments":[{"vposMs":-1,"body":"ignored"}]`, 1),
	} {
		t.Run(name, func(t *testing.T) {
			a := newApplication()
			defer a.close()
			a.cache.save = store.save
			a.fetch, a.post = syntheticGuest(testWatch, threads), app.post
			a.replace(testStream(t), "same [sm9].mp4", false)
			ui.NewTester(a.draw, 800, 500)
			waitFor(t, updates)()
			if a.cache.queue != nil || !a.current.stream.Playing() || len(a.current.cues) != 0 {
				t.Fatal("unusable response scheduled a save, interrupted playback or caused a fallback")
			}
		})
	}
	if after, err := os.ReadFile(path); err != nil || !bytes.Equal(raw, after) {
		t.Fatal("lost original cache")
	}
	a := newApplication()
	a.cache.save = store.save
	a.fetch, a.post = syntheticGuest(testWatch, emptyThreads), app.post
	a.replace(testStream(t), "same [sm9].mp4", false)
	ui.NewTester(a.draw, 800, 500)
	waitFor(t, updates)()
	a.close()
	waitFor(t, a.cache.done)
	if empty, err := store.load("sm9"); err != nil || empty.rows == nil || len(empty.rows) != 0 || !empty.fetchedAt.After(got.fetchedAt) {
		t.Fatalf("legitimate empty response: %v", err)
	}
}

func TestCommentCacheStaleDeliveryAndShutdown(t *testing.T) {
	app := newApplication()
	defer app.close()
	updates := make(chan func(), 4)
	app.post = func(f func()) { updates <- f }
	started, unblock := make(chan struct{}), make(chan struct{})
	defer close(unblock)
	var saved []string
	app.cache.save = func(s commentSnapshot) error {
		if len(saved) == 0 {
			close(started)
			<-unblock
		}
		saved = append(saved, s.id+" "+s.rows[0].Body)
		return nil
	}
	fetch := func(result string) fetchComments {
		return func(context.Context, string) ([]timedComment, error) {
			return []timedComment{{Body: result}}, nil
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
	app.cache.save = func(commentSnapshot) error { return errors.New("private/path") }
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
	a.cache.save = func(commentSnapshot) error { return nil }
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

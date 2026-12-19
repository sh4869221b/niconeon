package main

import (
	"context"
	"errors"
	"net/http"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func fallbackPlayer(t *testing.T, store commentCache) (*application, <-chan func()) {
	t.Helper()
	a := newApplication()
	t.Cleanup(a.close)
	updates := make(chan func(), 4)
	a.post = func(update func()) { updates <- update }
	a.fetch = (commentSource{transport: transportFunc(func(*http.Request) (*http.Response, error) {
		return nil, errors.New("synthetic transport failure")
	})}).fetch
	a.cache.load, a.cache.save = store.load, store.write
	return a, updates
}

func TestCommentFallbackByVideoID(t *testing.T) {
	store := commentCache(t.TempDir())
	for _, id := range []string{"sm9", "nm9"} {
		if err := store.save(fixtureSnapshot(id, 0, id)); err != nil {
			t.Fatal(err)
		}
	}
	other, err := os.ReadFile(cacheFile(store, "nm9"))
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(cacheFile(store, "sm10"), other, 0600); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(cacheFile(store, "sm11"), []byte("{"), 0600); err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct {
		name, id, notice, cue string
	}{
		{"valid", "sm9", "保存済みコメント 1 件", "sm9"},
		{"same number, other prefix", "nm9", "保存済みコメント 1 件", "nm9"},
		{"absent", "so9", "", ""},
		{"renamed", "sm10", "保存分を使えません", ""},
		{"corrupt", "sm11", "保存分を使えません", ""},
	} {
		t.Run(tc.name, func(t *testing.T) {
			a, updates := fallbackPlayer(t, store)
			a.replace(testStream(t), "["+tc.id+"].mp4", false)
			view := ui.NewTester(a.draw, 640, 400)
			reply := waitFor(t, updates)
			view.Advance(500 * time.Millisecond)
			reply()
			view.Frame()
			view.Advance(time.Second)
			view.Frame()
			p := a.current
			if !p.stream.Playing() || p.stream.Position() != 1500*time.Millisecond || a.cache.queue != nil ||
				!view.HasText("ニコニコと通信できませんでした") || !hasMenuItem(t, view, "再取得") {
				t.Fatalf("unexpected playback or save after network failure: %q, %v", view.Texts(), p.stream.Position())
			}
			if p.savedNotice != tc.notice || tc.notice != "" && !view.HasText(tc.notice) {
				t.Fatalf("saved comment status: want %q, got %q", tc.notice, view.Texts())
			}
			if tc.cue != "" {
				if len(p.danmaku.Active) != 1 || p.danmaku.Active[0].Body != tc.cue {
					t.Fatalf("wrong saved source or cue: %q, %+v", view.Texts(), p.danmaku.Active)
				}
			} else if len(p.cues) != 0 || len(p.danmaku.Active) != 0 {
				t.Fatal("displayed an invalid or unrelated cache")
			}
		})
	}
}

func TestCommentFallbackNoticesOnRetry(t *testing.T) {
	store := commentCache(t.TempDir())
	a, updates := fallbackPlayer(t, store)
	a.settings.notice = settingsSaveNotice
	a.fetch = func(context.Context, string) (fetchedComments, error) {
		return fetchedComments{}, context.DeadlineExceeded
	}
	a.cache.load = func(string) (commentSnapshot, error) { return commentSnapshot{}, os.ErrPermission }
	a.replace(testStream(t), "[sm9].mp4", false)
	view := ui.NewTester(a.draw, 640, 400)
	waitFor(t, updates)()
	view.Frame()
	const timeout = "コメント取得がタイムアウトしました"
	if !view.HasText(timeout) || !view.HasText("保存分を使えません") || !view.HasText(settingsSaveNotice) {
		t.Fatalf("missing failure: %q", view.Texts())
	}
	a.fetch = syntheticGuest(testWatch, guestThreads(mainThread))
	chooseMenu(t, view, "再取得")
	waitFor(t, updates)()
	view.Frame()
	if view.HasText(timeout) || view.HasText("保存分を使えません") || !view.HasText("コメント 1 件") ||
		!view.HasText(settingsSaveNotice) || !a.current.stream.Playing() {
		t.Fatalf("retry must clear only comment failures: %q", view.Texts())
	}
}

func TestCommentFallbackEligibility(t *testing.T) {
	store := commentCache(t.TempDir())
	if err := store.save(fixtureSnapshot("sm9", 0, "saved")); err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct {
		name  string
		fetch fetchComments
		hit   bool
	}{
		{"timeout", func(context.Context, string) (fetchedComments, error) {
			return fetchedComments{}, context.DeadlineExceeded
		}, true},
		{"other video in watch", syntheticGuest(strings.Replace(testWatch, "sm9", "nm9", 1), testThreads), true},
		{"canceled transport", (commentSource{transport: transportFunc(func(*http.Request) (*http.Response, error) {
			return nil, context.Canceled
		})}).fetch, false},
		{"invalid request", func(context.Context, string) (fetchedComments, error) {
			return fetchedComments{}, errInvalidID
		}, false},
	} {
		t.Run(tc.name, func(t *testing.T) {
			a, updates := fallbackPlayer(t, store)
			a.fetch = tc.fetch
			a.cache.load = func(id string) (commentSnapshot, error) {
				if !tc.hit || id != "sm9" {
					t.Errorf("unexpected lookup for %q", id)
				}
				return store.load(id)
			}
			a.replace(testStream(t), "[sm9].mp4", false)
			view := ui.NewTester(a.draw, 800, 500)
			waitFor(t, updates)()
			view.Frame()
			p := a.current
			if !p.stream.Playing() || a.cache.queue != nil || view.HasText("保存済みコメント 1 件") != tc.hit ||
				(tc.hit && (len(p.cues) != 1 || p.cues[0].Body != "saved")) || (!tc.hit && len(p.cues) != 0) {
				t.Fatalf("unexpected source or cues: %q, %+v", view.Texts(), p.cues)
			}
		})
	}
}

func TestCommentFallbackRetryDuringEmptySave(t *testing.T) {
	store := commentCache(t.TempDir())
	if err := store.save(fixtureSnapshot("sm9", 0, "old")); err != nil {
		t.Fatal(err)
	}
	a, updates := fallbackPlayer(t, store)
	fail := a.fetch
	started, release := make(chan struct{}), make(chan struct{})
	defer close(release)
	a.cache.save = func(s commentSnapshot, session *commentWrites) error {
		close(started)
		<-release
		return store.write(s, session)
	}
	a.replace(testStream(t), "[sm9].mp4", false)
	view := ui.NewTester(a.draw, 800, 500)
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("保存済みコメント 1 件") || a.cache.queue != nil {
		t.Fatal("expected a read-only fallback")
	}
	a.fetch = syntheticGuest(testWatch, emptyThreads)
	chooseMenu(t, view, "再取得")
	waitFor(t, updates)()
	view.Frame()
	waitFor(t, started)
	if !view.HasText("表示できるコメントはありません") || a.current.savedNotice != "" || len(a.current.cues) != 0 {
		t.Fatal("retry did not respect an authoritative empty response")
	}
	// A different video must not wait for the blocked sm9 write.
	a.fetch = fail
	a.current.request("nm9", a)
	waitFor(t, updates)()
	if a.current.savedNotice != "" || a.current.id != "nm9" {
		t.Fatal("an unrelated save affected the next ID")
	}
	failed := make(chan struct{})
	a.fetch = func(ctx context.Context, id string) (fetchedComments, error) {
		defer close(failed)
		return fail(ctx, id)
	}
	a.current.request("sm9", a)
	waitFor(t, failed)
	view.Advance(time.Second)
	view.Frame()
	if !a.current.stream.Playing() || a.current.stream.Position() != time.Second {
		t.Fatal("slow cache publication stalled the video")
	}
	release <- struct{}{}
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("保存済みコメント 0 件") || len(a.current.cues) != 0 || a.current.saving != nil {
		t.Fatalf("revived obsolete comments or re-saved the fallback: %q", view.Texts())
	}
	a.close()
	waitFor(t, a.cache.done)
}

func TestCommentFallbackLateResults(t *testing.T) {
	store := commentCache(t.TempDir())
	if err := store.save(fixtureSnapshot("sm9", 0, "old")); err != nil {
		t.Fatal(err)
	}
	a, updates := fallbackPlayer(t, store)
	fail := a.fetch
	started, release := make(chan struct{}), make(chan struct{})
	defer close(release)
	a.cache.load = func(id string) (commentSnapshot, error) {
		close(started)
		<-release
		return store.load(id)
	}
	a.replace(testStream(t), "[sm9].mp4", false)
	view := ui.NewTester(a.draw, 800, 500)
	waitFor(t, started)
	view.Advance(time.Second)
	view.Frame()
	if a.current.stream.Position() != time.Second {
		t.Fatal("slow cache read stalled the video")
	}
	// A newer request for the very same ID wins, even if it is partial.
	a.fetch = syntheticGuest(testWatch, guestThreads(mainThread))
	a.cache.load = store.load
	chooseMenu(t, view, "動画IDを指定")
	click(t, view, "コメント取得")
	waitFor(t, updates)()
	release <- struct{}{}
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("コメント 1 件") || a.current.savedNotice != "" || len(a.current.danmaku.Active) != 1 ||
		a.current.danmaku.Active[0].Body != "LIVE" || a.cache.queue != nil {
		t.Fatal("a late cache hit replaced a newer live result")
	}
	a.fetch = fail
	a.current.request("sm9", a)
	stale := waitFor(t, updates)
	a.replace(testStream(t), "new.mp4", false)
	view.Frame()
	stale()
	view.Frame()
	if !a.current.stream.Playing() || a.current.savedNotice != "" || len(a.current.cues) != 0 || !view.HasText("ID なし・ローカル再生") {
		t.Fatal("a queued fallback crossed a video switch")
	}
	requested := make(chan struct{})
	a.fetch = func(ctx context.Context, id string) (fetchedComments, error) {
		close(requested)
		<-ctx.Done()
		return fetchedComments{}, errStreamRead
	}
	a.cache.load = func(string) (commentSnapshot, error) {
		t.Error("a superseded request read the cache")
		return commentSnapshot{}, os.ErrNotExist
	}
	a.current.request("sm9", a)
	waitFor(t, requested)
	a.replace(testStream(t), "last.mp4", false)
	waitFor(t, updates)()
	view.Frame()
	if !a.current.stream.Playing() || a.current.id != "" || len(a.current.cues) != 0 || a.cache.queue != nil {
		t.Fatal("canceled fetch affected the next video")
	}
}

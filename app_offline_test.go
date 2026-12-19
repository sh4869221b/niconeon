package main

import (
	"context"
	"errors"
	"os"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const offlineControl = "オフラインモード"

func TestOfflineCacheOnly(t *testing.T) {
	store := commentCache(t.TempDir())
	for _, id := range []string{"sm9", "nm9", "so9"} {
		s := fixtureSnapshot(id, 0, id)
		if id == "so9" {
			s.rows = []timedComment{}
		}
		if err := store.save(s); err != nil {
			t.Fatal(err)
		}
	}
	other, err := os.ReadFile(cacheFile(store, "nm9"))
	if err != nil {
		t.Fatal(err)
	}
	for id, data := range map[string][]byte{"sm11": []byte("{"), "sm12": other} {
		if err := os.WriteFile(cacheFile(store, id), data, 0600); err != nil {
			t.Fatal(err)
		}
	}
	a, updates := fallbackPlayer(t, store)
	a.fetch = func(_ context.Context, id string) (fetchedComments, error) {
		t.Errorf("offline request for %s", id)
		return fetchedComments{}, errors.New("unexpected network")
	}
	view := ui.NewTester(a.draw, 640, 400)
	chooseMenu(t, view, offlineControl)
	if !a.settings.values.Offline || !view.HasText("オフライン：通信せず、同名の .comments.json や保存分を使います。") {
		t.Fatalf("cannot select offline before opening media: %q", view.Texts())
	}
	check := func(id, cue, notice string) {
		t.Helper()
		waitFor(t, updates)()
		view.Frame()
		p := a.current
		view.Key(ui.Shift, ui.KeyF10)
		box, ok := view.Access(offlineControl)
		if !ok || !box.Checked || box.Offscreen || box.Bounds.Y+box.Bounds.H > 400 ||
			!p.stream.Playing() || p.id != id || p.pending != nil ||
			!view.HasText(notice) || !view.HasText("再読み込み") || view.HasText("再取得") || a.cache.queue != nil {
			t.Fatalf("unexpected offline result for %s: %q", id, view.Texts())
		}
		view.Key(0, ui.KeyEscape)
		if cue == "" {
			if len(p.cues) != 0 || len(p.danmaku.Active) != 0 {
				t.Fatal("stale or invalid cue")
			}
		} else if len(p.danmaku.Active) != 1 || p.danmaku.Active[0].Body != cue || p.notice != "オフライン" {
			t.Fatalf("expected only %q, got %+v", cue, p.danmaku.Active)
		}
	}
	a.replace(testStream(t), "試験 [SM9].mp4", false)
	view.Frame()
	check("sm9", "sm9", "保存済みコメント 1 件")
	if err := store.save(fixtureSnapshot("sm9", 1, "changed")); err != nil {
		t.Fatal(err)
	}
	chooseMenu(t, view, "再読み込み")
	check("sm9", "changed", "保存済みコメント 1 件")
	chooseMenu(t, view, "動画IDを指定")
	click(t, view, "動画ID")
	view.Key(ui.Ctrl, ui.KeyA)
	view.Type("NM9")
	view.Key(0, ui.KeyEnter)
	check("nm9", "nm9", "保存済みコメント 1 件")
	a.replace(testStream(t), "local.mp4", false)
	view.Frame()
	chooseMenu(t, view, "動画IDを指定")
	view.Type("bad")
	click(t, view, "保存分を表示")
	if !view.HasText(errInvalidID.Error()) || a.current.pending != nil || len(updates) != 0 {
		t.Fatal("invalid manual ID started a lookup")
	}
	click(t, view, "動画ID")
	view.Key(ui.Ctrl, ui.KeyA)
	view.Type("so9")
	click(t, view, "保存分を表示")
	check("so9", "", "保存済みコメント 0 件")
	for id, notice := range map[string]string{
		"sm10": "オフライン・動画のみ（保存分なし）",
		"sm11": "オフライン・動画のみ（保存分を使えません）",
		"sm12": "オフライン・動画のみ（保存分を使えません）",
	} {
		a.replace(testStream(t), "["+id+"].mp4", false)
		view.Frame()
		check(id, "", notice)
	}
	a.replace(testStream(t), "[sm9].mp4", true)
	view.Frame()
	chooseMenu(t, view, offlineControl)
	if len(a.current.cues) != 12 || a.current.pending != nil || !view.HasText("同期デモ（合成コメント・通信なし）") {
		t.Fatal("toggle changed the local demo")
	}
}

func TestOfflineToggleRejectsStaleResults(t *testing.T) {
	store := commentCache(t.TempDir())
	if err := store.save(fixtureSnapshot("sm9", 0, "SAVED")); err != nil {
		t.Fatal(err)
	}
	a, updates := fallbackPlayer(t, store)
	fail := a.fetch
	a.fetch = syntheticGuest(testWatch, guestThreads(mainThread, ownerThread))
	s := testStream(t)
	a.replace(s, "[sm9].mp4", false)
	p := a.current
	view := ui.NewTester(a.draw, 800, 500)
	online := waitFor(t, updates) // valid, cacheable response waiting for the UI
	click(t, view, "再生速度")
	click(t, view, "1.5×")
	view.Advance(time.Second)
	keyboardMenu(t, view, offlineControl, ui.KeySpace) // must not also pause the film
	offline := waitFor(t, updates)
	offline()
	online()
	view.Frame()
	if a.current != p || p.stream != s || !s.Playing() || s.Position() != 1500*time.Millisecond || s.Rate() != 1.5 ||
		!p.visible || a.cache.queue != nil || len(p.danmaku.Active) != 1 || p.danmaku.Active[0].Body != "SAVED" {
		t.Fatalf("toggling while playing changed the clock, overlay or cache: %q, %v", view.Texts(), s.Position())
	}
	click(t, view, "一時停止")
	chooseMenu(t, view, "再読み込み")
	staleRead := waitFor(t, updates)
	click(t, view, "弾幕")
	chooseMenu(t, view, "動画IDを指定")
	click(t, view, "動画ID")
	view.Key(ui.Ctrl, ui.KeyA)
	view.Type("nm42")
	click(t, view, offlineControl)
	staleRead()
	view.Frame()
	if p.visible || !a.settings.values.DanmakuHidden || p.pending != nil || !p.autoFetch || len(p.cues) != 0 ||
		p.savedNotice != "" || !p.editing || p.draft != "nm42" || p.id != "sm9" {
		t.Fatal("stale read, premature online request or lost edit while hidden")
	}
	view.Key(0, ui.KeyEscape)
	// Going online uses the selected ID, never an unsubmitted draft. The
	// existing online-first failure fallback still applies.
	a.fetch = fail
	click(t, view, "弾幕")
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("ニコニコと通信できませんでした") || !view.HasText("保存済みコメント 1 件") ||
		!s.Paused() || s.Position() != 1500*time.Millisecond || s.Rate() != 1.5 || p.stream != s {
		t.Fatalf("lost online fallback or paused state: %q", view.Texts())
	}
	a.fetch = syntheticGuest(testWatch, guestThreads(mainThread))
	chooseMenu(t, view, offlineControl)
	staleRead = waitFor(t, updates)
	chooseMenu(t, view, offlineControl)
	waitFor(t, updates)()
	staleRead()
	online() // same mode and ID as the original queued result
	view.Frame()
	if a.cache.queue != nil || p.savedNotice != "" || len(p.cues) != 1 || p.cues[0].Body != "LIVE" ||
		!s.Paused() || s.Position() != 1500*time.Millisecond || p.stream != s {
		t.Fatal("a stale result won after a round trip or the video was reopened")
	}
}

func TestOfflineCancelsFetch(t *testing.T) {
	a, updates := fallbackPlayer(t, commentCache(t.TempDir()))
	started, canceled := make(chan struct{}), make(chan struct{})
	a.fetch = func(ctx context.Context, id string) (fetchedComments, error) {
		close(started)
		<-ctx.Done()
		close(canceled)
		return fetchedComments{rows: []timedComment{{Body: "late"}}, cacheable: true}, nil
	}
	a.replace(testStream(t), "[sm9].mp4", false)
	view := ui.NewTester(a.draw, 800, 500)
	waitFor(t, started)
	chooseMenu(t, view, offlineControl)
	waitFor(t, canceled)
	waitFor(t, updates)()
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("オフライン・動画のみ（保存分なし）") || len(a.current.cues) != 0 || a.cache.queue != nil {
		t.Fatalf("accepted canceled response: %q", view.Texts())
	}
}

func TestOfflineRetiresPendingSaves(t *testing.T) {
	store := commentCache(t.TempDir())
	if err := store.save(fixtureSnapshot("sm9", 0, "saved")); err != nil {
		t.Fatal(err)
	}
	a, updates := fallbackPlayer(t, store)
	started, release := make(chan struct{}), make(chan struct{}, 1)
	defer close(release)
	var writes int
	a.cache.save = func(s commentSnapshot, session *commentWrites) error {
		writes++
		if writes == 1 {
			close(started)
			<-release
		}
		return store.write(s, session)
	}
	a.fetch = func(_ context.Context, id string) (fetchedComments, error) {
		return fetchedComments{rows: []timedComment{{Body: id}}, cacheable: true}, nil
	}
	a.replace(testStream(t), "[sm9].mp4", false)
	view := ui.NewTester(a.draw, 800, 500)
	waitFor(t, updates)()
	waitFor(t, started)
	a.current.request("nm9", a)
	waitFor(t, updates)() // queued behind sm9
	view.Frame()
	chooseMenu(t, view, offlineControl)
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("オフライン・動画のみ（保存分なし）") || a.current.saving != nil {
		t.Fatal("offline lookup waited for or adopted the queued write")
	}
	a.current.request("sm9", a)
	waitFor(t, updates)()
	if len(a.current.cues) != 1 || a.current.cues[0].Body != "saved" {
		t.Fatal("offline lookup used the pending write")
	}
	a.current.request("so9", a)
	waitFor(t, updates)()
	view.Frame()
	chooseMenu(t, view, offlineControl)
	waitFor(t, updates)() // new session, allowed to save
	release <- struct{}{}
	a.close()
	waitFor(t, a.cache.done)
	if writes != 2 || len(updates) != 0 {
		t.Fatalf("unexpected write or stale failure notice: %d writes, %d notices", writes, len(updates))
	}
	if s, err := store.load("sm9"); err != nil || len(s.rows) != 1 || s.rows[0].Body != "saved" {
		t.Fatal("in-progress save replaced the last published file")
	}
	if _, err := store.load("nm9"); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("queued save crossed the offline toggle")
	}
	if s, err := store.load("so9"); err != nil || len(s.rows) != 1 || s.rows[0].Body != "so9" {
		t.Fatal("fresh online save was discarded")
	}
}

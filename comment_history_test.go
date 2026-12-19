package main

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const (
	historyFirst = `{"id":"private-first","postedAt":"2022-01-03T01:02:03.456+09:00","body":"SAME","vposMs":2000,"commands":["ue","big","yellow","discard"]}`
	historyNext  = `{"id":"private-next","postedAt":"2023-03-04T00:00:00Z","body":"SECOND","vposMs":1000,"commands":["shita","cyan"]}`
)

func historyReply(main, owner string) string {
	return guestThreads(`{"comments":[`+main+`],"fork":"main","id":"1"}`, `{"id":"1","fork":"owner","comments":[`+owner+`]}`)
}

func testHistoryStore(t *testing.T) historyStore {
	return historyStore{base: commentCache(t.TempDir()), access: cacheAccess{key: newPosterKey()}, current: func() bool { return true }}
}

func historyBytes(t *testing.T, s historyStore) []byte {
	t.Helper()
	b, err := os.ReadFile(filepath.Join(string(s.base), appName, "comments", "sm9.history.json"))
	if err != nil {
		t.Fatal(err)
	}
	return b
}

func TestHistoryMergeAndIsolation(t *testing.T) {
	s := testHistoryStore(t)
	key := s.access.key
	fetch := syntheticGuestWithKey(testWatch, historyReply(historyFirst+","+historyFirst, historyFirst), key)
	first, err := fetch(t.Context(), "sm9")
	if err != nil || !first.cacheable || len(first.rows) != 3 {
		t.Fatal("ordinary duplicates must still display")
	}
	// The ordinary file keeps all three rows, its old format and no history metadata.
	if err := s.base.save(commentSnapshot{"sm9", time.Now().UTC(), first.rows}); err != nil {
		t.Fatal(err)
	}
	ordinary, err := os.ReadFile(cacheFile(s.base, "sm9"))
	if err != nil || bytes.Contains(ordinary, []byte("origin")) || !bytes.Contains(ordinary, []byte(`"version":1`)) {
		t.Fatal("ordinary cache changed")
	}
	seed := historySeed(first.rows)
	got, n, err := s.lookup(t.Context(), "sm9", seed, nil, &commentWrites{})
	if err != nil || n != 2 || len(got) != 2 || got[0].origin.Key == got[1].origin.Key {
		t.Fatalf("thread/fork dedup: %d %v", n, err)
	}
	if !got[0].origin.PostedAt.Equal(time.Date(2022, 1, 2, 16, 2, 3, 456000000, time.UTC)) {
		t.Fatal("lost posting time")
	}
	second := syntheticGuestWithKey(testWatch, historyReply(historyFirst+","+historyNext, ""), key)
	rows, n, err := s.lookup(t.Context(), "sm9", nil, second, &commentWrites{})
	if err != nil || n != 1 || len(rows) != 3 || rows[0].Body != "SECOND" || rows[2].VposMs != 2000 || !slices.Equal(makeDanmakuCues(rows[1:]), makeDanmakuCues(got)) {
		t.Fatalf("wrong increment or style: %v", err)
	}
	raw := historyBytes(t, s)
	for _, word := range []string{"private-", "threadKey", "synthetic", "discard", "userId"} {
		if bytes.Contains(raw, []byte(word)) {
			t.Fatalf("unexpected history data %q", word)
		}
	}
	if _, err := decodeCommentCache("sm9", raw, key); err == nil {
		t.Fatal("history accepted as ordinary data")
	}
	if _, err := decodeCacheFor("sm9", ordinary, key, true); err == nil {
		t.Fatal("ordinary data accepted as history")
	}
	if _, err := decodeCacheFor("sm9", raw, newPosterKey(), true); err == nil {
		t.Fatal("history crossed profiles")
	}
	if _, err := decodeCacheFor("sm9", bytes.ReplaceAll(raw, []byte("SECOND"), []byte("EDITED")), key, true); err == nil {
		t.Fatal("tampered history accepted")
	}
	if _, n, err = s.lookup(t.Context(), "sm9", nil, second, &commentWrites{}); err != nil || n != 0 || !bytes.Equal(raw, historyBytes(t, s)) {
		t.Fatal("redundant rewrite")
	}
	if original, err := os.ReadFile(cacheFile(s.base, "sm9")); err != nil || !bytes.Equal(original, ordinary) {
		t.Fatal("ordinary snapshot replaced")
	}
	if _, _, err := s.lookup(t.Context(), "nm9", nil, nil, nil); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("cross-video read")
	}
}

func TestHistoryPreservesCache(t *testing.T) {
	s := testHistoryStore(t)
	fetch := func(reply string) fetchComments { return syntheticGuestWithKey(testWatch, reply, s.access.key) }
	if _, _, err := s.lookup(t.Context(), "sm9", nil, fetch(historyReply(historyFirst, "")), &commentWrites{}); err != nil {
		t.Fatal(err)
	}
	raw := historyBytes(t, s)
	for _, reply := range []string{
		"{", guestThreads(mainThread), historyReply(strings.Replace(historyNext, "postedAt", "unknown", 1), ""),
		historyReply(strings.Replace(historyNext, `"private-next"`, `123`, 1), ""),
	} {
		if _, _, err := s.lookup(t.Context(), "sm9", nil, fetch(reply), &commentWrites{}); err == nil || !bytes.Equal(raw, historyBytes(t, s)) {
			t.Fatal("invalid or partial guest response changed history")
		}
	}
	session := &commentWrites{stopped: true}
	if _, _, err := s.lookup(t.Context(), "sm9", nil, fetch(historyReply(historyNext, "")), session); !errors.Is(err, context.Canceled) || !bytes.Equal(raw, historyBytes(t, s)) {
		t.Fatal("canceled session wrote history")
	}
	// A second player publishes between our read and our attempt to write.
	concurrent := func(ctx context.Context, id string) (fetchedComments, error) {
		if _, _, err := s.lookup(ctx, id, nil, fetch(historyReply(historyNext, "")), &commentWrites{}); err != nil {
			t.Fatal(err)
		}
		return fetch(historyReply("", historyFirst))(ctx, id)
	}
	if _, _, err := s.lookup(t.Context(), "sm9", nil, concurrent, &commentWrites{}); !errors.Is(err, errHistoryChanged) {
		t.Fatalf("lost concurrent update: %v", err)
	}
	rows, _, err := s.lookup(t.Context(), "sm9", nil, nil, nil)
	if err != nil || len(rows) != 2 || rows[0].Body != "SECOND" {
		t.Fatal("concurrent addition lost")
	}
	file := filepath.Join(string(s.base), appName, "comments", "sm9.history.json")
	if err := os.WriteFile(file, []byte("broken"), 0600); err != nil {
		t.Fatal(err)
	}
	if _, _, err := s.lookup(t.Context(), "sm9", nil, unexpectedGuest(t), &commentWrites{}); err == nil || string(historyBytes(t, s)) != "broken" {
		t.Fatal("overwrote corrupt history")
	}
}

func TestHistoryBound(t *testing.T) {
	batch := make([]timedComment, nativeCommentLimit+1)
	for i := range batch {
		batch[i] = timedComment{Body: "a", origin: &commentOrigin{Key: fmt.Sprintf("%064x", i), PostedAt: time.Unix(1700000000, 0)}}
	}
	old := batch[:nativeCommentLimit]
	if _, err := mergeHistory(old, batch); !errors.Is(err, errHistoryLimit) {
		t.Fatal("silently dropped old data at limit")
	}
	if rows, err := mergeHistory(old, old); err != nil || len(rows) != nativeCommentLimit {
		t.Fatal("overlap at limit rejected")
	}
}

func TestHistoryCommentWindow(t *testing.T) {
	s := testHistoryStore(t)
	a, updates := fallbackPlayer(t, s.base)
	a.cache.history = &s
	a.fetch = syntheticGuestWithKey(testWatch, historyReply(historyFirst, ""), s.access.key)
	a.settings.values.PlaybackRatePercent = 200
	p := a.replace(testStream(t), "movie [sm9].mp4", false)
	player := ui.NewTester(a.draw, 800, 500)
	waitFor(t, updates)()
	player.Frame()
	a.fetch = unexpectedGuest(t)
	chooseMenu(t, player, commentMenu)
	list := commentView(t, a, player)
	click(t, list, "履歴に追加")
	waitFor(t, updates)()
	list.Frame()
	if !list.HasText("新規 1 件を追加") || !list.HasText("コメント履歴 1 件") || !list.HasText("SAME") {
		t.Fatalf("failed to import: %q", list.Texts())
	}
	before := historyBytes(t, s)
	entered, stopped := make(chan bool), make(chan bool)
	a.fetch = func(ctx context.Context, id string) (fetchedComments, error) {
		close(entered)
		<-ctx.Done()
		close(stopped)
		return fetchedComments{}, ctx.Err()
	}
	click(t, list, "差分更新")
	waitFor(t, entered)
	player.Advance(500 * time.Millisecond)
	player.Frame()
	if !p.stream.Playing() || p.stream.Position() != time.Second || len(p.cues) != 1 || p.cues[0].Body != "SAME" {
		t.Fatal("pending refresh interrupted 2x playback")
	}
	click(t, player, "一時停止")
	click(t, list, "更新をキャンセル")
	waitFor(t, stopped)
	if !p.stream.Paused() || p.pending != nil || !bytes.Equal(before, historyBytes(t, s)) {
		t.Fatal("cancel changed playback or disk")
	}
	a.fetch = syntheticGuestWithKey(testWatch, historyReply(historyNext, ""), s.access.key)
	click(t, list, "差分更新")
	waitFor(t, updates)()
	player.Frame()
	list.Frame()
	if !list.HasText("投稿日 2022-01-02～2023-03-04（UTC・一部のみ）") || !list.HasText("コメント履歴 2 件") || !p.stream.Paused() || len(p.cues) != 2 {
		t.Fatalf("missing new cues: %q", list.Texts())
	}
	a.fetch = unexpectedGuest(t)
	chooseMenu(t, player, offlineControl)
	waitFor(t, updates)()
	list.Frame()
	if list.HasText("差分更新") || len(p.cues) != 1 {
		t.Fatal("offline mode did not restore ordinary snapshot")
	}
	click(t, list, "履歴を表示")
	waitFor(t, updates)()
	list.Frame()
	if !list.HasText("コメント履歴 2 件") || list.HasText("差分更新") || p.stream.Position() != time.Second {
		t.Fatal("offline reload changed playback")
	}
}

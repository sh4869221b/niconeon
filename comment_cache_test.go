package main

import (
	"bytes"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/sh4869221b/niconeon-mygo/internal/commenttext"
)

func (base commentCache) save(s commentSnapshot) error {
	return base.write(s, &commentWrites{})
}

func fixtureSnapshot(id string, timeOffset int, text string) commentSnapshot {
	return commentSnapshot{
		id: id, fetchedAt: time.Unix(1700000000+int64(timeOffset), 123456700).UTC(),
		rows: []timedComment{{Body: text, VposMs: 0, Commands: []string{"ue", "yellow"}}},
	}
}

func cacheFile(base commentCache, id string) string {
	return filepath.Join(string(base), appName, "comments", id+".json")
}

func TestCommentCacheRoundTrip(t *testing.T) {
	dir := t.TempDir()
	store := commentCache(dir)
	if _, err := store.load("sm9"); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("missing cache: %v", err)
	}
	if _, err := os.Stat(filepath.Join(dir, appName)); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("reading a missing cache created a directory")
	}
	s := fixtureSnapshot("sm9", 1, "先頭")
	s.rows = append(s.rows,
		timedComment{Body: "同じ", VposMs: 1500, Commands: []string{"shita", "small", "marineblue"}},
		timedComment{Body: "同じ", VposMs: 1500, Commands: []string{"shita", "small", "marineblue"}},
		timedComment{Body: "流れる", VposMs: 1600, Commands: []string{" NAKA ", "ue", "BIG", "#123456", "cookie=private"}},
		timedComment{Body: commenttext.List(strings.Repeat("あ", 4100)), VposMs: 86_400_000},
	)
	if err := store.save(s); err != nil {
		t.Fatal(err)
	}
	other := fixtureSnapshot("nm9", 2, "別")
	if err := store.save(other); err != nil {
		t.Fatal(err)
	}
	// Open a fresh reader. Do not use the writer's in-memory rows.
	for _, want := range []commentSnapshot{s, other} {
		got, err := commentCache(dir).load(want.id)
		if err != nil || got.id != want.id || !got.fetchedAt.Equal(want.fetchedAt) || len(got.rows) != len(want.rows) {
			t.Fatalf("wrong snapshot for %s: %v", want.id, err)
		}
		for i, row := range got.rows {
			if row.Body != want.rows[i].Body || row.VposMs != want.rows[i].VposMs {
				t.Fatalf("wrong text or time for row %d", i)
			}
		}
		if !slices.Equal(makeDanmakuCues(got.rows), makeDanmakuCues(want.rows)) {
			t.Fatal("round trip changed ordering, style, duplicates or timing")
		}
	}
	if _, err := store.load("so9"); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("different ID hit the cache")
	}
	body, err := os.ReadFile(cacheFile(store, "sm9"))
	if err != nil || bytes.Contains(body, []byte("private")) || !bytes.Contains(body, []byte(`"version":1`)) {
		t.Fatal("wrong shape or non-display data stored")
	}
	// A byte-for-byte copy has a correct digest for a different ID.
	if err := os.WriteFile(cacheFile(store, "so9"), body, 0600); err != nil {
		t.Fatal(err)
	}
	if _, err := store.load("so9"); !errors.Is(err, errInvalidCommentCache) {
		t.Fatal("loaded a different video's cache under a new filename")
	}
	empty := fixtureSnapshot("sm9", 3, "")
	empty.rows = []timedComment{}
	if err := store.save(empty); err != nil {
		t.Fatal(err)
	}
	got, err := store.load("sm9")
	if err != nil || got.rows == nil || len(got.rows) != 0 || !got.fetchedAt.Equal(empty.fetchedAt) {
		t.Fatal("explicitly empty comments were lost")
	}
}

func TestCommentCacheRejectsBadFiles(t *testing.T) {
	store := commentCache(t.TempDir())
	s := fixtureSnapshot("sm9", 1, "original")
	if err := store.save(s); err != nil {
		t.Fatal(err)
	}
	path := cacheFile(store, s.id)
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	change := func(before, after string) string {
		t.Helper()
		if !bytes.Contains(raw, []byte(before)) {
			t.Fatalf("missing fixture field %s", before)
		}
		return strings.Replace(string(raw), before, after, 1)
	}
	next := fixtureSnapshot("sm9", 2, "new")
	for name, text := range map[string]string{
		"empty": "", "short": string(raw[:len(raw)/2]), "trailing": string(raw) + "{}",
		"future schema": change(`"version":1`, `"version":2`),
		"wrong key":     change("sm9", "so9"), "unknown": change(`"version":1`, `"version":1,"unknown":0`),
		"duplicate":  change(`"version":1`, `"version":1,"version":1`),
		"wrong case": change("videoId", "VideoID"), "null comments": change(`"comments":[`, `"comments":null,"extra":[`),
		"invalid timestamp": change("2023-", "0000-"), "corrupt text": change("original", "orjginal"),
		"null time": change(`"vposMs":0`, `"vposMs":null`), "missing time": change(`"vposMs":0,`, ""),
		"noncanonical style": change("#ffff00", "yellow"),
		"bad encoding":       change("original", "\xff"), "bad digest": change(`"sha256":"`, `"sha256":"0`),
		"many rows": change(`"comments":[`, `"comments":[`+strings.Repeat("{},", nativeCommentLimit)),
	} {
		t.Run(name, func(t *testing.T) {
			if err := os.WriteFile(path, []byte(text), 0600); err != nil {
				t.Fatal(err)
			}
			if got, err := store.load(s.id); err == nil || got.rows != nil {
				t.Fatal("invalid cache accepted")
			}
			if err := store.save(next); err == nil {
				t.Fatal("unreadable or unknown version overwritten")
			}
			if after, err := os.ReadFile(path); err != nil || string(after) != text {
				t.Fatalf("file changed after failure: %v", err)
			}
		})
	}
	if err := os.Truncate(path, maxCommentCacheSize+1); err != nil {
		t.Fatal(err)
	}
	if _, err := store.load(s.id); err == nil || store.save(next) == nil {
		t.Fatal("oversized cache accepted")
	}
	if info, err := os.Stat(path); err != nil || info.Size() != maxCommentCacheSize+1 {
		t.Fatal("oversized file modified")
	}
}

func TestCommentCacheInvalidWritesPreservePrevious(t *testing.T) {
	store := commentCache(t.TempDir())
	first := fixtureSnapshot("sm9", 1, "previous")
	if err := store.save(first); err != nil {
		t.Fatal(err)
	}
	next := fixtureSnapshot("sm9", 2, "latest")
	for _, rows := range [][]timedComment{
		nil, {{Body: " "}}, {{Body: "unformatted\ttext"}}, {{Body: "too early", VposMs: -1}},
		{{Body: "too late", VposMs: 86_400_001}}, {{Body: "a", VposMs: 1}, {Body: "b"}},
		make([]timedComment, nativeCommentLimit+1),
		slices.Repeat([]timedComment{{Body: strings.Repeat("あ", 4096)}}, 1400),
	} {
		bad := next
		bad.rows = rows
		if err := store.save(bad); err == nil {
			t.Fatal("invalid rows saved")
		}
	}
	for _, stamp := range []time.Time{{}, first.fetchedAt, first.fetchedAt.Add(-time.Minute), time.Now().Add(time.Hour)} {
		bad := next
		bad.fetchedAt = stamp
		if store.save(bad) == nil {
			t.Fatal("invalid or stale timestamp saved")
		}
	}
	got, err := store.load(first.id)
	if err != nil || got.rows[0].Body != "previous" || !got.fetchedAt.Equal(first.fetchedAt) {
		t.Fatal("invalid write damaged last good cache")
	}
	next.rows = slices.Repeat(next.rows, nativeCommentLimit)
	if err := store.save(next); err != nil {
		t.Fatal(err)
	}
	if got, err := store.load(first.id); err != nil || len(got.rows) != nativeCommentLimit {
		t.Fatalf("row cap rejected: %v", err)
	}
}

func TestCommentCachePathIsolation(t *testing.T) {
	store := commentCache(t.TempDir())
	for _, id := range []string{"", "SM1", "sm0", "sm01", "9", "so123456789012345678901", "../sm9",
		`sm9\..\nm2`, "sm9:stream", "sm9\x00", "sm9.json", "sm9 ", "/sm9", `\\server\sm9`} {
		if _, err := store.load(id); err == nil || store.save(fixtureSnapshot(id, 1, "x")) == nil {
			t.Fatalf("unsafe ID %q", id)
		}
	}
	for _, base := range []commentCache{"", ".", "../profile", `\\server\share`, `\\?\C:\cache`} {
		if base.save(fixtureSnapshot("sm9", 1, "x")) == nil {
			t.Fatal("accepted invalid root")
		}
	}
	if files, err := os.ReadDir(string(store)); err != nil || len(files) != 0 {
		t.Fatal("invalid ID touched the filesystem")
	}
	for _, rel := range []string{appName, filepath.Join(appName, "comments"), filepath.Join(appName, "comments", "sm9.json")} {
		t.Run(rel, func(t *testing.T) {
			store := commentCache(t.TempDir())
			link := filepath.Join(string(store), rel)
			if err := os.MkdirAll(filepath.Dir(link), 0700); err != nil {
				t.Fatal(err)
			}
			target := t.TempDir()
			if filepath.Ext(link) == ".json" {
				target = filepath.Join(target, "other.json")
				if err := os.WriteFile(target, []byte("unchanged"), 0600); err != nil {
					t.Fatal(err)
				}
			}
			if err := os.Symlink(target, link); err != nil {
				t.Skipf("cannot create a temporary symlink: %v", err)
			}
			if _, err := store.load("sm9"); err == nil || store.save(fixtureSnapshot("sm9", 1, "x")) == nil {
				t.Fatal("followed a redirected path")
			}
			if filepath.Ext(target) == ".json" {
				if b, err := os.ReadFile(target); err != nil || string(b) != "unchanged" {
					t.Fatal("wrote to a link target")
				}
			} else if files, err := os.ReadDir(target); err != nil || len(files) != 0 {
				t.Fatal("created files beyond cache")
			}
		})
	}
}

func TestCommentCacheConcurrentWriters(t *testing.T) {
	store := commentCache(t.TempDir())
	if err := store.save(fixtureSnapshot("sm9", 0, "original")); err != nil {
		t.Fatal(err)
	}
	start := make(chan struct{})
	var workers sync.WaitGroup
	const count = 6
	for i := 1; i <= count; i++ {
		workers.Go(func() {
			<-start
			s := fixtureSnapshot("sm9", i, fmt.Sprint(i))
			if err := store.save(s); err != nil && i == count {
				t.Errorf("newest write failed: %v", err)
			}
		})
	}
	close(start)
	workers.Wait()
	got, err := store.load("sm9")
	if err != nil || len(got.rows) != 1 || got.rows[0].Body != fmt.Sprint(count) {
		t.Fatalf("newest complete entry did not win: %v", err)
	}
	files, err := os.ReadDir(filepath.Dir(cacheFile(store, "sm9")))
	if err != nil || len(files) != 1 || files[0].Name() != "sm9.json" {
		t.Fatalf("unexpected leftovers: %v, %v", files, err)
	}
}

//go:build windows && amd64

package main

import (
	"bytes"
	"errors"
	"os"
	"path/filepath"
	"slices"
	"testing"
)

func posterPath(base commentCache) string {
	return filepath.Join(string(base), appName, posterFile)
}

func readPosterFixture(t *testing.T, path string) []byte {
	t.Helper()
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	assertNoPosterIDs(t, data)
	return data
}

func TestWindowsPosterPersistence(t *testing.T) {
	a, b := commentCache(t.TempDir()), commentCache(t.TempDir())
	store, users, err := openPosterStore(string(a))
	if err != nil || len(users) != 0 {
		t.Fatal("first run failed")
	}
	if _, err := os.Stat(posterPath(a)); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("first launch created a file")
	}
	access := cacheAccess{key: store.key, allowed: singleProfileFile, prepare: store.prepare}
	first := fixtureSnapshot("sm9", 1, "old")
	if err := a.writeChecked(first, &commentWrites{}, access); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(posterPath(a)); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("unidentified comments created a key file")
	}
	legacy, err := a.loadChecked(first.id, access)
	if err != nil || legacy.rows[0].poster != "" {
		t.Fatal("v1 comments did not remain unidentifiable")
	}
	next := fixtureSnapshot("sm9", 2, "body only in cache")
	next.rows[0].poster, err = store.key.identify("sm9", testAccount, nil)
	if err != nil {
		t.Fatal(err)
	}
	if err := a.writeChecked(next, &commentWrites{}, access); err != nil {
		t.Fatal(err)
	}
	before := readPosterFixture(t, cacheFile(a, first.id))
	keyOnly := readPosterFixture(t, posterPath(a))
	if bytes.Contains(keyOnly, []byte(next.rows[0].Body)) || bytes.Contains(keyOnly, []byte(next.rows[0].poster)) {
		t.Fatal("the initial key file collected comment data")
	}
	other, users, err := openPosterStore(string(a))
	if err != nil || len(users) != 0 || other.key != store.key {
		t.Fatal("first cache publication did not preserve its key")
	}
	blocked := []posterToken{next.rows[0].poster}
	if err := store.save(blocked); err != nil {
		t.Fatal(err)
	}
	if err := other.save(nil); err == nil {
		t.Fatal("stale player overwrote newer changes")
	}
	restarted, users, err := openPosterStore(string(a))
	if err != nil || !slices.Equal(users, blocked) || restarted.key != store.key {
		t.Fatal("entry or key lost on restart")
	}
	if err := restarted.save(nil); err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(keyOnly, readPosterFixture(t, posterPath(a))) ||
		!bytes.Equal(before, readPosterFixture(t, cacheFile(a, first.id))) {
		t.Fatal("removal changed the key or snapshot")
	}
	separate, _, err := openPosterStore(string(b))
	if err != nil || separate.key == store.key {
		t.Fatal("profiles shared a key")
	}
	if err := os.Mkdir(filepath.Dir(posterPath(b)), 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(posterPath(b), keyOnly, 0600); err != nil {
		t.Fatal(err)
	}
	if _, _, err := openPosterStore(string(b)); err == nil || separate.save(blocked) == nil {
		t.Fatal("accepted or replaced a copied key document")
	}
	if err := os.Remove(posterPath(b)); err != nil {
		t.Fatal(err)
	}
	if err := os.Link(posterPath(a), posterPath(b)); err != nil {
		t.Fatal(err)
	}
	for _, dir := range []commentCache{a, b} {
		if _, _, err := openPosterStore(string(dir)); err == nil {
			t.Fatal("read a hard-linked key document")
		}
	}
	if err := restarted.save(blocked); err == nil || !bytes.Equal(keyOnly, readPosterFixture(t, posterPath(a))) {
		t.Fatal("updated shared key file")
	}
}

func TestWindowsPosterFailuresProtectSnapshots(t *testing.T) {
	base := commentCache(t.TempDir())
	store, _, err := openPosterStore(string(base))
	if err != nil {
		t.Fatal(err)
	}
	s := fixtureSnapshot("sm9", 1, "good")
	s.rows[0].poster, _ = store.key.identify("sm9", testAccount, nil)
	access := cacheAccess{key: store.key, allowed: singleProfileFile, prepare: store.prepare}
	if err := base.writeChecked(s, &commentWrites{}, access); err != nil {
		t.Fatal(err)
	}
	path := posterPath(base)
	snapshot := readPosterFixture(t, cacheFile(base, "sm9"))
	keyFile := readPosterFixture(t, path)
	next := fixtureSnapshot("sm9", 2, "new")
	// Even a legitimate v1 zero must validate the old v2 before replacing it.
	next.rows = []timedComment{}
	for kind, data := range map[string][]byte{
		"missing": nil, "empty": {}, "truncated": keyFile[:len(keyFile)-2],
		"unknown version": bytes.Replace(keyFile, []byte(`"version":1`), []byte(`"version":2`), 1),
		"changed key":     bytes.Replace(keyFile, []byte(`"key":"`), []byte(`"key":"A`), 1),
		"unknown field":   bytes.Replace(keyFile, []byte(`"version":1`), []byte(`"version":1,"more":1`), 1),
		"bad list":        bytes.Replace(keyFile, []byte(`"blocked":[]`), []byte(`"blocked":[""]`), 1),
		"oversized":       bytes.Repeat([]byte{'x'}, maxPosterFileSize+1),
	} {
		t.Run(kind, func(t *testing.T) {
			if data == nil {
				if err := os.Remove(path); err != nil {
					t.Fatal(err)
				}
			} else if err := os.WriteFile(path, data, 0600); err != nil {
				t.Fatal(err)
			}
			if store.save(nil) == nil || base.writeChecked(next, &commentWrites{}, access) == nil {
				t.Fatal("running process replaced an externally changed document")
			}
			a := newApplication()
			defer a.close()
			a.configureProfileStores(string(base), func() bool { return true })
			if data != nil && (a.posters.save != nil || a.posters.notice != posterLoadNotice) {
				t.Fatal("unusable key was not reported")
			}
			if _, err := a.cache.load(s.id); err == nil || a.cache.save(next, &commentWrites{}) == nil {
				t.Fatal("read or replaced a snapshot without its matching key")
			}
			if !bytes.Equal(snapshot, readPosterFixture(t, cacheFile(base, s.id))) {
				t.Fatal("lost good snapshot")
			}
			got, err := os.ReadFile(path)
			if data == nil && !errors.Is(err, os.ErrNotExist) || data != nil && (err != nil || !bytes.Equal(data, got)) {
				t.Fatal("damaged or missing document was replaced")
			}
			if err := os.WriteFile(path, keyFile, 0600); err != nil {
				t.Fatal(err)
			}
		})
	}
	// Edited pseudonyms do not become trusted by being syntactically valid.
	bad := bytes.Replace(snapshot, []byte(s.rows[0].poster), []byte("u"+store.key.mac("different", nil)), 1)
	if err := os.WriteFile(cacheFile(base, s.id), bad, 0600); err != nil {
		t.Fatal(err)
	}
	if base.writeChecked(next, &commentWrites{}, access) == nil ||
		!bytes.Equal(bad, readPosterFixture(t, cacheFile(base, s.id))) {
		t.Fatal("overwrote a damaged v2 snapshot")
	}
}

func TestWindowsPosterStoreMoved(t *testing.T) {
	dir := filepath.Join(t.TempDir(), "trial")
	if err := os.Mkdir(dir, 0700); err != nil {
		t.Fatal(err)
	}
	s, _, err := openPosterStore(dir)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Rename(dir, dir+"-old"); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(dir, 0700); err != nil {
		t.Fatal(err)
	}
	if s.save(nil) == nil {
		t.Fatal("published key into replacement profile")
	}
	if files, err := os.ReadDir(dir); err != nil || len(files) != 0 {
		t.Fatal("replacement profile was touched")
	}
}

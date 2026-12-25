//go:build windows && amd64 && niconeon_package_test

package main

import (
	"bytes"
	"errors"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

func checkPosterDefaults(t *testing.T, config string, local commentCache) {
	t.Helper()
	if _, err := os.Lstat(filepath.Join(string(local), appName)); !os.IsNotExist(err) {
		t.Fatal("trial touched the default cache or key directory")
	}
	// MyGo's production App.Run opens logs/crash.log before WhenReady
	// selects a profile. Only that empty file may exist in the default tree.
	root := filepath.Join(config, appName)
	logs := filepath.Join(root, "logs")
	err := filepath.WalkDir(root, func(path string, entry fs.DirEntry, err error) error {
		if err != nil {
			if path == root && os.IsNotExist(err) {
				return nil
			}
			return err
		}
		if entry.IsDir() && (path == root || path == logs) {
			return nil
		}
		if path == filepath.Join(logs, "crash.log") && entry.Type().IsRegular() && len(readPosterFixture(t, path)) == 0 {
			return nil
		}
		return errors.New("unexpected default profile data or nonempty crash log")
	})
	if err != nil {
		t.Fatal(err)
	}
}

// Real ZIP, processes, UIA buttons and D3D11 output. The existing guest
// fixture accepts exactly the two synthetic requests and cannot forward.
func TestWindowsPackagedPosters(t *testing.T) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		t.Fatal("requires an isolated GitHub-hosted Windows runner")
	}
	config, local := t.TempDir(), commentCache(t.TempDir())
	parent := t.TempDir()
	a := commentCache(filepath.Join(parent, "試用 A"))
	b := commentCache(filepath.Join(parent, "試用 B"))
	run := func(mode string, base commentCache, reply string, requests int32) {
		t.Helper()
		var fixture guestFixture
		id := "sm9"
		switch mode {
		case "legacy":
			id = "nm9"
		case "other-video":
			id = "so9"
		}
		cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/posters-smoke.ps1",
			"-Mode", mode, "-Trial", string(base), "-VideoID", id)
		cmd.Env = fixture.start(t, local, config, id, reply)
		log, err := cmd.CombinedOutput()
		assertNoPosterIDs(t, log)
		t.Logf("%s: %s", mode, log)
		fixture.check(t, requests)
		if err != nil {
			t.Fatal(err)
		}
		checkPosterDefaults(t, config, local)
		if err := filepath.WalkDir(string(base), func(path string, entry fs.DirEntry, err error) error {
			if err != nil || entry.IsDir() {
				return err
			}
			if filepath.Ext(path) != ".json" {
				t.Fatal("temporary file remained after player exit")
			}
			readPosterFixture(t, path)
			return nil
		}); err != nil {
			t.Fatal(err)
		}
	}
	check := func(base commentCache, blockedRows ...int) (posterKey, posterToken) {
		t.Helper()
		store, users, err := openPosterStore(string(base))
		if err != nil || len(users) != len(blockedRows) {
			t.Fatal("unexpected block list on disk")
		}
		s, err := base.loadChecked("sm9", cacheAccess{key: store.key, allowed: singleProfileFile})
		if err != nil || len(s.rows) != 4 || s.rows[0].poster == "" || s.rows[0].poster != s.rows[1].poster ||
			s.rows[2].poster == "" || s.rows[0].poster == s.rows[2].poster || s.rows[3].poster != "" {
			t.Fatal("snapshot lost full, distinct, or unidentifiable rows")
		}
		for i, row := range blockedRows {
			if users[i] != s.rows[row].poster {
				t.Fatal("blocked a different poster")
			}
		}
		for i, row := range s.rows {
			if row.VposMs != int64(i*5000) {
				t.Fatal("cache lost original ordering or timing")
			}
		}
		t.Logf("%s: persisted %d rules and 4 unfiltered rows at 0/5/10/15s, no source IDs", filepath.Base(string(base)), len(users))
		return store.key, s.rows[0].poster
	}

	const publicRow, anonymousRow = 0, 2
	run("block", a, posterReply(), 2)
	key, token := check(a, publicRow)
	run("separate", b, posterReply(), 2)
	otherKey, otherToken := check(b)
	if key == otherKey || token == otherToken {
		t.Fatal("separate trial profiles shared an identity or key")
	}
	run("live", a, posterReply(), 2)
	if again, other := check(a, publicRow); again != key || other != token {
		t.Fatal("restart changed the profile key or token")
	}
	path := cacheFile(a, "sm9")
	raw := readPosterFixture(t, path)
	unchanged := func() {
		t.Helper()
		if !bytes.Equal(raw, readPosterFixture(t, path)) {
			t.Fatal("partial, failed or offline operation changed the complete snapshot")
		}
	}
	partial := guestThreads(strings.Replace(mainThread, liveRow, strings.Join(strings.Split(posterRows, ",\n")[:2], ","), 1))
	run("partial", a, partial, 2)
	unchanged()
	run("fallback", a, "", 2) // synthetic HTTP 503, then toggle offline
	unchanged()
	run("offline", a, "", 0)
	unchanged()
	// Fixed bytes from the pre-NG schema, independent of the new writer.
	v1 := []byte(`{"version":1,"videoId":"nm9","fetchedAt":"2020-01-01T00:00:00Z","comments":[{"body":"FIRST","vposMs":0,"commands":["ue","medium","#ffff00"]}],"sha256":"77db6998948faa2a887255a647a4e5823aa846325ad253212db36729656d715b"}`)
	if err := os.WriteFile(cacheFile(a, "nm9"), v1, 0600); err != nil {
		t.Fatal(err)
	}
	run("legacy", a, "", 0)
	if !bytes.Equal(v1, readPosterFixture(t, cacheFile(a, "nm9"))) {
		t.Fatal("offline playback changed the legacy file")
	}
	check(a, publicRow)
	run("remove", a, "", 0)
	unchanged()
	run("restored", a, "", 0)
	unchanged()
	if again, restored := check(a); again != key || restored != token {
		t.Fatal("unblocking rewrote the key or identity")
	}

	// Register from the saved snapshot without a network request. Replay the
	// same anonymous source string on a different video, then on the original.
	run("anonymous", a, "", 0)
	unchanged()
	check(a, anonymousRow)
	run("other-video", a, posterReply(), 2)
	unchanged()
	other, err := a.loadChecked("so9", cacheAccess{key: key, allowed: singleProfileFile})
	anon, tokenErr := key.identify("so9", testAnonymous, nil)
	if err != nil || tokenErr != nil || anon == "" || len(other.rows) != 4 ||
		other.rows[publicRow].poster != token || other.rows[anonymousRow].poster != anon {
		t.Fatal("second video lost public or video-scoped identity")
	}
	run("anonymous-live", a, posterReply(), 2)
	check(a, anonymousRow)
	raw = readPosterFixture(t, path) // a complete live reply may refresh the snapshot

	damaged := []byte(`{"version":1,"key":`)
	if err := os.WriteFile(posterPath(a), damaged, 0600); err != nil {
		t.Fatal(err)
	}
	run("damaged", a, "", 0)
	unchanged()
	if !bytes.Equal(damaged, readPosterFixture(t, posterPath(a))) {
		t.Fatal("replaced an unreadable key file")
	}

	drag := commentCache(filepath.Join(parent, "弾幕のドラッグ"))
	run("drag", drag, dragPosterReply(), 2)
	store, users, err := openPosterStore(string(drag))
	if err != nil || len(users) != 1 {
		t.Fatal("expected only the first registration after undo")
	}
	s, err := drag.loadChecked("sm9", cacheAccess{key: store.key, allowed: singleProfileFile})
	public, _ := store.key.identify("sm9", testAccount, nil)
	anonymous, _ := store.key.identify("sm9", testAnonymous, nil)
	if err != nil || len(s.rows) != 5 || users[0] != public ||
		s.rows[0].poster != public || s.rows[1].poster != anonymous || s.rows[2].poster != public ||
		s.rows[3].poster != anonymous || s.rows[4].poster != "" {
		t.Fatal("wrong author or incomplete snapshot after dragging overlapping labels")
	}
	list := readPosterFixture(t, posterPath(drag))
	comments := readPosterFixture(t, cacheFile(drag, "sm9"))
	run("drag-restart", drag, "", 0)
	if !bytes.Equal(list, readPosterFixture(t, posterPath(drag))) || !bytes.Equal(comments, readPosterFixture(t, cacheFile(drag, "sm9"))) {
		t.Fatal("offline restart changed the NG list or unfiltered snapshot")
	}
	t.Log("no default settings, comments or key, no crash log contents")
}

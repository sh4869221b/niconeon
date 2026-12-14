//go:build windows && amd64 && niconeon_package_test

package main

import (
	"bytes"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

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
		cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/posters-smoke.ps1",
			"-Mode", mode, "-Trial", string(base))
		cmd.Env = fixture.start(t, local, config, "sm9", reply)
		log, err := cmd.CombinedOutput()
		assertNoPosterIDs(t, log)
		t.Logf("%s: %s", mode, log)
		fixture.check(t, requests)
		if err != nil {
			t.Fatal(err)
		}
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
	check := func(base commentCache, blocked int) (posterKey, posterToken) {
		t.Helper()
		store, users, err := openPosterStore(base)
		if err != nil || len(users) != blocked {
			t.Fatal("unexpected block list on disk")
		}
		s, err := base.loadChecked("sm9", cacheAccess{key: store.key, allowed: singleProfileFile})
		if err != nil || len(s.rows) != 4 || s.rows[0].poster == "" || s.rows[0].poster != s.rows[1].poster ||
			s.rows[2].poster == "" || s.rows[0].poster == s.rows[2].poster || s.rows[3].poster != "" ||
			blocked == 1 && users[0] != s.rows[0].poster {
			t.Fatal("snapshot lost full, distinct, or unidentifiable rows")
		}
		for i, row := range s.rows {
			if row.VposMs != int64(i*5000) {
				t.Fatal("cache lost original ordering or timing")
			}
		}
		t.Logf("%s: persisted %d rules and 4 unfiltered rows at 0/5/10/15s, no source IDs", filepath.Base(string(base)), blocked)
		return store.key, s.rows[0].poster
	}

	run("block", a, posterReply(), 2)
	key, token := check(a, 1)
	run("separate", b, posterReply(), 2)
	otherKey, otherToken := check(b, 0)
	if key == otherKey || token == otherToken {
		t.Fatal("separate trial profiles shared an identity or key")
	}
	run("live", a, posterReply(), 2)
	if again, other := check(a, 1); again != key || other != token {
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
	run("remove", a, "", 0)
	unchanged()
	run("restored", a, "", 0)
	unchanged()
	if again, restored := check(a, 0); again != key || restored != token {
		t.Fatal("unblocking rewrote the key or identity")
	}
	damaged := []byte(`{"version":1,"key":`)
	if err := os.WriteFile(posterPath(a), damaged, 0600); err != nil {
		t.Fatal(err)
	}
	run("damaged", a, "", 0)
	unchanged()
	if !bytes.Equal(damaged, readPosterFixture(t, posterPath(a))) {
		t.Fatal("replaced an unreadable key file")
	}
	for _, dir := range []string{config, string(local)} {
		if _, err := os.Stat(filepath.Join(dir, appName)); !os.IsNotExist(err) {
			t.Fatal("trial touched default data")
		}
	}
}

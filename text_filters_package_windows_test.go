//go:build windows && amd64 && niconeon_package_test

package main

import (
	"bytes"
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"testing"
	"time"
)

// Keep the synthetic guest request in flight until the editor reports a
// successful add. Both markers are beside the fixture's temporary certificate.
func waitForFilterEdit(cert string) error {
	if err := os.WriteFile(cert+".pending", nil, 0600); err != nil {
		return err
	}
	deadline := time.Now().Add(8 * time.Second)
	for time.Now().Before(deadline) {
		if _, err := os.Stat(cert + ".reply"); err == nil {
			return nil
		}
		time.Sleep(20 * time.Millisecond)
	}
	return errors.New("player did not register a filter during the pending guest request")
}

func TestWindowsPackagedTextFilters(t *testing.T) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		t.Fatal("requires an isolated GitHub-hosted Windows runner")
	}
	config, local := t.TempDir(), commentCache(t.TempDir())
	parent := t.TempDir()
	a := commentCache(filepath.Join(parent, "本文 試用 A"))
	b := commentCache(filepath.Join(parent, "本文 試用 B"))
	run := func(mode string, base commentCache, reply string, requests int32) {
		t.Helper()
		var fixture guestFixture
		if mode == "edit" {
			fixture.beforeThreads = waitForFilterEdit
		}
		cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/text-filters-smoke.ps1",
			"-Mode", mode, "-Trial", string(base))
		cmd.Env = fixture.start(t, local, config, "sm9", reply)
		log, err := cmd.CombinedOutput()
		assertNoPosterIDs(t, log)
		t.Logf("%s: %s", mode, log)
		fixture.check(t, requests)
		if err != nil {
			t.Fatal(err)
		}
		checkPosterDefaults(t, config, local)
		store, users, err := openPosterStore(base)
		if err != nil || len(users) != 0 {
			t.Fatal("unexpected poster settings")
		}
		snapshot, err := base.loadChecked("sm9", cacheAccess{key: store.key, allowed: singleProfileFile})
		if err != nil || len(snapshot.rows) != 4 || snapshot.rows[0].poster == "" ||
			snapshot.rows[0].poster != snapshot.rows[1].poster || snapshot.rows[3].poster != "" {
			t.Fatal("incomplete stored snapshot or changed authors")
		}
		for i, body := range []string{"予告12", "予告編", "続き", "予告99"} {
			if row := snapshot.rows[i]; row.Body != body || row.VposMs != int64(i*5000) {
				t.Fatal("filtered or reordered cached text")
			}
		}
	}
	run("edit", a, filterReply(), 2)
	before := readPosterFixture(t, filterPath(a))
	ng := readPosterFixture(t, posterPath(a))
	run("separate", b, filterReply(), 2)
	if _, err := os.Stat(filterPath(b)); !os.IsNotExist(err) {
		t.Fatal("untouched profile B unexpectedly has rules")
	}
	run("live", a, filterReply(), 2)
	snapshot := readPosterFixture(t, cacheFile(a, "sm9"))
	run("fallback", a, "", 2)
	if !bytes.Equal(before, readPosterFixture(t, filterPath(a))) {
		t.Fatal("restart or fallback rewrote the edited list")
	}
	run("offline", a, "", 0)
	run("removed", a, "", 0)
	if !bytes.Equal(snapshot, readPosterFixture(t, cacheFile(a, "sm9"))) ||
		!bytes.Equal(ng, readPosterFixture(t, posterPath(a))) {
		t.Fatal("fallback or offline edits changed cached comments or NG state")
	}
	app := newApplication()
	app.loadTextFilters(a)
	if app.filters.save == nil || len(app.filters.rules) != 0 {
		t.Fatal("last filter was not removed on disk")
	}
	t.Log("A/B isolated, 4 unfiltered rows, cache and NG files byte-identical after fallback and offline restarts")
}

//go:build windows && amd64 && niconeon_package_test

package main

import (
	"bytes"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestWindowsPackagedProfile(t *testing.T) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		t.Fatal("requires an isolated GitHub-hosted Windows runner")
	}
	// Keep the *same* distinct default roots for every process. Only the
	// actual EXE argument may select A or B.
	config, local := filepath.Join(t.TempDir(), "普段の設定"), commentCache(t.TempDir())
	parent := filepath.Join(string(local), "設定とコメント 試験")
	a, b := filepath.Join(parent, "試用 A"), filepath.Join(parent, "試用 B")
	settingsPath := func(dir string) string { return filepath.Join(dir, appName, "settings.json") }
	writeSettingsFixture(t, settingsPath(config), `{"version":1,"volumePercent":37,"playbackRatePercent":75,"offline":true}`)
	empty := fixtureSnapshot("sm9", 0, "")
	empty.rows = []timedComment{}
	if err := local.save(empty); err != nil {
		t.Fatal(err)
	}

	type savedFile struct {
		data     []byte
		modified time.Time
	}
	saved := map[string]savedFile{}
	remember := func(paths ...string) {
		t.Helper()
		for _, path := range paths {
			data, err := os.ReadFile(path)
			if err != nil {
				t.Fatal(err)
			}
			info, err := os.Stat(path)
			if err != nil {
				t.Fatal(err)
			}
			saved[path] = savedFile{data, info.ModTime()}
		}
	}
	remember(settingsPath(config), cacheFile(local, "sm9"))
	run := func(mode, dir, reply string, requests int32) {
		t.Helper()
		var fixture guestFixture
		cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/profile-smoke.ps1", "-Mode", mode)
		if dir != "" {
			cmd.Args = append(cmd.Args, "-Trial", dir)
		}
		cmd.Env = fixture.start(t, local, config, "sm9", reply)
		log, err := cmd.CombinedOutput()
		t.Logf("%s: %s", mode, log)
		fixture.check(t, requests)
		if err != nil {
			t.Fatal(err)
		}
		for path, want := range saved {
			got, err := os.ReadFile(path)
			info, statErr := os.Stat(path)
			if err != nil || statErr != nil || !bytes.Equal(got, want.data) || !info.ModTime().Equal(want.modified) {
				t.Fatalf("%s changed a previous file: %s", mode, path)
			}
		}
		t.Logf("%s: retained bytes and timestamps of %d previous files", mode, len(saved))
	}
	check := func(dir, body string, color uint32, rate int, offline bool) {
		t.Helper()
		_, settings, err := openSettings(dir)
		if err != nil || settings.VolumePercent != 50 || settings.PlaybackRatePercent != rate || settings.Offline != offline {
			t.Fatalf("unexpected trial settings %+v (%v)", settings, err)
		}
		store := commentCache(dir)
		s, err := store.load("sm9")
		if err != nil || len(s.rows) != 1 || s.rows[0].Body != body || parseCommentStyle(s.rows[0].Commands).rgb != color {
			t.Fatalf("unexpected saved comments for %s (%v)", body, err)
		}
		remember(settingsPath(dir), cacheFile(store, "sm9"))
		t.Logf("%s: persisted %d%%, offline=%t, sm9 %s", filepath.Base(dir), rate, offline, body)
	}

	reply := guestThreads(mainThread, ownerThread)
	run("createA", a, strings.Replace(reply, "LIVE", "FIRST", 1), 2)
	check(a, "FIRST", 0xffff00, 150, true)
	run("createB", b, strings.NewReplacer("LIVE", "SECOND", "yellow", "cyan").Replace(reply), 2)
	check(b, "SECOND", 0x00ffff, 125, false)
	run("offlineA", a, "", 0)
	run("fallbackB", b, "", 2) // the loopback fixture returns HTTP 503
	run("demoB", b, "", 0)     // --demo still wins over the ID in the filename
	run("normal", "", "", 0)
	run("errors", a, "", 0)
	for _, dir := range []string{a, b} {
		for _, path := range []string{filepath.Join(dir, appName), filepath.Join(dir, appName, "comments")} {
			files, err := os.ReadDir(path)
			if err != nil {
				t.Fatal(err)
			}
			for _, file := range files {
				if _, ok := saved[filepath.Join(path, file.Name())]; !ok && file.Name() != "comments" {
					t.Fatalf("unexpected file in trial: %s", file.Name())
				}
			}
		}
	}
}

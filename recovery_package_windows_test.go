//go:build windows && amd64 && niconeon_package_test

package main

import (
	"bytes"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"strings"
	"testing"
)

func TestWindowsPackagedRecovery(t *testing.T) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		t.Fatal("requires an isolated GitHub-hosted Windows runner")
	}
	root := t.TempDir()
	store := commentCache(root)
	base := filepath.Join(root, appName)
	settings := filepath.Join(base, "settings.json")
	filters := filepath.Join(base, "comment-filters.json")
	cache := cacheFile(store, "sm9")
	other := cacheFile(store, "nm9")
	if err := store.save(fixtureSnapshot("nm9", 10, "OTHER")); err != nil {
		t.Fatal(err)
	}
	write := func(path, body string) {
		t.Helper()
		if err := os.WriteFile(path, []byte(body), 0600); err != nil {
			t.Fatal(err)
		}
	}
	read := func(path string) []byte {
		t.Helper()
		data, err := os.ReadFile(path)
		if err != nil {
			t.Fatal(err)
		}
		return data
	}
	unchanged := func(path string) func() {
		t.Helper()
		body := read(path)
		info, err := os.Stat(path)
		if err != nil {
			t.Fatal(err)
		}
		return func() {
			t.Helper()
			now, err := os.Stat(path)
			if err != nil || !os.SameFile(info, now) || !info.ModTime().Equal(now.ModTime()) || !bytes.Equal(body, read(path)) {
				t.Fatalf("original file changed: %s", filepath.Base(path))
			}
		}
	}
	write(settings, `{"version":1,"volumePercent":37,"playbackRatePercent":100,"playbackRatePresetsPercent":[75,100,125,150],"danmakuFontSize":31,"commentDensityHidden":true}`)
	write(filters, `{"version":1,"patterns":["^HIDE$"]}`)
	sameSettings, sameFilters, sameOther := unchanged(settings), unchanged(filters), unchanged(other)
	rows := `{"body":"OK","vposMs":0,"commands":["ue","yellow","big"]},{"body":"HIDE","vposMs":0,"commands":["ue","cyan","big"]}`
	response := guestThreads(strings.Replace(mainThread, liveRow, rows, 1), ownerThread)
	run := func(mode string, drops, want int32) {
		t.Helper()
		f := guestFixture{disconnectFirst: drops}
		cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/recovery-30.ps1", "-Mode", mode)
		cmd.Env = f.start(t, store, root, "sm9", response)
		output, err := cmd.CombinedOutput()
		t.Logf("%s: %s", mode, output)
		if err != nil {
			t.Fatal(err)
		}
		f.check(t, want)
		sameFilters()
		sameOther()
		for _, pattern := range []string{".*.tmp", "comments/*.tmp", "comments/*.lock"} {
			if files, err := filepath.Glob(filepath.Join(base, pattern)); err != nil || len(files) != 0 {
				t.Fatalf("stale file: %s", pattern)
			}
		}
		t.Log("unrelated nm9 and text filter unchanged (identity, mtime, bytes), no locks or staging files")
	}
	run("absent", 1, 1)
	sameSettings()
	if _, err := os.Stat(cache); !os.IsNotExist(err) {
		t.Fatal("network failure created a cache")
	}
	write(cache, `{"version":1,"videoID":"sm9","comments":[`)
	sameBroken := unchanged(cache)
	run("denied", 2, 2)
	sameSettings()
	sameBroken()
	t.Log("after exit 2: original readable settings + damaged sm9 unchanged (identity, mtime, bytes)")
	run("recover", 1, 3)
	sameBroken()
	_, values, err := openSettings(root)
	if err != nil || values.VolumePercent != 37 || values.PlaybackRatePercent != 125 ||
		!values.CommentDensityHidden || values.DanmakuFontSize != 31 || values.Offline || values.DanmakuHidden ||
		!slices.Equal(values.RatePresets, []int{75, 100, 125, 150}) {
		t.Fatalf("did not retain settings: %+v, %v", values, err)
	}
	sameSettings = unchanged(settings)
	t.Log("recovered in same process: new rate and previous preferences persisted, damaged sm9 not overwritten")
	// Documented remedy: move the damaged file aside with the player closed.
	backup := filepath.Join(root, "sm9.damaged")
	if err := os.Rename(cache, backup); err != nil {
		t.Fatal(err)
	}
	sameBackup := unchanged(backup)
	run("rebuild", 1, 3)
	sameSettings()
	sameBackup()
	s, err := store.load("sm9")
	if err != nil || len(s.rows) != 2 || s.rows[0].Body != "OK" || s.rows[1].Body != "HIDE" {
		t.Fatalf("could not read new complete cache: %v", err)
	}
	sameCache := unchanged(cache)
	run("restart", 1, 1)
	sameSettings()
	sameBackup()
	sameCache()
	t.Log("restarted: recovered cache and preferences and quarantined corrupt file unchanged")
}

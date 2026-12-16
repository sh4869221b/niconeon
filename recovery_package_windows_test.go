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
	panel := filepath.Join(base, "file-panel.json")
	write(panel, `{"version":1,"visible":false,"width":287,"column":2,"descending":true,"folder":""}`)
	if state, ok := decodePanelState(read(panel)); !ok || state.Width != 287 || !state.Descending {
		t.Fatal("invalid synthetic panel settings")
	}
	posters, _, err := openPosterStore(store)
	if err != nil {
		t.Fatal(err)
	}
	blocked, err := posters.key.identify("sm9", testAnonymous, []string{"184"})
	if err != nil || blocked == "" || posters.save([]posterToken{blocked}) != nil {
		t.Fatal("could not initialize synthetic poster rule")
	}
	sameSettings, sameFilters, sameOther := unchanged(settings), unchanged(filters), unchanged(other)
	samePanel, samePosters := unchanged(panel), unchanged(filepath.Join(base, posterFile))
	rows := `{"body":"OK","vposMs":0,"commands":["ue","yellow","big"]},{"body":"HIDE","vposMs":0,"commands":["ue","cyan","big"]},{"body":"BLOCKED","vposMs":0,"commands":["184","ue","cyan","big"],"userId":"` + testAnonymous + `"}`
	response := guestThreads(strings.Replace(mainThread, liveRow, rows, 1), ownerThread)
	run := func(mode string, drops, want int32) {
		t.Helper()
		f := guestFixture{disconnectFirst: drops, waitOnLastDisconnect: mode == "denied"}
		cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/recovery-30.ps1", "-Mode", mode)
		config, local := root, store
		if mode == "restart" {
			config, local = t.TempDir(), commentCache(t.TempDir())
		}
		cmd.Env = append(f.start(t, local, config, "sm9", response), "E3_PROFILE="+root)
		output, err := cmd.CombinedOutput()
		assertNoPosterIDs(t, output)
		t.Logf("%s: %s", mode, output)
		if err != nil {
			t.Fatal(err)
		}
		f.check(t, want)
		if mode == "restart" {
			checkPosterDefaults(t, config, local)
			t.Log("explicit --profile-dir left both alternative defaults untouched")
		}
		sameFilters()
		sameOther()
		samePanel()
		samePosters()
		for _, pattern := range []string{".*.tmp", "comments/*.tmp", "comments/*.lock"} {
			if files, err := filepath.Glob(filepath.Join(base, pattern)); err != nil || len(files) != 0 {
				t.Fatalf("stale file: %s", pattern)
			}
		}
		t.Log("unrelated nm9, file panel, poster and text filters unchanged (identity, mtime, bytes), no locks or staging files")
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
	s, err := store.loadChecked("sm9", cacheAccess{key: posters.key, allowed: singleProfileFile})
	if err != nil || len(s.rows) != 3 || s.rows[0].Body != "OK" || s.rows[1].Body != "HIDE" ||
		s.rows[2].Body != "BLOCKED" || s.rows[2].poster != blocked {
		t.Fatalf("could not read new complete cache: %v", err)
	}
	sameCache := unchanged(cache)
	run("restart", 1, 1)
	sameSettings()
	sameBackup()
	sameCache()
	t.Log("restarted: recovered cache and preferences and quarantined corrupt file unchanged")
}

// Balance fresh-process ordering and collect frame traces around the same playback point.
func TestWindowsPackagedRecoveryFrameControl(t *testing.T) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		t.Fatal("requires an isolated GitHub-hosted Windows runner")
	}
	for _, mode := range []string{"healthy", "faults", "faults", "healthy"} {
		t.Run(mode, func(t *testing.T) {
			root := t.TempDir()
			store := commentCache(root)
			dir := filepath.Join(root, appName)
			if err := os.MkdirAll(filepath.Join(dir, "comments"), 0700); err != nil {
				t.Fatal(err)
			}
			original := []byte(`{"version":1,"volumePercent":37,"playbackRatePercent":100,"playbackRatePresetsPercent":[75,100,125,150],"danmakuFontSize":31,"commentDensityHidden":true}`)
			path := filepath.Join(dir, "settings.json")
			if err := os.WriteFile(path, original, 0600); err != nil {
				t.Fatal(err)
			}
			f := guestFixture{waitOnFirstRequest: true}
			want := int32(2)
			broken := []byte(`{"version":1,"videoID":"sm9","comments":[`)
			if mode == "faults" {
				f.disconnectFirst, want = 1, 1
				if err := os.WriteFile(cacheFile(store, "sm9"), broken, 0600); err != nil {
					t.Fatal(err)
				}
			}
			cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/recovery-30.ps1", "-Mode", mode)
			cmd.Env = append(f.start(t, store, root, "sm9", emptyThreads), "E3_PROFILE="+root)
			output, err := cmd.CombinedOutput()
			assertNoPosterIDs(t, output)
			t.Logf("%s: %s", mode, output)
			if err != nil {
				t.Fatal(err)
			}
			f.check(t, want)
			if mode == "faults" {
				if b, err := os.ReadFile(path); err != nil || !bytes.Equal(b, original) {
					t.Fatal("changed original settings")
				}
				if b, err := os.ReadFile(cacheFile(store, "sm9")); err != nil || !bytes.Equal(b, broken) {
					t.Fatal("overwrote damaged cache")
				}
			} else {
				if _, s, err := openSettings(root); err != nil || s.PlaybackRatePercent != 150 {
					t.Fatal("control settings not saved")
				}
				if s, err := store.load("sm9"); err != nil || len(s.rows) != 0 {
					t.Fatal("control failed to cache complete zero")
				}
			}
		})
	}
}

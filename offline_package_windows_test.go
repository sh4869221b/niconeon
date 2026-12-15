//go:build windows && amd64 && niconeon_package_test

package main

import (
	"bytes"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

func TestWindowsPackagedOffline(t *testing.T) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		t.Fatal("requires an isolated GitHub-hosted Windows runner")
	}
	t.Run("comment files", testPackagedCommentFiles)
	config := t.TempDir()
	store := commentCache(t.TempDir())
	for _, id := range []string{"sm9", "nm9", "so9"} {
		s := fixtureSnapshot(id, 0, id)
		color := "yellow"
		if id == "nm9" {
			color = "cyan"
		}
		s.rows = []timedComment{}
		if id != "so9" {
			for _, at := range []int64{0, 5000} {
				s.rows = append(s.rows, timedComment{Body: id, VposMs: at, Commands: []string{"ue", color, "big"}})
			}
		}
		if err := store.save(s); err != nil {
			t.Fatal(err)
		}
	}
	mark := fixtureSnapshot("sm13", 0, "MARK")
	mark.rows[0].VposMs = 1
	mark.rows[0].Commands = []string{"ue", "cyan", "big"}
	if err := store.save(mark); err != nil {
		t.Fatal(err)
	}
	read := func(id string) []byte {
		t.Helper()
		data, err := os.ReadFile(cacheFile(store, id))
		if err != nil {
			t.Fatal(err)
		}
		return data
	}
	for id, data := range map[string][]byte{"sm11": []byte("{"), "sm12": read("nm9")} {
		if err := os.WriteFile(cacheFile(store, id), data, 0600); err != nil {
			t.Fatal(err)
		}
	}
	files := make(map[string][]byte)
	for _, id := range []string{"sm9", "nm9", "so9", "sm11", "sm12", "sm13"} {
		files[id] = read(id)
	}

	// A full online response has a different color and count from sm9 on disk.
	live := strings.NewReplacer(`"vposMs":0`, `"vposMs":5000`, "yellow", "cyan").Replace(guestThreads(mainThread, ownerThread))
	for _, tc := range []struct {
		mode          string
		want, hold    int32
		offline, hide bool
	}{
		{"enable", 0, 0, true, true},
		{"restart", 0, 0, true, false},
		{"rewind", 0, 0, true, false},
		{"resume", 2, 0, false, false},
		{"cancelWatch", 1, 1, true, false},
		{"cancelThreads", 2, 2, true, false},
	} {
		fixture := guestFixture{hold: tc.hold}
		cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/offline-smoke.ps1", "-Mode", tc.mode)
		cmd.Env = fixture.start(t, store, config, "sm9", live)
		log, err := cmd.CombinedOutput()
		t.Logf("%s: %s", tc.mode, log)
		fixture.check(t, tc.want)
		if err != nil {
			t.Fatal(err)
		}
		_, settings, err := openSettings(config)
		if err != nil || settings.Offline != tc.offline || settings.DanmakuHidden != tc.hide || settings.rate() != 1.5 {
			t.Fatalf("%s: unexpected persisted settings: %+v (%v)", tc.mode, settings, err)
		}
		if tc.mode == "resume" {
			s, err := store.load("sm9")
			if err != nil || len(s.rows) != 1 || s.rows[0].Body != "LIVE" || s.rows[0].VposMs != 5000 ||
				parseCommentStyle(s.rows[0].Commands).rgb != 0x00ffff {
				t.Fatalf("resumed online request did not refresh sm9: %v", err)
			}
			files["sm9"] = read("sm9")
		}
		entries, err := os.ReadDir(filepath.Dir(cacheFile(store, "sm9")))
		if err != nil || len(entries) != len(files) {
			t.Fatalf("%s: unexpected new file or lock: %v (%v)", tc.mode, entries, err)
		}
		for id, want := range files {
			if !bytes.Equal(read(id), want) {
				t.Fatalf("%s: changed the saved snapshot for %s", tc.mode, id)
			}
		}
	}
}

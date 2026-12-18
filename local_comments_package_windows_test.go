//go:build windows && amd64 && niconeon_package_test

package main

import (
	"bytes"
	"os"
	"os/exec"
	"path/filepath"
	"testing"
)

// Exercise the unmodified EXE through the native dialog. A differently
// colored cached row makes accidental fallback and any write observable.
func TestWindowsPackagedCommentFiles(t *testing.T) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		t.Fatal("requires an isolated GitHub-hosted Windows runner")
	}
	for _, mode := range []string{"density", "densityRetry", "window", "sidecar", "retry", "playback", "limits", "pending"} {
		t.Run(mode, func(t *testing.T) {
			base, config := commentCache(t.TempDir()), t.TempDir()
			snapshot := fixtureSnapshot("sm9", 0, "CACHE")
			snapshot.rows[0].Commands = []string{"ue", "big", "cyan"}
			if err := base.save(snapshot); err != nil {
				t.Fatal(err)
			}
			path := cacheFile(base, "sm9")
			before, err := os.ReadFile(path)
			if err != nil {
				t.Fatal(err)
			}
			store, values, err := openSettings(config)
			if err != nil {
				t.Fatal(err)
			}
			values.Offline = mode != "pending" && mode != "retry" && mode != "densityRetry"
			if mode == "window" {
				values.PlaybackRatePercent = 200
			}
			if err := store.save(values); err != nil {
				t.Fatal(err)
			}
			var fixture guestFixture
			var want int32
			threads := guestThreads(mainThread, ownerThread)
			if mode == "pending" {
				// Hold the synthetic threads request until the file wins.
				fixture.hold, want = 2, 2
			} else if mode == "densityRetry" {
				fixture.beforeThreads, threads, want = waitForGuestReply, emptyThreads, 2
			} else if mode == "retry" {
				// Only the explicit retry may fetch. This partial live reply
				// must not replace the original complete cache.
				threads, want = guestThreads(mainThread), 2
			}
			cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/local-comments-smoke.ps1", "-Mode", mode)
			cmd.Env = fixture.start(t, base, config, "sm9", threads)
			log, err := cmd.CombinedOutput()
			assertNoPosterIDs(t, log)
			t.Logf("%s", log)
			fixture.check(t, want)
			if err != nil {
				t.Fatal(err)
			}
			entries, err := os.ReadDir(filepath.Dir(path))
			if err != nil || len(entries) != 1 {
				t.Fatalf("unexpected comment files: %v (%v)", entries, err)
			}
			if mode == "densityRetry" {
				got, err := base.load("sm9")
				if err != nil || got.rows == nil || len(got.rows) != 0 {
					t.Fatal("retry did not replace the cached peak with an explicit zero")
				}
			} else if after, err := os.ReadFile(path); err != nil || !bytes.Equal(before, after) {
				t.Fatal("file playback changed the public comment cache")
			}
			if mode == "density" {
				_, got, err := openSettings(config)
				if err != nil || !got.CommentDensityHidden || !got.DanmakuHidden || !got.Offline || got.rate() != 2 {
					t.Fatalf("independent density setting not saved: %+v (%v)", got, err)
				}
			}
			if mode != "playback" {
				if _, err := os.Stat(posterPath(base)); !os.IsNotExist(err) {
					t.Fatal("reading a file persisted poster data")
				}
			}
		})
	}
}

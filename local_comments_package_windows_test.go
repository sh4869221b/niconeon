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
func testPackagedCommentFiles(t *testing.T) {
	for _, mode := range []string{"playback", "limits", "pending"} {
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
			values.Offline = mode != "pending"
			if err := store.save(values); err != nil {
				t.Fatal(err)
			}
			var fixture guestFixture
			if mode == "pending" {
				// Hold the synthetic threads request until the file wins.
				fixture.hold = 2
			}
			cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/local-comments-smoke.ps1", "-Mode", mode)
			cmd.Env = fixture.start(t, base, config, "sm9", guestThreads(mainThread, ownerThread))
			log, err := cmd.CombinedOutput()
			assertNoPosterIDs(t, log)
			t.Logf("%s", log)
			fixture.check(t, fixture.hold)
			if err != nil {
				t.Fatal(err)
			}
			entries, err := os.ReadDir(filepath.Dir(path))
			if err != nil || len(entries) != 1 {
				t.Fatalf("unexpected comment files: %v (%v)", entries, err)
			}
			after, err := os.ReadFile(path)
			if err != nil || !bytes.Equal(before, after) {
				t.Fatal("manual selection changed the public comment cache")
			}
			if mode != "playback" {
				if _, err := os.Stat(posterPath(base)); !os.IsNotExist(err) {
					t.Fatal("reading a file persisted poster data")
				}
			}
		})
	}
}

//go:build windows && amd64 && niconeon_package_test

package main

import (
	"crypto/sha256"
	"io/fs"
	"maps"
	"os"
	"os/exec"
	"path/filepath"
	"testing"
	"time"
)

func TestWindowsPackagedDiagnostics(t *testing.T) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		t.Fatal("requires an isolated GitHub-hosted Windows runner")
	}
	root := t.TempDir()
	trial := filepath.Join(root, "PII-TEST-profile@example.invalid")
	writeSettingsFixture(t, filepath.Join(trial, appName, "settings.json"), `{"version":1,"volumePercent":37,"offline":true}`)
	const id = "sm9876543210"
	if err := commentCache(trial).save(fixtureSnapshot(id, 0, "PII-TEST-comment Cookie=fake9876 user@example.invalid")); err != nil {
		t.Fatal(err)
	}
	type snapshot struct {
		hash     [sha256.Size]byte
		modified time.Time
	}
	files := func() map[string]snapshot {
		got := make(map[string]snapshot)
		err := filepath.WalkDir(trial, func(path string, entry fs.DirEntry, err error) error {
			if err != nil || entry.IsDir() {
				return err
			}
			info, err := entry.Info()
			if err != nil {
				return err
			}
			data, err := os.ReadFile(path)
			if err != nil {
				return err
			}
			got[path] = snapshot{sha256.Sum256(data), info.ModTime()}
			return nil
		})
		if err != nil {
			t.Fatal(err)
		}
		return got
	}
	before := files()
	var fixture guestFixture
	cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-STA", "-File", "tools/about-smoke.ps1", "-Trial", trial)
	cmd.Env = append(fixture.start(t, commentCache(t.TempDir()), t.TempDir(), id, ""),
		"USERNAME=PII-TEST-user", "COMPUTERNAME=PII-TEST-computer", "PII_TEST_AUTH=PII-TEST-token")
	log, err := cmd.CombinedOutput()
	t.Logf("%s", log)
	fixture.check(t, 0)
	if err != nil {
		t.Fatal(err)
	}
	if len(before) != 2 || !maps.Equal(before, files()) {
		t.Fatal("displaying and copying diagnostics changed the test profile")
	}
	t.Log("Only the original settings and comment fixture remain, with identical bytes and timestamps")
}

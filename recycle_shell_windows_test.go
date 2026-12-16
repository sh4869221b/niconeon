//go:build windows && amd64

package main

import (
	"crypto/rand"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

func recycleTestDir(t *testing.T) string {
	t.Helper()
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" || os.Getenv("RUNNER_TEMP") == "" {
		t.Skip("Requires an isolated GitHub-hosted Windows runner")
	}
	dir, err := os.MkdirTemp(os.Getenv("RUNNER_TEMP"), "MyGo-bin-")
	if err != nil {
		t.Fatal(err)
	}
	return dir
}

func TestWindowsRecycleRoundTrip(t *testing.T) {
	dir := recycleTestDir(t)
	for _, folder := range []bool{false, true} {
		t.Run(map[bool]string{false: "file", true: "folder"}[folder], func(t *testing.T) {
			name := "MyGo-" + rand.Text()
			src := filepath.Join(dir, name)
			data := src
			if folder {
				if err := os.Mkdir(src, 0700); err != nil {
					t.Fatal(err)
				}
				data = filepath.Join(src, rand.Text())
			}
			if err := os.WriteFile(data, []byte(name), 0600); err != nil {
				t.Fatal(err)
			}
			id, err := profileIdentity(src)
			if err != nil {
				t.Fatal(err)
			}
			row := listedFixture(t, src)
			dst, err := recycleOne(t.Context(), row, nil)
			_, originalErr := os.Lstat(src)
			if err != nil {
				t.Fatalf("%v (original present=%t)", err, originalErr == nil)
			}
			if !os.IsNotExist(originalErr) || !strings.HasPrefix(strings.ToUpper(dst), strings.ToUpper(src[:3])+`$RECYCLE.BIN\`) {
				t.Fatalf("original present=%t, destination is a physical path=%t", originalErr == nil, dst != "")
			}
			now, err := profileIdentity(dst)
			if err != nil || !os.SameFile(now, id) {
				t.Fatal("did not find original file ID in bin")
			}
			t.Log("RecycleItem returned the original file ID in the Recycle Bin")
			out, err := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/restore-recycle-fixture.ps1", src, dst).CombinedOutput()
			if err != nil {
				t.Fatalf("restore: %v %s", err, out)
			}
			restored, err := profileIdentity(src)
			if err != nil || !os.SameFile(restored, id) {
				t.Fatal("identity mismatch after restore")
			}
			if payload, err := os.ReadFile(data); err != nil || string(payload) != name {
				t.Fatal("data mismatch after restore")
			}
			t.Log("restored with the same file ID and payload")
		})
	}
}

func listedFixture(t *testing.T, path string) folderEntry {
	t.Helper()
	rows, err := readFolder(t.Context(), filepath.Dir(path), openLocalFolder)
	if err != nil {
		t.Fatal(err)
	}
	for _, row := range rows {
		if row.path == path {
			return row
		}
	}
	t.Fatal("missing fixture")
	return folderEntry{}
}

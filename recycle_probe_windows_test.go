//go:build windows && amd64 && niconeon_fixture_probe

package main

import (
	"context"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"testing"
	"time"
)

func TestRecycleFixtureSnapshot(t *testing.T) {
	if os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		t.Skip()
	}
	t.Setenv("TMP", os.Getenv("RUNNER_TEMP"))
	t.Setenv("TEMP", os.Getenv("RUNNER_TEMP"))
	ctx := context.Background()
	probe := func(root string) bool {
		rows, err := readFolder(ctx, root, os.Open)
		if err != nil {
			t.Fatal(err)
		}
		for _, e := range rows {
			if !e.dir || !strings.HasPrefix(e.name, "MyGo-A-") {
				continue
			}
			f, err := openBinPath(e.path, fileReadAttributes, shareRW|syscall.FILE_SHARE_DELETE)
			if err != nil {
				t.Fatalf("fixture %s: %v", e.path, err)
			}
			defer f.Close()
			i, err := f.Stat()
			if err != nil {
				t.Fatal(err)
			}
			tree := checkRecycleFolder(ctx, e.path, e.info)
			match := matchesEntry(f, e)
			if !match || tree != nil || strings.HasPrefix(filepath.Base(root), "Recycle-") {
				t.Logf("fixture %s listed=%d opened=%d difference=%v identity=%v directory=%v matches=%v subtree=%v", e.name, e.modified.UnixNano(), i.ModTime().UnixNano(), i.ModTime().Sub(e.modified), os.SameFile(i, e.info), i.IsDir(), match, tree)
			}
			return match && tree == nil
		}
		t.Fatal("fixture missing")
		return false
	}
	if root := os.Getenv("NICONEON_RECYCLE_FIXTURE"); root != "" {
		rel, err := filepath.Rel(os.Getenv("RUNNER_TEMP"), root)
		if err != nil || !filepath.IsLocal(rel) || !strings.HasPrefix(filepath.Base(root), "Recycle-") {
			t.Fatal("unexpected fixture")
		}
		probe(root)
	}
	for _, variant := range []string{"original", "staged", "explicit"} {
		for _, delay := range []time.Duration{0, 20 * time.Millisecond} {
			ok := 0
			for i := 0; i < 10; i++ {
				root := t.TempDir()
				path := filepath.Join(root, "MyGo-A-"+variant)
				build := path
				if variant == "staged" {
					build = filepath.Join(root, "Staging")
				}
				if err := os.Mkdir(build, 0700); err != nil {
					t.Fatal(err)
				}
				time.Sleep(delay)
				if err := os.Mkdir(filepath.Join(build, "Child"), 0700); err != nil {
					t.Fatal(err)
				}
				if err := os.WriteFile(filepath.Join(build, "Child", "payload.mp4"), []byte{1}, 0600); err != nil {
					t.Fatal(err)
				}
				if variant == "staged" {
					if err := os.Rename(build, path); err != nil {
						t.Fatal(err)
					}
				}
				if variant == "explicit" {
					if err := os.Chtimes(path, time.Unix(1700000000, 0), time.Unix(1700000000, 0)); err != nil {
						t.Fatal(err)
					}
				}
				if probe(root) {
					ok++
				}
			}
			t.Logf("comparison %s with %v delay: %d/10 matches", variant, delay, ok)
		}
	}
}

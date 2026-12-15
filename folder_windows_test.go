//go:build windows && amd64

package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestWindowsLocalFolders(t *testing.T) {
	for _, path := range []string{
		"relative", "C:relative", "C:\\dir:ads", "C:\\a\\..\\b", "C:\\NUL",
		"\\\\server\\share", "\\\\?\\C:\\folder", "\\\\.\\pipe", "https://example.invalid/",
	} {
		if _, err := openLocalFolder(path); err != errLocalFolder {
			t.Errorf("unexpected result for %q: %v", path, err)
		}
	}
	dir := t.TempDir()
	drive := filepath.VolumeName(dir) + "\\"
	root, err := openLocalFolder(drive)
	if err != nil {
		t.Fatal(err)
	}
	root.Close()
	// Exercise a real path beyond MAX_PATH with no device prefix in the UI.
	for len([]rune(dir)) <= 260 {
		dir = filepath.Join(dir, strings.Repeat("長い名前", 12))
		if err := os.Mkdir(dir, 0700); err != nil {
			t.Fatal(err)
		}
	}
	path := filepath.Join(dir, "日本語 #01.mp4")
	if err := os.WriteFile(path, []byte("sample"), 0600); err != nil {
		t.Fatal(err)
	}
	rows, err := readFolder(t.Context(), dir, openLocalFolder)
	if err != nil || len(rows) != 1 || rows[0].path != path || rows[0].size != 6 {
		t.Fatalf("long local path: %v %v", rows, err)
	}
}

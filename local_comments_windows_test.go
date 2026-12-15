//go:build windows && amd64

package main

import (
	"os"
	"syscall"
	"testing"
)

func TestWindowsLocalCommentPaths(t *testing.T) {
	files := commentFileSource{open: openCommentFile}
	for _, path := range []string{
		`relative.json`, `C:relative.json`, `https://example.invalid/a.json`, `\\server\share\a.json`,
		`\\?\C:\a.json`, `\\.\pipe\a.json`, `C:\a:stream.json`, `C:\dir\..\a.json`, `C:\NUL.json`,
	} {
		if _, _, err := files.read(t.Context(), path, ""); err != errCommentFilePath {
			t.Errorf("accepted a non-local or ambiguous path %q: %v", path, err)
		}
	}
	path := writeComments(t, "日本語 [SM9].comments.json", `[{"body":"ok","vposMs":0}]`)
	rows, matched, err := files.read(t.Context(), path, "sm9")
	if err != nil || !matched || len(rows) != 1 {
		t.Fatalf("failed to open a local file: %v", err)
	}
	name, err := syscall.UTF16PtrFromString(path)
	if err != nil {
		t.Fatal(err)
	}
	h, err := syscall.CreateFile(name, syscall.GENERIC_READ, 0, nil, syscall.OPEN_EXISTING, syscall.FILE_ATTRIBUTE_NORMAL, 0)
	if err != nil {
		t.Fatal(err)
	}
	defer syscall.CloseHandle(h)
	if _, _, err := files.read(t.Context(), path, "sm9"); err != errCommentFileRead {
		t.Fatalf("locked file: %v", err)
	}
	if _, _, err := files.read(t.Context(), path+".missing.json", "sm9"); err != errCommentFileMissing {
		t.Fatalf("missing file: %v", err)
	}
	dir := path + ".dir.json"
	if err := os.Mkdir(dir, 0700); err != nil {
		t.Fatal(err)
	}
	if _, _, err := files.read(t.Context(), dir, "sm9"); err != errCommentFileRead {
		t.Fatalf("directory: %v", err)
	}
}

package profilefs

import (
	"errors"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"testing/iotest"
)

func TestReadDoesNotCreateProfile(t *testing.T) {
	dir := t.TempDir()
	if root, err := Open(dir, false, "player", "comments"); !errors.Is(err, os.ErrNotExist) {
		if root != nil {
			root.Close()
		}
		t.Fatalf("read returned %v", err)
	}
	if _, err := os.Stat(filepath.Join(dir, "player")); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("read made a directory: %v", err)
	}
	if err := os.WriteFile(filepath.Join(dir, "player"), []byte("untouched"), 0600); err != nil {
		t.Fatal(err)
	}
	if root, err := Open(dir, true, "player", "comments"); err == nil {
		root.Close()
		t.Fatal("overwrote a file in the path")
	}
}

func TestStagingDoesNotPublishOrClobber(t *testing.T) {
	root, err := Open(t.TempDir(), true, "player", "comments")
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	tmp, err := Stage(root, []byte("new"))
	if err != nil {
		t.Fatal(err)
	}
	defer root.Remove(tmp)
	const name = "sample.json"
	if _, err := root.Stat(name); !errors.Is(err, os.ErrNotExist) {
		t.Fatal(err)
	}
	if err := root.WriteFile(name, []byte("first"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := Publish(root, tmp, name, true); err == nil {
		t.Fatal("concurrent first writer was overwritten")
	}
	if got, err := root.ReadFile(name); err != nil || string(got) != "first" {
		t.Fatal(string(got), err)
	}
	if err := Publish(root, tmp, name, false); err != nil {
		t.Fatal(err)
	}
	if got, err := root.ReadFile(name); err != nil || string(got) != "new" {
		t.Fatal(string(got), err)
	}
}

func TestExclusiveProfileLock(t *testing.T) {
	root, err := Open(t.TempDir(), true, "player")
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	first, err := Lock(root, "history.lock")
	if err != nil {
		t.Fatal(err)
	}
	defer first.Close()
	defer root.Remove("history.lock")
	if second, err := Lock(root, "history.lock"); err == nil {
		second.Close()
		t.Fatal("second writer acquired lock")
	}
	other, err := Lock(root, "panel.lock")
	if err != nil {
		t.Fatal(err)
	}
	defer other.Close()
	defer root.Remove("panel.lock")
}

func TestFailedReadLeavesNoStagingFile(t *testing.T) {
	dir := t.TempDir()
	root, err := Open(dir, false)
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	src := io.MultiReader(strings.NewReader("partial"), iotest.ErrReader(io.ErrUnexpectedEOF))
	if name, err := StageReader(root, src); name != "" || !errors.Is(err, io.ErrUnexpectedEOF) {
		t.Fatalf("staged %q after failure: %v", name, err)
	}
	if entries, err := os.ReadDir(dir); err != nil || len(entries) != 0 {
		t.Fatalf("left partial files: %v, %v", entries, err)
	}
}

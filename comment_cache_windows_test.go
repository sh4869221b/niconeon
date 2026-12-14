package main

import (
	"errors"
	"os"
	"testing"
)

func TestCommentCacheWindowsLockClose(t *testing.T) {
	root, err := os.OpenRoot(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	const name = "sm9.lock"
	// Exercise the kernel's close behavior without the ordinary Remove.
	for range 2 {
		lock, err := openCommentCacheLock(root, name)
		if err != nil {
			t.Fatal(err)
		}
		if err := lock.Close(); err != nil {
			t.Fatal(err)
		}
		if _, err := root.Lstat(name); !errors.Is(err, os.ErrNotExist) {
			t.Fatalf("lock survived close: %v", err)
		}
	}
}

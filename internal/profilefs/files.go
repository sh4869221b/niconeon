// Package profilefs owns the directory and publication primitives shared
// by the local profile stores. Callers decide what can be read or replaced.
package profilefs

import (
	"bytes"
	"crypto/rand"
	"errors"
	"io"
	"os"
	"path/filepath"
	"runtime"
	"strings"
)

// Open walks individual directory components beneath the selected root.
// The caller closes the returned handle. A read never creates a directory.
func Open(path string, create bool, dirs ...string) (*os.Root, error) {
	if !filepath.IsAbs(path) || strings.HasPrefix(filepath.ToSlash(path), "//") ||
		strings.Contains(path[len(filepath.VolumeName(path)):], ":") {
		return nil, os.ErrInvalid
	}
	root, err := os.OpenRoot(path)
	if err != nil {
		return nil, err
	}
	for _, dir := range dirs {
		if create {
			if err := root.Mkdir(dir, 0700); err != nil && !errors.Is(err, os.ErrExist) {
				root.Close()
				return nil, err
			}
		}
		info, err := root.Lstat(dir)
		if err != nil || !info.IsDir() {
			root.Close()
			if err == nil {
				err = os.ErrInvalid
			}
			return nil, err
		}
		next, err := root.OpenRoot(dir)
		root.Close()
		if err != nil {
			return nil, err
		}
		root = next
	}
	return root, nil
}

// Lock takes an exclusive file lock. The owner removes the lock file before
// closing its handle. The caller decides whether and when to retry.
func Lock(root *os.Root, name string) (*os.File, error) {
	flags := os.O_CREATE | os.O_EXCL | os.O_WRONLY
	if runtime.GOOS == "windows" {
		// Go 1.27 supports this on Root.OpenFile (TestRootOpenFileDeleteOnClose).
		// The kernel can release the lock even if the process is terminated.
		const fileFlagDeleteOnClose = 0x04000000
		flags |= fileFlagDeleteOnClose
	}
	return root.OpenFile(name, flags, 0600)
}

// Stage writes and syncs a temporary file next to its destination. The
// caller removes its temporary name even after successful publication.
func Stage(root *os.Root, data []byte) (string, error) {
	return StageReader(root, bytes.NewReader(data))
}

// StageReader stages a stream with the same write, sync and cleanup
// guarantees as Stage. A partial read never leaves a publishable name.
func StageReader(root *os.Root, src io.Reader) (string, error) {
	tmp := "." + rand.Text() + ".tmp"
	f, err := root.OpenFile(tmp, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0600)
	if err != nil {
		return "", err
	}
	_, err = io.Copy(f, src)
	if err == nil {
		err = f.Sync()
	}
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		root.Remove(tmp)
		return "", err
	}
	return tmp, nil
}

// Publish creates without overwriting a concurrent first writer. Callers
// replacing a previous version check it under their own document lock.
func Publish(root *os.Root, tmp, name string, create bool) error {
	if create {
		return root.Link(tmp, name)
	}
	return root.Rename(tmp, name)
}

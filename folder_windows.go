//go:build windows && amd64

package main

import (
	"os"
	"path/filepath"
)

// Start at a local drive root, including when the folder came from the
// player or the picker. Never follow a junction out to a network share.
func openLocalFolder(path string) (*os.File, error) {
	path = filepath.FromSlash(path)
	if len(path) < 3 || len(filepath.VolumeName(path)) != 2 || path[2] != '\\' ||
		!((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) ||
		len(path) > 3 && !validProfilePath(path) || !localDrive(path[:3]) {
		return nil, errLocalFolder
	}
	if len(path) == 3 {
		return os.Open(path)
	}
	return os.OpenInRoot(path[:3], path[3:])
}

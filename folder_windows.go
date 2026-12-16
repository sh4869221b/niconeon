//go:build windows && amd64

package main

import (
	"os"
	"path/filepath"
)

// Syntax only. Checking the drive can involve a removable device and
// belongs on the folder worker, never on the settings or frame path.
func validFolderPath(path string) bool {
	if len(path) == 3 {
		return path[1:] == `:\` && (path[0] >= 'A' && path[0] <= 'Z' || path[0] >= 'a' && path[0] <= 'z')
	}
	return validProfilePath(path) && filepath.Clean(path) == path
}

// Start at a local drive root, including when the folder came from the
// player or the picker. Never follow a junction out to a network share.
func openLocalFolder(path string) (*os.File, error) {
	path = filepath.FromSlash(path)
	if !validFolderPath(path) || !localDrive(path[:3]) {
		return nil, errLocalFolder
	}
	if len(path) == 3 {
		return os.Open(path)
	}
	return os.OpenInRoot(path[:3], path[3:])
}

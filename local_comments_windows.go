//go:build windows && amd64

package main

import (
	"os"
	"path/filepath"
	"syscall"
)

// The picker supplies an absolute path. Reject UNC, device paths, alternate
// data streams and mapped drives before opening anything. Resolve from the
// local volume root so a junction cannot redirect a read to a share.
func openCommentFile(path string) (*os.File, error) {
	path = filepath.FromSlash(path)
	if !validProfilePath(path) || !localDrive(path[:3]) {
		return nil, errCommentFilePath
	}
	root, err := os.OpenRoot(path[:3])
	if err != nil {
		return nil, err
	}
	defer root.Close()
	const fileFlagOpenNoRecall = 0x00100000
	const fileAttributeOffline = 0x00001000
	f, err := root.OpenFile(path[3:], os.O_RDONLY|syscall.FILE_FLAG_OPEN_REPARSE_POINT|fileFlagOpenNoRecall, 0)
	if err != nil {
		return nil, err
	}
	var info syscall.ByHandleFileInformation
	if syscall.GetFileInformationByHandle(syscall.Handle(f.Fd()), &info) != nil ||
		info.FileAttributes&(syscall.FILE_ATTRIBUTE_REPARSE_POINT|fileAttributeOffline) != 0 {
		f.Close()
		return nil, errCommentFilePath
	}
	return f, nil
}

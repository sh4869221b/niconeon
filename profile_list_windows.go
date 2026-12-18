//go:build windows && amd64

package main

import (
	"bytes"
	"errors"
	"fmt"
	"os"
	"strings"
	"syscall"

	"github.com/sh4869221b/niconico-mygo-shared/bounded"
)

// Both local lists use the same profile checks and atomic file publication.
// Their documents, locks and writers are independent.
type profileListFile struct {
	base        commentCache
	scope, name string
	limit       int64
	original    []byte
}

// Bind the document to a physical local directory, not to a drive letter
// or path spelling. A copy in a second profile must not reuse the key.
func profileScope(dir string) (string, error) {
	if !validProfilePath(dir) || !localDrive(dir[:3]) {
		return "", errProfileDir
	}
	f, err := os.OpenFile(dir, os.O_RDONLY|syscall.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if err != nil {
		return "", err
	}
	defer f.Close()
	var info syscall.ByHandleFileInformation
	if syscall.GetFileInformationByHandle(syscall.Handle(f.Fd()), &info) != nil ||
		info.FileAttributes&syscall.FILE_ATTRIBUTE_DIRECTORY == 0 ||
		info.FileAttributes&syscall.FILE_ATTRIBUTE_REPARSE_POINT != 0 {
		return "", errProfileDir
	}
	return fmt.Sprintf("%08x%08x%08x", info.VolumeSerialNumber, info.FileIndexHigh, info.FileIndexLow), nil
}

func (s *profileListFile) read(root *os.Root) ([]byte, error) {
	info, err := root.Lstat(s.name)
	if errors.Is(err, os.ErrNotExist) {
		return nil, nil
	}
	if err != nil || !info.Mode().IsRegular() || info.Size() <= 0 || info.Size() > s.limit {
		return nil, errProfileDir
	}
	f, err := root.Open(s.name)
	if err != nil {
		return nil, errProfileDir
	}
	defer f.Close()
	if !singleProfileFile(f) {
		return nil, errProfileDir
	}
	data, err := bounded.Read(f, info.Size(), s.limit)
	if err != nil || int64(len(data)) != info.Size() {
		return nil, errProfileDir
	}
	return data, nil
}

func openProfileList(base commentCache, name string, limit int64) (*profileListFile, error) {
	scope, err := profileScope(string(base))
	if err != nil {
		return nil, err
	}
	s := &profileListFile{base: base, scope: scope, name: name, limit: limit}
	root, err := base.openDirs(false, appName)
	if err == nil {
		defer root.Close()
		s.original, err = s.read(root)
	} else if errors.Is(err, os.ErrNotExist) {
		err = nil // No application directory on a first launch.
	}
	if err != nil {
		return nil, err
	}
	return s, nil
}

// With nil data just recheck the profile and current contents. A writer
// holds its own file's lock from the comparison through publication.
func (s *profileListFile) commit(create bool, data []byte) error {
	if data != nil && (len(data) == 0 || int64(len(data)) > s.limit) {
		return os.ErrInvalid
	}
	if scope, err := profileScope(string(s.base)); err != nil || scope != s.scope {
		return errProfileDir
	}
	root, err := s.base.openDirs(create, appName)
	if err != nil {
		return err
	}
	defer root.Close()
	write := data != nil
	if write {
		name := strings.TrimSuffix(s.name, ".json") + ".lock"
		lock, err := openCommentCacheLock(root, name)
		if err != nil {
			return err
		}
		defer lock.Close()
		defer root.Remove(name)
	}
	current, err := s.read(root)
	if err != nil || !bytes.Equal(current, s.original) {
		return errProfileDir
	}
	if !write {
		return nil
	}
	tmp, err := stageProfileFile(root, data)
	if err != nil {
		return err
	}
	defer root.Remove(tmp)
	if s.original == nil {
		err = root.Link(tmp, s.name)
	} else {
		err = root.Rename(tmp, s.name)
	}
	if err == nil {
		s.original = data
	}
	return err
}

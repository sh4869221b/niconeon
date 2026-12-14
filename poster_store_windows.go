//go:build windows && amd64

package main

import (
	"bytes"
	json "encoding/json/v2"
	"errors"
	"fmt"
	"os"
	"sync"
	"syscall"
)

const (
	posterFile        = "ng-users.json"
	maxPosterFileSize = 160 << 10
)

// Keep the key and list together. No account number, comment, video name,
// video ID or extra profile path is needed to manage the list.
type posterDocument struct {
	Version int           `json:"version"`
	Key     []byte        `json:"key"`
	Blocked []posterToken `json:"blocked"`
	MAC     string        `json:"hmacSha256,omitzero"`
}

type posterStore struct {
	base     commentCache
	scope    string
	key      posterKey  // immutable after open
	mu       sync.Mutex // the cache writer can be publishing the first key during an edit
	original []byte
}

// Bind the document to a physical local directory, not to a drive letter
// or path spelling. A copy in a second profile must not reuse the key.
func posterScope(dir string) (string, error) {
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

func (s *posterStore) encode(entries []posterToken) ([]byte, error) {
	if s.key == (posterKey{}) || !validBlockedPosters(entries) {
		return nil, errPosterData
	}
	doc := posterDocument{Version: 1, Key: s.key[:], Blocked: entries}
	data, err := json.Marshal(doc)
	if err != nil {
		return nil, errPosterData
	}
	doc.MAC = s.key.mac("ng-users/v1/"+s.scope, data)
	return json.Marshal(doc)
}

func readPosterFile(root *os.Root) ([]byte, error) {
	info, err := root.Lstat(posterFile)
	if errors.Is(err, os.ErrNotExist) {
		return nil, nil
	}
	if err != nil || !info.Mode().IsRegular() || info.Size() <= 0 || info.Size() > maxPosterFileSize {
		return nil, errPosterData
	}
	f, err := root.Open(posterFile)
	if err != nil {
		return nil, errPosterData
	}
	defer f.Close()
	if !singleProfileFile(f) {
		return nil, errPosterData
	}
	data, err := readBounded(f, info.Size(), maxPosterFileSize)
	if err != nil || int64(len(data)) != info.Size() {
		return nil, errPosterData
	}
	return data, nil
}

func openPosterStore(base commentCache) (*posterStore, []posterToken, error) {
	scope, err := posterScope(string(base))
	if err != nil {
		return nil, nil, err
	}
	s := &posterStore{base: base, scope: scope}
	root, err := base.openDirs(false, appName)
	if err == nil {
		defer root.Close()
		s.original, err = readPosterFile(root)
	} else if errors.Is(err, os.ErrNotExist) {
		err = nil // No application directory on a first launch.
	}
	if err != nil {
		return nil, nil, err
	}
	if s.original == nil {
		// Persist only for an accepted, identifiable snapshot or an edit.
		s.key = newPosterKey()
		return s, nil, nil
	}
	var doc posterDocument
	if json.Unmarshal(s.original, &doc, json.RejectUnknownMembers(true)) != nil ||
		len(doc.Key) != len(s.key) || doc.Blocked == nil {
		return nil, nil, errPosterData
	}
	copy(s.key[:], doc.Key)
	want, err := s.encode(doc.Blocked)
	if err != nil || !bytes.Equal(want, s.original) {
		return nil, nil, errPosterData
	}
	return s, doc.Blocked, nil
}

func (s *posterStore) save(entries []posterToken) error {
	return s.commit(true, &entries)
}

func (s *posterStore) prepare(needsKey bool) error {
	return s.commit(needsKey, nil)
}

// A nil edit checks an existing file, creating it only if a snapshot
// needs a first key. Never regenerate a damaged or externally changed file.
func (s *posterStore) commit(needsKey bool, edit *[]posterToken) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if scope, err := posterScope(string(s.base)); err != nil || scope != s.scope {
		return errProfileDir
	}
	root, err := s.base.openDirs(needsKey, appName)
	if err != nil {
		return err
	}
	defer root.Close()
	write := edit != nil || needsKey && s.original == nil
	if write {
		const name = "ng-users.lock"
		lock, err := openCommentCacheLock(root, name)
		if err != nil {
			return err
		}
		defer lock.Close()
		defer root.Remove(name)
	}
	current, err := readPosterFile(root)
	if err != nil || !bytes.Equal(current, s.original) {
		return errPosterData
	}
	if !write {
		return nil
	}
	var users []posterToken
	if edit != nil {
		users = *edit
	}
	data, err := s.encode(users)
	if err != nil {
		return err
	}
	tmp, err := stageProfileFile(root, data)
	if err != nil {
		return err
	}
	defer root.Remove(tmp)
	if s.original == nil {
		err = root.Link(tmp, posterFile)
	} else {
		err = root.Rename(tmp, posterFile)
	}
	if err == nil {
		s.original = data
	}
	return err
}

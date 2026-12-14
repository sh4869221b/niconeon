//go:build windows && amd64

package main

import (
	"bytes"
	json "encoding/json/v2"
	"sync"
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
	file *profileListFile
	key  posterKey  // immutable after open
	mu   sync.Mutex // the cache writer can be publishing the first key during an edit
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
	doc.MAC = s.key.mac("ng-users/v1/"+s.file.scope, data)
	return json.Marshal(doc)
}

func openPosterStore(base commentCache) (*posterStore, []posterToken, error) {
	file, err := openProfileList(base, posterFile, maxPosterFileSize)
	if err != nil {
		return nil, nil, err
	}
	s := &posterStore{file: file}
	if s.file.original == nil {
		// Persist only for an accepted, identifiable snapshot or an edit.
		s.key = newPosterKey()
		return s, nil, nil
	}
	var doc posterDocument
	if json.Unmarshal(s.file.original, &doc, json.RejectUnknownMembers(true)) != nil ||
		len(doc.Key) != len(s.key) || doc.Blocked == nil {
		return nil, nil, errPosterData
	}
	copy(s.key[:], doc.Key)
	want, err := s.encode(doc.Blocked)
	if err != nil || !bytes.Equal(want, s.file.original) {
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
	if edit == nil && (!needsKey || s.file.original != nil) {
		return s.file.commit(needsKey, nil)
	}
	var users []posterToken
	if edit != nil {
		users = *edit
	}
	data, err := s.encode(users)
	if err != nil {
		return err
	}
	return s.file.commit(needsKey, data)
}

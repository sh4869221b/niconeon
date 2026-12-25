package main

import (
	"bytes"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/json/jsontext"
	json "encoding/json/v2"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"time"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconico-mygo-shared/bounded"
	"github.com/sh4869221b/niconico-mygo-shared/commenttext"
)

const (
	commentCacheVersion = 1
	posterCacheVersion  = 2
	historyCacheVersion = 3
	// Allow room for the schema and normalized commands in addition to
	// the text from the bounded guest response.
	maxCommentCacheSize = 2 * streamResponseLimit
)

var errHistoryBytes = errors.New("履歴の上限（16 MiB）を超えるため、更新しませんでした")

var errInvalidCommentCache = errors.New("invalid or unsupported comment cache")

// This is the entire handoff to disk. No video path, headers, watch data,
// thread keys, user IDs, or unrecognized commands belong in a cache file.
type commentSnapshot struct {
	id        string
	fetchedAt time.Time
	rows      []timedComment
}

type cacheDocument struct {
	Version   int       `json:"version"`
	VideoID   string    `json:"videoId"`
	FetchedAt time.Time `json:"fetchedAt"`
	Comments  cacheRows `json:"comments"`
	SHA256    string    `json:"sha256,omitzero"`
	PosterMAC string    `json:"hmacSha256,omitzero"`
}

type cacheRows []cacheRow

type cacheRow struct {
	Body     string         `json:"body"`
	VposMs   int64          `json:"vposMs"`
	Commands [3]string      `json:"commands"`
	Poster   posterToken    `json:"poster,omitzero"`
	Origin   *commentOrigin `json:"origin,omitzero"`
}

// Bound the row count during decoding, including for a file full of tiny
// invalid records. An explicit [] is different from null or a missing field.
func (rows *cacheRows) UnmarshalJSONFrom(d *jsontext.Decoder) error {
	seen := *rows != nil
	*rows = cacheRows{}
	return commentArray(d, &seen, func() error {
		if len(*rows) >= nativeCommentLimit {
			return errInvalidCommentCache
		}
		var row cacheRow
		if err := json.UnmarshalDecode(d, &row); err != nil {
			return err
		}
		*rows = append(*rows, row)
		return nil
	})
}

func cacheCommands(commands []string) [3]string {
	style := parseCommentStyle(commands)
	position := [...]string{"naka", "ue", "shita"}[style.Position]
	size := "medium"
	switch style.Size {
	case 15:
		size = "small"
	case 38:
		size = "big"
	}
	return [3]string{position, size, fmt.Sprintf("#%06x", style.RGB)}
}

func (s commentSnapshot) hasPosters() bool {
	for i := range s.rows {
		if s.rows[i].poster != "" {
			return true
		}
	}
	return false
}

func (s commentSnapshot) encode(key posterKey) ([]byte, error) {
	return s.encodeFor(key, false)
}

func (s commentSnapshot) encodeFor(key posterKey, history bool) ([]byte, error) {
	if !mediafile.ValidID(s.id) || s.fetchedAt.Unix() <= 0 || s.fetchedAt.After(time.Now()) ||
		s.rows == nil || len(s.rows) > nativeCommentLimit {
		return nil, errInvalidCommentCache
	}
	doc := cacheDocument{
		Version: commentCacheVersion, VideoID: s.id, FetchedAt: s.fetchedAt.UTC(),
		Comments: make(cacheRows, len(s.rows)),
	}
	var seen map[string]bool
	if history {
		if key == (posterKey{}) || len(s.rows) == 0 {
			return nil, errInvalidCommentCache
		}
		doc.Version = historyCacheVersion
		seen = make(map[string]bool, len(s.rows))
	}
	var previous int64
	var size int
	for i, row := range s.rows {
		size += len(row.Body)
		if history && size > maxCommentCacheSize {
			return nil, errHistoryBytes
		}
		if size > maxCommentCacheSize || row.Body == "" || commenttext.List(row.Body) != row.Body ||
			row.VposMs < previous || row.VposMs > 86_400_000 {
			return nil, errInvalidCommentCache
		}
		previous = row.VposMs
		c := &doc.Comments[i]
		if row.poster != "" {
			if key == (posterKey{}) || !validPosterToken.MatchString(string(row.poster)) {
				return nil, errInvalidCommentCache
			}
			if !history {
				doc.Version = posterCacheVersion
			}
			c.Poster = row.poster
		}
		if history {
			if !row.origin.valid() || seen[row.origin.Key] {
				return nil, errInvalidCommentCache
			}
			seen[row.origin.Key] = true
			c.Origin = row.origin
		}
		c.Body, c.VposMs, c.Commands = row.Body, row.VposMs, cacheCommands(row.Commands)
	}
	data, err := json.Marshal(doc)
	if err != nil {
		return nil, errInvalidCommentCache
	}
	if history {
		doc.PosterMAC = key.mac("comments/history/v3", data)
	} else if doc.Version == posterCacheVersion {
		// Bind both the tokens and their rows to this profile. A missing
		// or different key must never reinterpret or replace a v2 file.
		doc.PosterMAC = key.mac("comments/v2", data)
	} else {
		doc.SHA256 = fmt.Sprintf("%x", sha256.Sum256(data))
	}
	data, err = json.Marshal(doc)
	if history && len(data) > maxCommentCacheSize {
		return nil, errHistoryBytes
	}
	if err != nil || len(data) > maxCommentCacheSize {
		return nil, errInvalidCommentCache
	}
	return data, nil
}

func decodeCommentCache(id string, data []byte, key posterKey) (commentSnapshot, error) {
	return decodeCacheFor(id, data, key, false)
}

func decodeCacheFor(id string, data []byte, key posterKey, history bool) (commentSnapshot, error) {
	var doc cacheDocument
	if len(data) > maxCommentCacheSize || json.Unmarshal(data, &doc, json.RejectUnknownMembers(true)) != nil ||
		doc.VideoID != id || doc.Comments == nil {
		return commentSnapshot{}, errInvalidCommentCache
	}
	s := commentSnapshot{id, doc.FetchedAt, make([]timedComment, len(doc.Comments))}
	for i, c := range doc.Comments {
		s.rows[i] = timedComment{Body: c.Body, VposMs: c.VposMs, Commands: c.Commands[:], poster: c.Poster, origin: c.Origin}
	}
	// Recreate the exact encoding for this store. This checks the digest and catches
	// missing or null scalar fields that would otherwise decode as zero.
	want, err := s.encodeFor(key, history)
	if err != nil || !bytes.Equal(data, want) {
		return commentSnapshot{}, errInvalidCommentCache
	}
	return s, nil
}

// The base is os.UserCacheDir by default, or the explicit trial directory.
type commentCache string

type cacheAccess struct {
	history  bool
	previous time.Time // history revision used for this merge, zero for a new file
	key      posterKey
	allowed  func(*os.File) bool
	prepare  func(bool) error // verify profile and persist its key before publishing
}

func (base commentCache) open(id string, create bool) (*os.Root, error) {
	if !mediafile.ValidID(id) {
		return nil, errInvalidID
	}
	return base.openDirs(create, appName, "comments")
}

func (base commentCache) openDirs(create bool, dirs ...string) (*os.Root, error) {
	path := string(base)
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

func (base commentCache) load(id string) (commentSnapshot, error) {
	return base.loadChecked(id, cacheAccess{})
}

func (base commentCache) loadChecked(id string, access cacheAccess) (commentSnapshot, error) {
	root, err := base.open(id, false)
	if err != nil {
		return commentSnapshot{}, err
	}
	defer root.Close()
	return readCommentCache(root, id, access)
}

func (a cacheAccess) filename(id string) string {
	if a.history {
		return id + ".history.json"
	}
	return id + ".json"
}

func readCommentCache(root *os.Root, id string, access cacheAccess) (commentSnapshot, error) {
	name := access.filename(id)
	info, err := root.Lstat(name)
	if err != nil {
		return commentSnapshot{}, err
	}
	if !info.Mode().IsRegular() || info.Size() <= 0 || info.Size() > maxCommentCacheSize {
		return commentSnapshot{}, errInvalidCommentCache
	}
	f, err := root.Open(name)
	if err != nil {
		return commentSnapshot{}, err
	}
	defer f.Close()
	if access.allowed != nil && !access.allowed(f) {
		return commentSnapshot{}, errInvalidCommentCache
	}
	// Another player may have replaced the old entry between Lstat and
	// Open. Read the complete file referenced by this handle.
	info, err = f.Stat()
	if err != nil || !info.Mode().IsRegular() || info.Size() > maxCommentCacheSize {
		return commentSnapshot{}, errInvalidCommentCache
	}
	data, err := bounded.Read(f, info.Size(), maxCommentCacheSize)
	if err != nil || int64(len(data)) != info.Size() {
		return commentSnapshot{}, errInvalidCommentCache
	}
	return decodeCacheFor(id, data, access.key, access.history)
}

func openCommentCacheLock(root *os.Root, name string) (*os.File, error) {
	flags := os.O_CREATE | os.O_EXCL | os.O_WRONLY
	if runtime.GOOS == "windows" {
		// Go 1.27 supports this on Root.OpenFile (TestRootOpenFileDeleteOnClose).
		// The kernel can release the lock even if the process is terminated.
		const fileFlagDeleteOnClose = 0x04000000
		flags |= fileFlagDeleteOnClose
	}
	return root.OpenFile(name, flags, 0600)
}

// Stage in the destination directory and sync before publication.
func stageProfileFile(root *os.Root, data []byte) (string, error) {
	tmp := "." + rand.Text() + ".tmp"
	f, err := root.OpenFile(tmp, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0600)
	if err != nil {
		return "", err
	}
	_, err = f.Write(data)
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

func (base commentCache) write(s commentSnapshot, session *commentWrites) error {
	return base.writeChecked(s, session, cacheAccess{})
}

func (base commentCache) writeChecked(s commentSnapshot, session *commentWrites, access cacheAccess) error {
	data, err := s.encodeFor(access.key, access.history)
	if err != nil {
		return err
	}
	if !session.active() {
		return context.Canceled
	}
	root, err := base.open(s.id, true)
	if err != nil {
		return err
	}
	defer root.Close()

	name := access.filename(s.id)
	tmp, err := stageProfileFile(root, data)
	if err != nil {
		return err
	}
	defer root.Remove(tmp)

	// Serialize the check and publication across player instances.
	lockName := s.id + ".lock"
	var lock *os.File
	for range 50 {
		if !session.active() {
			return context.Canceled
		}
		lock, err = openCommentCacheLock(root, lockName)
		if !errors.Is(err, os.ErrExist) {
			break
		}
		time.Sleep(10 * time.Millisecond)
	}
	if err != nil {
		return err
	}
	// Remove while we still own the handle. After Close a new writer
	// could already have created its own lock under the same name.
	defer lock.Close()
	defer root.Remove(lockName)

	old, err := readCommentCache(root, s.id, access)
	missing := errors.Is(err, os.ErrNotExist)
	if !missing {
		if err != nil {
			return err
		}
		if !s.fetchedAt.After(old.fetchedAt) {
			return errors.New("newer or equal comment cache already present")
		}
	}
	// A concurrent merge or deletion invalidates the input even if our
	// fetch is newer. Never discard another instance's additions.
	if access.history && !access.previous.Equal(old.fetchedAt) {
		return errHistoryChanged
	}
	if access.prepare != nil {
		if err := access.prepare(access.history || s.hasPosters()); err != nil {
			return err
		}
	}
	session.mu.Lock()
	defer session.mu.Unlock()
	if session.stopped {
		return context.Canceled
	}
	if missing {
		return root.Link(tmp, name) // Never clobber a file that just appeared.
	}
	return root.Rename(tmp, name)
}

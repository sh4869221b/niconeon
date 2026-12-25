package main

import (
	"bytes"
	"context"
	"encoding/json/jsontext"
	json "encoding/json/v2"
	"errors"
	"io"
	"os"
	"path/filepath"
	"strings"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconico-mygo-shared/bounded"
)

const (
	// yt-dlp uses json.dumps, which can double the size of Japanese UTF-8.
	maxCommentFileBytes = 2 * streamResponseLimit
	maxFileCommands     = 64
)

var (
	errCommentFilePath     = errors.New("ローカルの JSON ファイルを 1 つ選んでください")
	errCommentFileMissing  = errors.New("コメントファイルが見つかりません")
	errCommentFileRead     = errors.New("コメントファイルを読み取れません")
	errCommentFileSize     = errors.New("コメントファイルは 16 MiB までです")
	errCommentFileCount    = errors.New("コメントは 15,000 件までです")
	errCommentFileCommands = errors.New("コマンドはコメント 1 件につき 64 個までです")
	errCommentFileEmpty    = errors.New("コメントファイルが空です")
	errCommentFileFormat   = errors.New("yt-dlp のニコニココメント形式ではありません")
	errCommentFileRow      = errors.New("コメントの本文または再生時刻が不正です")
	errCommentFileID       = errors.New("コメントファイルの動画IDが一致しません")
)

type commentFileSource struct {
	open func(string) (*os.File, error)
	key  posterKey
}

func (s commentFileSource) read(ctx context.Context, path, videoID string) ([]timedComment, bool, error) {
	if err := ctx.Err(); err != nil {
		return nil, false, err
	}
	if s.open == nil || !strings.EqualFold(filepath.Ext(path), ".json") {
		return nil, false, errCommentFilePath
	}
	id, conflict := mediafile.VideoID(path)
	if conflict || videoID != "" && id != "" && id != videoID {
		return nil, false, errCommentFileID
	}
	f, err := s.open(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return nil, false, errCommentFileMissing
		}
		if errors.Is(err, errCommentFilePath) {
			return nil, false, errCommentFilePath
		}
		return nil, false, errCommentFileRead
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil || !info.Mode().IsRegular() {
		return nil, false, errCommentFileRead
	}
	if info.Size() > maxCommentFileBytes {
		return nil, false, errCommentFileSize
	}
	if err := ctx.Err(); err != nil {
		return nil, false, err
	}
	data, err := bounded.Read(f, info.Size(), maxCommentFileBytes)
	if len(data) > maxCommentFileBytes {
		return nil, false, errCommentFileSize
	}
	if err != nil || int64(len(data)) != info.Size() {
		return nil, false, errCommentFileRead
	}
	return decodeCommentFile(ctx, data, videoID, id, s.key)
}

// A byte limit alone still permits millions of tiny array entries. Bound
// commands as they are decoded, before growing the destination slice.
type fileCommands []string

func (commands *fileCommands) UnmarshalJSONFrom(d *jsontext.Decoder) error {
	var seen bool
	return commentArray(d, &seen, func() error {
		if len(*commands) >= maxFileCommands {
			return errCommentFileCommands
		}
		token, err := d.ReadToken()
		if err != nil || token.Kind() != '"' {
			return errCommentFileFormat
		}
		*commands = append(*commands, token.String())
		return nil
	})
}

// Match aliases so the decoder rejects conflicting spellings in one row.
// As in the guest reader, only the exact userId string can name a poster.
type fileUserID string

func (id *fileUserID) UnmarshalJSONFrom(d *jsontext.Decoder) error {
	if d.PeekKind() != '"' || d.StackPointer().LastToken() != "userId" {
		return d.SkipValue()
	}
	token, err := d.ReadToken()
	if err == nil {
		*id = fileUserID(token.String())
	}
	return err
}

// NiconicoIE._get_subtitles flattens data.threads[*].comments[*] into
// one JSON array. id is a comment ID and postedAt is a wall-clock time.
// Neither can identify the video, the author or the playback position.
type fileComment struct {
	Body     string       `json:"body"`
	VposMs   *int64       `json:"vposMs"`
	Commands fileCommands `json:"commands"`
	UserID   fileUserID   `json:"userId,case:ignore"`
	VideoID  string       `json:"videoId,case:ignore"` // optional explicit metadata
}

func decodeCommentFile(ctx context.Context, data []byte, videoID, fileID string, key posterKey) ([]timedComment, bool, error) {
	data = bytes.TrimPrefix(data, []byte("\xef\xbb\xbf"))
	if len(bytes.TrimSpace(data)) == 0 {
		return nil, false, errCommentFileEmpty
	}
	d := jsontext.NewDecoder(bytes.NewReader(data))
	var rows []timedComment
	var users []string
	var seen bool
	err := commentArray(d, &seen, func() error {
		if err := ctx.Err(); err != nil {
			return err
		}
		if len(rows) >= nativeCommentLimit {
			return errCommentFileCount
		}
		var c fileComment
		if err := json.UnmarshalDecode(d, &c); err != nil {
			if errors.Is(err, errCommentFileCommands) {
				return errCommentFileCommands
			}
			return errCommentFileFormat
		}
		if id := strings.ToLower(strings.TrimSpace(c.VideoID)); id != "" {
			if !mediafile.ValidID(id) {
				return errCommentFileFormat
			}
			if fileID != "" && fileID != id || videoID != "" && videoID != id {
				return errCommentFileID
			}
			fileID = id
		}
		if c.VposMs == nil {
			return errCommentFileRow
		}
		before := len(rows)
		rows = appendNativeComment(rows, timedComment{Body: c.Body, VposMs: *c.VposMs, Commands: c.Commands})
		if len(rows) == before {
			return errCommentFileRow
		}
		users = append(users, string(c.UserID))
		return nil
	})
	if err != nil {
		if errors.Is(err, errInvalidStreamJSON) || errors.Is(err, io.ErrUnexpectedEOF) {
			return nil, false, errCommentFileFormat
		}
		return nil, false, err
	}
	if _, err := d.ReadToken(); err != io.EOF {
		return nil, false, errCommentFileFormat
	}
	if len(rows) == 0 {
		return nil, false, errCommentFileEmpty
	}
	// Only a confirmed video association can scope anonymous identities.
	// Public accounts still use the profile key, even for renamed files.
	matched := videoID != "" && fileID == videoID
	if !matched {
		videoID = ""
	}
	for i, user := range users {
		if err := ctx.Err(); err != nil {
			return nil, false, err
		}
		rows[i].poster, err = key.identify(videoID, user, rows[i].Commands)
		if err != nil {
			return nil, false, err
		}
	}
	sortCommentRows(rows)
	return rows, matched, nil
}

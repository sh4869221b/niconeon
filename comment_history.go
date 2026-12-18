package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"regexp"
	"time"
)

// The raw ID is replaced before the validated guest rows leave the decoder.
// Different videos, threads and forks may all reuse the same comment ID.
type commentOrigin struct {
	Key      string    `json:"key"`
	PostedAt time.Time `json:"postedAt"`
	main     bool      // Transient. Only a live main fork can supply a cutoff.
}

var (
	validHistoryID       = regexp.MustCompile(`^[a-zA-Z0-9_-]{1,128}$`)
	validHistoryKey      = regexp.MustCompile(`^[0-9a-f]{64}$`)
	errHistoryChanged    = errors.New("別の操作で履歴が変更されました。読み直してください")
	errHistoryIncomplete = errors.New("取得範囲や投稿情報を確認できないため、履歴を更新しませんでした")
	errHistoryLimit      = errors.New("履歴の上限（15,000 件）を超えるため、更新しませんでした")
)

func (o *commentOrigin) bind(key posterKey, video string, target threadTarget) {
	// Bound the repeated hashing cost even for pathological thread metadata.
	if !validHistoryID.MatchString(target.ID) || !validHistoryID.MatchString(target.Fork) {
		o.Key = ""
		return
	}
	data, _ := json.Marshal([4]string{video, target.ID, target.Fork, o.Key})
	o.Key = key.mac("history/identity", data)
	o.main = target.Fork == "main"
}

func (o *commentOrigin) valid() bool {
	return o != nil && validHistoryKey.MatchString(o.Key) && o.PostedAt.Unix() > 0
}

// A normal guest success can seed a manual import without another request.
// Retain only the normalized style, never the full source command arrays.
func historySeed(rows []timedComment) []timedComment {
	if len(rows) == 0 {
		return nil
	}
	seed := make([]timedComment, len(rows))
	for i, row := range rows {
		if !row.origin.valid() {
			return nil
		}
		commands := cacheCommands(row.Commands)
		row.Commands = commands[:]
		seed[i] = row
	}
	return seed
}

// Keep the first copy of a posted comment, including for overlapping
// responses. Equal text or playback time does not imply equal identity.
func mergeHistory(old, incoming []timedComment) ([]timedComment, error) {
	seen := make(map[string]bool, len(old))
	rows := make([]timedComment, 0, min(len(old)+len(incoming), nativeCommentLimit))
	for _, batch := range [][]timedComment{old, incoming} {
		for _, row := range batch {
			if !row.origin.valid() {
				return nil, errHistoryIncomplete
			}
			if seen[row.origin.Key] {
				continue
			}
			if len(rows) == nativeCommentLimit {
				return nil, errHistoryLimit
			}
			seen[row.origin.Key] = true
			rows = append(rows, row)
		}
	}
	sortCommentRows(rows)
	return rows, nil
}

func historyRange(rows []timedComment) string {
	first, last := rows[0].origin.PostedAt, rows[0].origin.PostedAt
	for _, row := range rows[1:] {
		at := row.origin.PostedAt
		if at.Before(first) {
			first = at
		}
		if at.After(last) {
			last = at
		}
	}
	return fmt.Sprintf("投稿日 %s～%s（UTC・一部のみ）", first.Format(time.DateOnly), last.Format(time.DateOnly))
}

type historyStore struct {
	base    commentCache
	access  cacheAccess
	current func() bool
}

func (s historyStore) read(id string) (commentSnapshot, error) {
	if !s.current() {
		return commentSnapshot{}, errInvalidCommentCache
	}
	s.access.history = true
	old, err := s.base.loadChecked(id, s.access)
	if err == nil && s.access.prepare != nil && s.access.prepare(false) != nil {
		return commentSnapshot{}, errInvalidCommentCache
	}
	return old, err
}

// Run entirely off the UI thread. A read never fetches or writes. An
// explicit refresh uses at most one normal guest fetch, with no pagination.
func (s historyStore) lookup(ctx context.Context, id string, seed []timedComment, fetch fetchComments, session *commentWrites) ([]timedComment, int, error) {
	old, err := s.read(id)
	if (seed == nil && fetch == nil) || err != nil && !errors.Is(err, os.ErrNotExist) {
		return old.rows, 0, err
	}
	if ctx.Err() != nil {
		return nil, 0, ctx.Err()
	}
	if fetch != nil {
		online, stop := context.WithTimeout(ctx, 25*time.Second)
		result, err := fetch(online, id)
		if online.Err() != nil {
			err = online.Err()
		}
		stop()
		if err != nil {
			return nil, 0, err
		}
		if !result.cacheable {
			return nil, 0, errHistoryIncomplete
		}
		seed = result.rows
	}
	if ctx.Err() != nil {
		return nil, 0, ctx.Err()
	}
	rows, err := mergeHistory(old.rows, seed)
	if err != nil {
		return nil, 0, err
	}
	return s.publish(id, old, rows, session)
}

func (s historyStore) publish(id string, old commentSnapshot, rows []timedComment, session *commentWrites) ([]timedComment, int, error) {
	added := len(rows) - len(old.rows)
	if added == 0 {
		if len(rows) == 0 {
			return nil, 0, os.ErrNotExist
		}
		return rows, 0, nil
	}
	if !s.current() {
		return nil, 0, errInvalidCommentCache
	}
	s.access.history = true
	s.access.previous = old.fetchedAt
	snapshot := commentSnapshot{id, time.Now().UTC(), rows}
	if err := s.base.writeChecked(snapshot, session, s.access); err != nil {
		return nil, 0, err
	}
	return rows, added, nil
}

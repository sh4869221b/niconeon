package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"slices"
	"sync"
	"time"
)

var pastGoals = []int{0, 100, 300, 500}

type pastFetch func(context.Context, string, int64) (fetchedComments, error)

type pastComments struct {
	login  *pastLogin
	status string
	guard  pastGuard
}

var (
	errPastLogin   = errors.New("ログインを確認できません。設定で状態を確認してください")
	errPastLimit   = errors.New("通信制限（429）のため自動取得を停止しました")
	errPastRefused = errors.New("サーバーが取得を拒否しました")
	errPastStopped = errors.New("通信エラーのためこの起動中の自動取得は停止中です")
	errPastRepeat  = errors.New("この動画は今回の起動中に取得を試みました")
	errPastWait    = errors.New("直前の取得から 1 分以内のため見送りました")
	errPastEmpty   = errors.New("1 ページに新しい過去コメントがありません")
)

// Local ceilings, not service quotas. Never queue requests, follow cursors,
// or retry on the next open. Survives logout and preference changes.
type pastGuard struct {
	mu      sync.Mutex
	next    time.Time
	tried   map[string]bool
	stopped bool
}

func (g *pastGuard) reserve(id string) error {
	g.mu.Lock()
	defer g.mu.Unlock()
	switch {
	case g.stopped:
		return errPastStopped
	case g.tried[id]:
		return errPastRepeat
	case time.Now().Before(g.next):
		return errPastWait
	}
	if g.tried == nil {
		g.tried = make(map[string]bool)
	}
	g.tried[id] = true
	g.next = time.Now().Add(time.Minute)
	return nil
}

func (g *pastGuard) isStopped() bool {
	g.mu.Lock()
	defer g.mu.Unlock()
	return g.stopped
}

func (g *pastGuard) stop() {
	g.mu.Lock()
	defer g.mu.Unlock()
	g.stopped = true
}

type pastRequest struct {
	goal          int
	guard         *pastGuard
	fetch         pastFetch
	cached, added int
}

func (r pastRequest) message(err error) string {
	reason := ""
	switch err {
	case nil:
		if r.cached+r.added < r.goal {
			reason = "1 ページの重複除去後の件数です"
		}
	case errPastLogin, errPastRefused, errPastLimit, errPastWait, errPastRepeat, errPastStopped, errPastEmpty:
		reason = err.Error()
	default:
		reason = historyError(err)
	}
	return fmt.Sprintf("過去分 %d / 目標 %d 件（保存済み %d・新規 %d）%s", r.cached+r.added, r.goal, r.cached, r.added, reason)
}

// Count only comments predating the oldest ordinary main-fork post. Owner
// notes and the playback clock say nothing about the live page boundary.
func (r *pastRequest) collect(ctx context.Context, s historyStore, id string, seed []timedComment, session *commentWrites) ([]timedComment, error) {
	if r.goal <= 0 || !slices.Contains(pastGoals, r.goal) || !validID.MatchString(id) || r.fetch == nil {
		return nil, errHistoryIncomplete
	}
	var before int64
	seen := make(map[string]bool, len(seed))
	for _, row := range seed {
		if !row.origin.valid() {
			return nil, errHistoryIncomplete
		}
		seen[row.origin.Key] = true
		if at := row.origin.PostedAt.Unix(); row.origin.main && (before == 0 || at < before) {
			before = at
		}
	}
	if before == 0 {
		return nil, errHistoryIncomplete
	}
	old, err := s.read(id)
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, err
	}
	for _, row := range old.rows {
		if !seen[row.origin.Key] && row.origin.PostedAt.Unix() < before && r.cached < r.goal {
			r.cached++
		}
		seen[row.origin.Key] = true
	}
	base, err := mergeHistory(old.rows, seed)
	if err != nil || ctx.Err() != nil {
		return nil, errors.Join(err, ctx.Err())
	}
	if r.cached == r.goal {
		// Display the union without writing a new file or requesting a page.
		return base, nil
	}
	if len(base) == nativeCommentLimit {
		return nil, errHistoryLimit
	}
	if err := r.guard.reserve(id); err != nil {
		return nil, err
	}
	online, stop := context.WithTimeout(ctx, 25*time.Second)
	page, err := r.fetch(online, id, before)
	if online.Err() != nil {
		err = online.Err()
	}
	stop()
	if err == nil && !page.cacheable {
		err = errHistoryIncomplete
	}
	if err != nil {
		if !errors.Is(err, context.Canceled) {
			r.guard.stop()
		}
		return nil, err
	}
	var extra []timedComment
	for _, row := range page.rows {
		if !row.origin.valid() {
			r.guard.stop()
			return nil, errHistoryIncomplete
		}
		if !seen[row.origin.Key] && row.origin.PostedAt.Unix() < before {
			seen[row.origin.Key] = true
			extra = append(extra, row)
		}
	}
	if len(extra) == 0 {
		return nil, errPastEmpty
	}
	slices.SortStableFunc(extra, func(a, b timedComment) int {
		return b.origin.PostedAt.Compare(a.origin.PostedAt)
	})
	extra = extra[:min(len(extra), r.goal-r.cached)]
	rows, err := mergeHistory(base, extra)
	if err != nil || ctx.Err() != nil {
		return nil, errors.Join(err, ctx.Err())
	}
	// Commit the ordinary seed and the entire increment together. Never
	// replace the last good history with just the seed on a failed page.
	rows, _, err = s.publish(id, old, rows, session)
	if err == nil {
		r.added = len(extra)
	}
	return rows, err
}

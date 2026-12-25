package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"slices"
	"sync"
	"time"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
)

// These are application budgets, not advertised server limits.
const (
	maxPastGoal     = 1200
	pastPageSize    = 500
	pastPageLimit   = 3
	pastInterval    = time.Minute
	pastPageTimeout = 25 * time.Second
	pastTimeout     = 3 * time.Minute
)

func validPastGoal(n int) bool { return n >= 0 && n <= maxPastGoal }

var pastGoals = []int{0, 100, 300, 500}

type pastFetch func(context.Context, string, int64) (fetchedComments, error)

var (
	errPastLogin    = errors.New("ログインを確認できません。設定で状態を確認してください")
	errPastLimit    = errors.New("通信制限（429）のため自動取得を停止しました")
	errPastRefused  = errors.New("サーバーが取得を拒否しました")
	errPastStopped  = errors.New("通信エラーのためこの起動中の自動取得は停止中です")
	errPastRepeat   = errors.New("この動画は今回の起動中に取得を試みました")
	errPastWait     = errors.New("直前の取得から 1 分以内のため見送りました")
	errPastEmpty    = errors.New("空の応答または重複のみのため終了しました")
	errPastBoundary = errors.New("同じ秒に投稿が集中し、取りこぼしの可能性があるため停止しました")
	errPastCursor   = errors.New("投稿時刻を安全にさかのぼれないため停止しました")
	errPastBudget   = errors.New("3 ページの上限に達しました")
	errPastPageSize = errors.New("1 ページの追加上限（500 件）に達しました")
	errPastCapacity = errors.New("履歴の上限（15,000 件）に達しました")
)

// One job per video per launch. The same process-wide interval applies
// to page transitions and new videos, even across logout and cancellation.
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
	g.next = time.Now().Add(pastInterval)
	return nil
}

// Only the current job can wait for a subsequent page. Never sleep on
// the UI thread or hold the lock across a wait or network request.
func (g *pastGuard) advance(ctx context.Context) error {
	g.mu.Lock()
	next := g.next
	g.mu.Unlock()
	timer := time.NewTimer(time.Until(next))
	defer timer.Stop()
	select {
	case <-ctx.Done():
		return ctx.Err()
	case <-timer.C:
	}
	g.mu.Lock()
	defer g.mu.Unlock()
	if ctx.Err() != nil {
		return ctx.Err()
	}
	if g.stopped {
		return errPastStopped
	}
	if g.next != next {
		return errPastWait
	}
	g.next = time.Now().Add(pastInterval)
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
	goal                  int
	guard                 *pastGuard
	fetch                 pastFetch
	progress              func(string)
	cached, staged, added int
	reason                error
}

func (r pastRequest) message(err error) string {
	reason := ""
	switch err {
	case nil:
		if r.reason != nil {
			reason = r.reason.Error()
		}
	case errPastLogin, errPastRefused, errPastLimit, errPastWait, errPastRepeat, errPastStopped, errPastEmpty, errPastCursor, errPastBoundary:
		reason = err.Error()
	case context.DeadlineExceeded:
		reason = "時間切れのため停止しました"
	default:
		reason = historyError(err)
	}
	if err != nil && r.staged > 0 {
		reason += fmt.Sprintf("（取得済み %d 件は未保存）", r.staged)
	}
	return fmt.Sprintf("過去分 %d / 目標 %d 件（保存済み %d・新規 %d）%s", r.cached+r.added, r.goal, r.cached, r.added, reason)
}

// The server's before value is exclusive at second resolution. Include
// the earliest second again and deduplicate by identity, never by text.
// Owner notes and playback positions must not move the main cursor.
func pastBoundary(rows []timedComment) int64 {
	var first int64
	for _, row := range rows {
		if at := row.origin.PostedAt.Unix(); row.origin.main && (first == 0 || at < first) {
			first = at
		}
	}
	if first == 0 {
		return 0
	}
	return first + 1
}

func (r *pastRequest) readPage(ctx context.Context, id string, before int64) ([]timedComment, error) {
	online, stop := context.WithTimeout(ctx, pastPageTimeout)
	defer stop()
	if err := online.Err(); err != nil {
		return nil, err
	}
	page, err := r.fetch(online, id, before)
	if online.Err() != nil {
		err = online.Err()
	}
	if err == nil {
		if !page.cacheable || len(page.rows) > nativeCommentLimit {
			err = errHistoryIncomplete
		}
		for _, row := range page.rows {
			if !row.origin.valid() {
				err = errHistoryIncomplete
				break
			}
		}
	}
	if err != nil {
		if !errors.Is(err, context.Canceled) {
			r.guard.stop()
		}
		return nil, err
	}
	return page.rows, nil
}

// A whole page in one second cannot give a safe next cursor. Even if the
// goal is met, report the ambiguity rather than claiming full coverage.
func pastIncrement(page []timedComment, seen map[string]bool, before int64, need int) ([]timedComment, int64, error) {
	next := pastBoundary(page)
	sameSecond := len(page) >= pastPageSize && next != 0
	var extra []timedComment
	for _, row := range page {
		at := row.origin.PostedAt.Unix()
		sameSecond = sameSecond && at == next-1
		if at >= before || seen[row.origin.Key] {
			continue
		}
		seen[row.origin.Key] = true
		extra = append(extra, row)
	}
	slices.SortStableFunc(extra, func(a, b timedComment) int { return b.origin.PostedAt.Compare(a.origin.PostedAt) })
	selected := extra[:min(len(extra), need, pastPageSize)]
	switch {
	case sameSecond:
		return selected, 0, errPastBoundary
	case len(selected) == 0:
		return nil, 0, errPastEmpty
	case len(selected) == need:
		return selected, 0, nil
	case len(extra) > pastPageSize:
		return selected, 0, errPastPageSize
	case next == before:
		return selected, 0, errPastBoundary
	case next == 0 || next > before:
		return selected, 0, errPastCursor
	}
	return selected, next, nil
}

func (r *pastRequest) collect(ctx context.Context, s historyStore, id string, seed []timedComment, session *commentWrites) ([]timedComment, error) {
	if r.goal <= 0 || !validPastGoal(r.goal) || !mediafile.ValidID(id) || r.fetch == nil {
		return nil, errHistoryIncomplete
	}
	seen := make(map[string]bool, len(seed))
	for _, row := range seed {
		if !row.origin.valid() {
			return nil, errHistoryIncomplete
		}
		seen[row.origin.Key] = true
	}
	before := pastBoundary(seed)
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
	online, stop := context.WithTimeout(ctx, pastTimeout)
	defer stop()
	rows := base
	for number := 1; number <= pastPageLimit; number++ {
		// Check the actual encoded size, including commands and HMAC, before
		// spending another page on an update we already cannot publish.
		if _, err := (commentSnapshot{id, time.Now().UTC(), rows}).encodeFor(s.access.key, true); err != nil {
			return nil, err
		}
		if err := online.Err(); err != nil {
			return nil, err
		}
		if number == 1 {
			if err := r.guard.reserve(id); err != nil {
				return nil, err
			}
		} else {
			if r.progress != nil {
				r.progress(fmt.Sprintf("過去分 %d / 目標 %d 件（%d 件は未保存）・%d ページ目の通信待ち（間隔 1 分）", r.cached+r.staged, r.goal, r.staged, number))
			}
			if err := r.guard.advance(online); err != nil {
				return nil, err
			}
			if r.progress != nil {
				r.progress(fmt.Sprintf("過去分 %d / 目標 %d 件・%d ページ目を取得中…", r.cached+r.staged, r.goal, number))
			}
		}
		page, err := r.readPage(online, id, before)
		if err != nil {
			return nil, err
		}
		need := min(r.goal-r.cached-r.staged, nativeCommentLimit-len(rows))
		extra, next, reason := pastIncrement(page, seen, before, need)
		if len(extra) > 0 {
			rows, err = mergeHistory(rows, extra)
			if err != nil {
				return nil, err
			}
			r.staged += len(extra)
		}
		if r.staged == 0 {
			return nil, reason
		}
		r.reason = reason
		if r.reason != nil || r.cached+r.staged == r.goal {
			break
		}
		if len(rows) == nativeCommentLimit {
			r.reason = errPastCapacity
			break
		}
		if number == pastPageLimit {
			r.reason = errPastBudget
			break
		}
		before = next
	}
	if err := online.Err(); err != nil {
		return nil, err
	}
	// Only a clean stopping point publishes the entire batch. On a
	// rejection, timeout, malformed page or cancellation, keep the old file.
	rows, _, err = s.publish(id, old, rows, session)
	if err == nil {
		r.added = r.staged
	}
	return rows, err
}

package main

import (
	"context"
	"errors"
	"fmt"
	"os"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

type commentHistory struct {
	seed            []timedComment // normalized rows from this video's last complete guest response
	period, message string
}

type historyAction uint8

const (
	showHistory historyAction = iota
	importHistory
	refreshHistory
)

func (p *playback) canUseHistory(a *application) bool {
	return !a.closed && a.current == p && a.cache.history != nil && p.ready() && p.id != "" &&
		!p.demo && !p.usingCommentFile() && p.sidecar == "" && !p.autoFetch
}

func (a *application) drawCommentHistory(c *ui.Context, p *playback) {
	if !p.canUseHistory(a) || p.pending != nil && !p.pending.history {
		return
	}
	ui.Row(c).FillWidth().Padding(0, 12, 6, 12).Gap(6).Wrap().Children(func() {
		if p.pending != nil {
			if ui.Button(c, "更新をキャンセル").Clicked() {
				p.cancelLookup()
				p.history.message = "履歴の操作をキャンセルしました"
				c.Invalidate()
			}
			return
		}
		if ui.Button(c, "履歴を表示").Tooltip("この動画のローカル履歴を読み込みます（通信なし）").Clicked() {
			p.startHistory(a, showHistory)
			c.Invalidate()
		}
		if !a.settings.values.Offline {
			if p.history.seed != nil {
				if ui.Button(c, "履歴に追加").Tooltip("取得済みの公開コメントを履歴に追加します（通信なし）").Clicked() {
					p.startHistory(a, importHistory)
					c.Invalidate()
				}
			} else if p.history.period != "" {
				if ui.Button(c, "差分更新").Tooltip("公開コメントを通常取得し、履歴にない投稿だけを追加します").Clicked() {
					p.startHistory(a, refreshHistory)
					c.Invalidate()
				}
			}
		}
	})
	for _, line := range []string{p.history.period, p.history.message} {
		if line != "" {
			ui.Text(c, line).Role(ui.RoleStatus).FillWidth().Padding(0, 12, 4, 12).Wrap()
		}
	}
}

// Keep the previous cues, text filters and movie clock active until the
// complete result has been checked and (for an update) published to disk.
func (p *playback) startHistory(a *application, action historyAction) {
	if !p.canUseHistory(a) || p.pending != nil || action != showHistory && a.settings.values.Offline {
		return
	}
	var seed []timedComment
	var fetch fetchComments
	switch action {
	case importHistory:
		seed = p.history.seed
		if seed == nil {
			return
		}
		p.history.message = "取得済みコメントを履歴に追加中…"
	case refreshHistory:
		fetch = a.fetch
		p.history.message = "差分更新中（通常取得 1 回）…"
	case showHistory:
		p.history.message = "履歴を読み込み中…"
	}
	id, store, post := p.id, *a.cache.history, a.post
	ctx, cancel := context.WithCancel(context.Background())
	session := &commentWrites{}
	job := &commentJob{history: true, cancel: func() {
		cancel()
		// Synchronize only with the final link or rename, like offline mode.
		session.mu.Lock()
		session.stopped = true
		session.mu.Unlock()
	}}
	p.pending = job
	go func() {
		defer cancel()
		rows, added, err := store.lookup(ctx, id, seed, fetch, session)
		if ctx.Err() != nil {
			return
		}
		var cues []danmakuCue
		var bodies []string
		var period string
		if err == nil {
			cues, bodies = prepareComments(rows)
			period = historyRange(rows)
		}
		post(func() {
			if a.closed || a.current != p || p.pending != job || p.id != id {
				return
			}
			p.pending = nil
			if err != nil {
				p.history.message = historyError(err)
				return
			}
			p.clearComments()
			p.history.period = period
			if action != showHistory {
				p.history.message = fmt.Sprintf("新規 %d 件を追加", added)
			}
			p.notice = fmt.Sprintf("コメント履歴 %d 件", len(rows))
			p.allCues, p.bodies = cues, bodies
			p.filterText(a)
		})
	}()
}

func historyError(err error) string {
	switch {
	case errors.Is(err, os.ErrNotExist):
		return "この動画の履歴はありません"
	case errors.Is(err, context.DeadlineExceeded):
		return "差分更新がタイムアウトしました"
	case errors.Is(err, errHistoryIncomplete), errors.Is(err, errHistoryLimit), errors.Is(err, errHistoryChanged):
		return err.Error()
	default:
		return "履歴を読み込み・更新できませんでした。通信と保存先を確認してください"
	}
}

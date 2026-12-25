package main

import (
	"context"
	"errors"
	"fmt"
	"os"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

type commentHistory struct {
	restore         *commentJob    // completed guest lookup waiting for startup sign-in
	seed            []timedComment // normalized rows from this video's last complete guest response
	period, message string
}

// A guest response can start an automatic history update only for the
// login and goal that selected it. Manual ID edits do not opt in.
type historyPlan struct {
	login *pastLogin
	goal  int
}

func (p *playback) planHistory(a *application) historyPlan {
	login := a.past.login
	if !p.autoFetch || login != nil && !login.startup && (login.fetch == nil || login.checking != nil) {
		return historyPlan{}
	}
	return historyPlan{login, a.settings.values.PastCommentGoal}
}

func (plan historyPlan) resume(a *application, p *playback, job *commentJob) {
	if plan.goal == 0 || plan.login != a.past.login || plan.goal != a.settings.values.PastCommentGoal {
		return
	}
	login := plan.login
	if login == nil || !login.startup || login.fetch != nil {
		p.startHistory(a, automaticHistory)
		return
	}
	// Guest comments are already visible. Wait for startup verification
	// without another lookup or poll. A replacement invalidates the token.
	id := p.id
	p.history.restore = job
	login.afterRestore = func() {
		if !a.closed && a.current == p && p.id == id && p.history.restore == job && plan.goal == a.settings.values.PastCommentGoal {
			p.history.restore = nil
			p.startHistory(a, automaticHistory)
		}
	}
}

type historyAction uint8

const (
	showHistory historyAction = iota
	importHistory
	refreshHistory
	automaticHistory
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
	p.history.restore = nil
	var seed []timedComment
	var fetch fetchComments
	var past pastRequest
	switch action {
	case automaticHistory:
		past.goal = a.settings.values.PastCommentGoal
		if past.goal == 0 {
			return
		}
		if a.past.guard.isStopped() {
			p.history.message = past.message(errPastStopped)
			return
		}
		login := a.past.login
		if login == nil || login.fetch == nil || login.checking != nil {
			p.history.message = past.message(errPastLogin)
			return
		}
		seed = p.history.seed
		past.guard, past.fetch = &a.past.guard, login.fetch
		p.history.message = fmt.Sprintf("過去コメントを確認中（目標 %d 件・最大 3 ページ）…", past.goal)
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
	job := &commentJob{history: true, past: action == automaticHistory, cancel: func() {
		cancel()
		// Synchronize only with the final link or rename, like offline mode.
		session.stop()
	}}
	p.pending = job
	go func() {
		defer cancel()
		var rows []timedComment
		var added int
		var err error
		if action == automaticHistory {
			past.progress = func(message string) {
				post(func() {
					if p.ownsCommentJob(a, job, id) {
						p.history.message = message
					}
				})
			}
			rows, err = past.collect(ctx, store, id, seed, session)
		} else {
			rows, added, err = store.lookup(ctx, id, seed, fetch, session)
		}
		if ctx.Err() != nil {
			return
		}
		var prepared preparedComments
		var period string
		if err == nil {
			prepared = prepareComments(rows)
			period = historyRange(rows)
		}
		post(func() {
			if !p.ownsCommentJob(a, job, id) {
				return
			}
			p.pending = nil
			if err != nil {
				if action == automaticHistory {
					if a.past.guard.isStopped() {
						if err == errPastLogin {
							a.setPastLoginRestore(false)
							a.endPastLogin(errPastLogin)
						} else {
							a.endPastLogin(errPastStopped)
						}
					}
					p.history.message = past.message(err)
				} else {
					p.history.message = historyError(err)
				}
				return
			}
			p.clearComments()
			p.history.period = period
			if action == automaticHistory {
				p.history.message = past.message(nil)
				if past.added > 0 {
					a.past.status = "ログイン済み。過去コメントの取得時に確認しました。"
					a.loginChanged()
				}
			} else if action != showHistory {
				p.history.message = fmt.Sprintf("新規 %d 件を追加", added)
			}
			p.notice = fmt.Sprintf("コメント履歴 %d 件", len(rows))
			p.installComments(a, prepared)
		})
	}()
}

func historyError(err error) string {
	switch {
	case errors.Is(err, os.ErrNotExist):
		return "この動画の履歴はありません"
	case errors.Is(err, context.DeadlineExceeded):
		return "差分更新がタイムアウトしました"
	case errors.Is(err, errHistoryIncomplete), errors.Is(err, errHistoryLimit), errors.Is(err, errHistoryBytes), errors.Is(err, errHistoryChanged):
		return err.Error()
	default:
		return "履歴を読み込み・更新できませんでした。通信と保存先を確認してください"
	}
}

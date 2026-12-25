package main

import (
	"context"
	"errors"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
)

type pastComments struct {
	loadLogin   func(*mygo.Page, string) error
	sessionName string // empty uses only Niconeon's standard login profile
	clearing    bool
	afterLogout func()
	unknown     bool
	login       *pastLogin
	status      string
	guard       pastGuard
}

type pastLogin struct {
	win          *mygo.Window
	view         *mygo.WebView
	host, status string
	checking     context.CancelFunc
	opening      *time.Timer
	resume       bool
	startup      bool
	afterRestore func()
	fetch        pastFetch
	eval         pastEval
}

func (a *application) ownsPastLogin(s *pastLogin) bool {
	return !a.closed && s != nil && a.past.login == s
}

// The row renders verified account state, not the saved restore preference.
func (a *application) loginLabel() string {
	s := a.past.login
	switch {
	case s == nil && a.past.unknown:
		return "ログイン状態不明"
	case s == nil && a.settings.values.RestorePastLogin && !a.settings.values.Offline:
		return "ログイン未確認"
	case s == nil:
		return "未ログイン"
	case s.checking != nil || s.resume:
		return "ログイン確認中…"
	case s.fetch == nil:
		return "ログイン操作中"
	default:
		return "ログイン済み"
	}
}

func (a *application) loginChanged() {
	if a.closed {
		return
	}
	a.invalidateSettingsWindow()
	a.invalidateCommentWindow()
	if a.win != nil {
		a.win.Invalidate()
	}
}

func (a *application) cancelPast() {
	if p := a.current; p != nil && p.pending != nil && p.pending.past {
		p.cancelLookup()
		p.history.message = "過去コメントの自動取得を中止しました"
		a.invalidateCommentWindow()
	}
}

func (a *application) endPastLogin(reason error) {
	var message string
	if reason != nil {
		message = reason.Error()
	}
	s := a.past.login
	a.past.login, a.past.status = nil, message
	a.past.unknown = reason != nil && reason != errPastLogin
	a.cancelPast()
	if s != nil {
		s.close()
	}
	a.loginChanged()
}

func (a *application) setPastLoginRestore(restore bool) {
	if a.settings.values.RestorePastLogin != restore {
		a.settings.values.RestorePastLogin = restore
		a.saveSettings(a.settings.values)
	}
}

func (a *application) restorePastLogin() {
	if a.settings.values.PastCommentGoal > 0 && a.settings.values.RestorePastLogin {
		a.startPastLogin(true)
	}
}

func (a *application) openPastLogin() { a.startPastLogin(false) }

func (a *application) startPastLogin(restore bool) {
	if a.closed || a.win == nil || a.settings.values.Offline || a.past.clearing || a.settings.values.ClearPastLogin ||
		a.past.login != nil || a.past.guard.isStopped() || a.cache.history == nil ||
		!a.cache.history.current() {
		return
	}
	if unsafeWebViewEnvironment() {
		a.endPastLogin(errors.New("WebView2 の外部設定があるためログインを開始できません。"))
		return
	}
	a.createPastLogin(restore)
}

func (a *application) logoutPastLogin() {
	if a.past.clearing || a.closed || a.settings.values.Offline || a.cache.history == nil || !a.cache.history.current() {
		return
	}
	// Persist the cleanup intent before closing the page. If cleanup fails
	// or the player exits first, later launches must not reopen that profile.
	a.settings.values.RestorePastLogin, a.settings.values.ClearPastLogin = false, true
	a.saveSettings(a.settings.values)
	a.endPastLogin(nil)
	if unsafeWebViewEnvironment() {
		a.past.unknown = true
		a.past.status = "WebView2 の外部設定があるため、保存済みのログイン情報を削除できませんでした。"
		a.loginChanged()
		return
	}
	a.past.clearing = true
	a.past.status = "ログアウト処理中…"
	a.loginChanged()
	a.clearPastSession()
}

func (a *application) finishPastLogout(err error) {
	if a.closed {
		return
	}
	finish := a.past.afterLogout
	a.past.clearing, a.past.afterLogout = false, nil
	if err != nil {
		a.past.unknown = true
		a.past.status = "保存済みのログイン情報を削除できませんでした。もう一度ログアウトしてください。"
	} else {
		a.settings.values.ClearPastLogin = false
		a.saveSettings(a.settings.values)
		a.past.status = "ログアウトしました。"
		if finish != nil {
			finish()
			return
		}
	}
	a.loginChanged()
}

func (a *application) checkPastLogin(s *pastLogin) {
	if !a.ownsPastLogin(s) || a.settings.values.Offline || s.checking != nil || s.eval == nil || a.past.guard.isStopped() {
		return
	}
	// Do not race a signed watch with an explicit recheck. The watch
	// itself provides fresher evidence and can close this very session.
	if p := a.current; p != nil && p.pending != nil && p.pending.past {
		a.past.status = "過去コメントの取得中です。完了後に再確認できます。"
		a.invalidateSettingsWindow()
		return
	}
	ctx, cancel := context.WithTimeout(context.Background(), 16*time.Second)
	s.checking, s.status = cancel, "ログイン状態を確認中…"
	a.past.status = s.status
	a.loginChanged()
	if s.win != nil {
		s.win.Invalidate()
	}
	eval := s.eval
	key, post := a.cache.history.access.key, a.post
	fetch := func(ctx context.Context, id string, before int64) (fetchedComments, error) {
		return eval.request(ctx, id, before, key)
	}
	go func() {
		defer cancel()
		_, err := eval.request(ctx, "", 0, key)
		post(func() { a.finishPastLoginCheck(s, fetch, err) })
	}()
}

// Only a successful check for the active page can install a signed fetch
// function or resume a pending automatic history update.
func (a *application) finishPastLoginCheck(s *pastLogin, fetch pastFetch, err error) {
	if !a.ownsPastLogin(s) {
		return
	}
	s.checking, s.resume, s.startup = nil, false, false
	if err != nil {
		if err == errPastLimit {
			a.past.guard.stop()
		}
		if err == errPastLogin {
			a.setPastLoginRestore(false)
			a.endPastLogin(errPastLogin)
		} else {
			a.endPastLogin(errors.New("ログイン状態を確認できなかったため、WebView2 を閉じました。"))
		}
		return
	}
	s.fetch = fetch
	a.setPastLoginRestore(true)
	a.past.status = "ログイン済み。自動取得がオンのときは次回オンライン起動時にも確認します。"
	if s.win != nil {
		s.win.Hide()
	}
	a.loginChanged()
	if resume := s.afterRestore; resume != nil {
		s.afterRestore = nil
		resume()
	}
}

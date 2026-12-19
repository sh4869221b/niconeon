package main

import (
	"context"
	"errors"
	"net/url"
	"os"
	"slices"
	"strconv"
	"strings"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const pastGoalLabel = "過去コメントを指定件数まで自動取得"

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

type pastGoalEditor struct {
	draft   string
	field   ui.Handle
	invalid bool
}

func (a *application) drawPastSettings(c *ui.Context) {
	ui.Divider(c)
	ui.Text(c, "過去コメントの自動取得").Bold().Wrap()
	e := &a.preferences.past
	apply := func(n int) {
		a.setPastGoal(n)
		e.draft, e.invalid = strconv.Itoa(n), false
		c.Invalidate()
	}
	labels := []string{"オフ", "100 件", "300 件", "500 件"}
	goal := a.settings.values.PastCommentGoal
	index := slices.Index(pastGoals, goal)
	if index < 0 {
		index = len(labels)
		labels = append(labels, strconv.Itoa(goal)+" 件")
	}
	label := labels[index]
	ui.Row(c).FillWidth().Wrap().AlignItems(ui.Center).Gap(8).Children(func() {
		if ui.Select(c, &label, labels).Width(116).Label(pastGoalLabel).Changed() {
			if i := slices.Index(labels, label); i >= 0 && i < len(pastGoals) {
				apply(pastGoals[i])
			}
		}
		input := ui.TextInput(c, &e.draft).Bind(&e.field).Width(92).Label("過去コメントの目標件数")
		if input.Changed() {
			e.invalid = false
		}
		if ui.Button(c, "件数を適用").Clicked() || input.Submitted() {
			n, err := strconv.ParseUint(strings.TrimSpace(e.draft), 10, 16)
			if err != nil || !validPastGoal(int(n)) {
				e.invalid = true
				e.field.SelectAll(c)
				c.Invalidate()
			} else {
				apply(int(n))
			}
		}
	})
	if e.invalid {
		ui.Text(c, "0～1200 の半角整数を入力してください。設定は変更していません。").Role(ui.RoleStatus).FillWidth().Wrap()
	}
	ui.Text(c, "1～1,200 件を直接入力できます（0 はオフ）。保存済みの過去分を含む目標です。").FillWidth().Wrap().TextColor(c.Theme().TextMuted)
	ui.Row(c).FillWidth().Wrap().AlignItems(ui.Center).Gap(12).Children(func() {
		if a.settings.values.Offline || a.cache.history == nil {
			return
		}
		if a.past.login == nil {
			if !a.past.clearing && !a.settings.values.ClearPastLogin && !a.past.guard.isStopped() && ui.Button(c, "ニコニコ公式ログイン").Clicked() && a.win != nil {
				a.win.Update(a.openPastLogin)
			}
			if a.win != nil && a.settings.values.RestorePastLogin && !a.settings.values.ClearPastLogin && !a.past.guard.isStopped() && ui.Button(c, "保存済みログインを確認").Clicked() {
				a.win.Update(func() { a.startPastLogin(true) })
			}
			if a.win != nil && !a.past.clearing && ui.Button(c, "ニコニコからログアウト").Clicked() {
				a.logoutPastLogin()
			}
			return
		}
		s := a.past.login
		if s.fetch != nil && s.checking == nil && ui.Button(c, "ログイン状態を再確認").Clicked() {
			a.checkPastLogin(s)
		}
		if ui.Button(c, "ニコニコからログアウト").Clicked() && a.win != nil {
			a.logoutPastLogin()
			c.Invalidate()
		}
	})
	ui.Text(c, "ログイン後に開く動画で、1 分以上の間隔を空けて最大 3 ページ取得します。進捗の確認と中止はコメント一覧から行えます。").FillWidth().Wrap().TextColor(c.Theme().TextMuted)
	state := a.past.status
	switch {
	case a.settings.values.Offline:
		state = "オフライン中はログインも自動取得も行いません。"
	case a.cache.history == nil:
		state = "このプロファイルでは履歴を保存できません。"
	case a.past.guard.isStopped():
		state = errPastStopped.Error()
	case a.settings.values.ClearPastLogin && state == "":
		state = "前回のログアウトが完了していません。ニコニコからログアウトを押して削除を再試行できます。"
	case state == "" && a.settings.values.RestorePastLogin:
		state = "保存済みのログインは未確認です。自動取得がオフの間は起動時に確認しません。"
	case state == "":
		state = "未ログイン。公式サイトを Niconeon 専用の WebView2 プロファイルで開きます。"
	}
	ui.Text(c, state).Role(ui.RoleStatus).FillWidth().Wrap()
}

func (a *application) cancelPast() {
	if p := a.current; p != nil && p.pending != nil && p.pending.past {
		p.cancelLookup()
		p.history.message = "過去コメントの自動取得を中止しました"
		a.invalidateCommentWindow()
	}
}

func (a *application) setPastGoal(n int) {
	if a.closed || !validPastGoal(n) {
		return
	}
	if a.settings.values.PastCommentGoal == n && (n != 0 || !a.settings.values.RestorePastLogin && a.past.login == nil) {
		return
	}
	a.cancelPast()
	if p := a.current; p != nil {
		p.history.restore = nil
	}
	a.settings.values.PastCommentGoal = n
	if n == 0 {
		a.settings.values.RestorePastLogin = false
		a.endPastLogin(nil)
	} else if a.win != nil && a.settings.values.RestorePastLogin && a.past.login == nil {
		a.win.Update(a.restorePastLogin)
	}
	a.saveSettings(a.settings.values)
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
		if s.opening != nil {
			s.opening.Stop()
		}
		if s.checking != nil {
			s.checking()
		}
		if s.win != nil && !s.win.IsDestroyed() {
			s.win.Update(s.win.Destroy)
		}
	}
	a.loginChanged()
}

// Allow the first-party account flow and the official top page only.
// Never load a watch page, follow a pop-up, or open an external browser.
func pastLoginHost(raw string) string {
	u, err := url.Parse(raw)
	if err != nil || u.Scheme != "https" || u.User != nil {
		return ""
	}
	if u.Host == "account.nicovideo.jp" || u.Host == "www.nicovideo.jp" && (u.Path == "" || u.Path == "/") {
		return u.Host
	}
	return ""
}

func (a *application) pastSession() *mygo.Session {
	name := a.past.sessionName
	if name == "" {
		name = "niconeon-official-account-v1"
	}
	return mygo.NewSession(name)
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

func unsafeWebViewEnvironment() bool {
	for _, name := range []string{"WEBVIEW2_USER_DATA_FOLDER", "WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", "WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", "WEBVIEW2_PIPE_FOR_SCRIPT_DEBUGGER"} {
		if os.Getenv(name) != "" {
			return true
		}
	}
	return false
}

// WebView2 completes ClearData on the event loop. Keep that loop alive
// through both a player close and an application quit, then retry once.
func (a *application) guardLogout() {
	off := mygo.App.OnBeforeQuit(func(e *mygo.QuitEvent) {
		if a.past.clearing && !e.SessionEnding {
			e.PreventDefault()
			a.past.afterLogout = mygo.App.Quit
		}
	})
	a.win.OnClosed(off)
	a.win.OnClose(func(e *mygo.CloseEvent) {
		if a.past.clearing {
			e.PreventDefault()
			if a.past.afterLogout == nil {
				a.past.afterLogout = a.win.Close
			}
		}
	})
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
	session, post := a.pastSession(), a.post
	go func() {
		err := session.ClearData(mygo.SiteDataAll)
		post(func() {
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
		})
	}()
}

func (a *application) createPastLogin(restore bool) {
	s := &pastLogin{status: "公式ページを開いています…", resume: restore, startup: restore}
	a.past.login, a.past.status = s, "公式ログイン画面でログインを完了してください。"
	if restore {
		a.past.status = "保存済みのログイン状態を確認中…"
	}
	a.loginChanged()
	s.win = mygo.NewWindow(mygo.WindowOptions{
		Title: "ニコニコ公式ログイン | " + appName, Parent: a.win, Width: 960, Height: 740, MinWidth: 580, MinHeight: 400, Hidden: restore,
		Content: ui.View(func(c *ui.Context) { a.drawPastLogin(c, s) }),
	})
	s.win.OnClose(func(e *mygo.CloseEvent) {
		if a.closed || a.past.login != s || s.view == nil || s.host == "" && s.checking == nil {
			return
		}
		e.PreventDefault()
		s.win.Update(func() {
			if a.past.login != s || a.closed {
				return
			}
			s.win.Hide()
			if s.checking != nil || s.fetch != nil {
				return
			}
			s.resume = true
			switch s.host {
			case "www.nicovideo.jp":
				a.checkPastLogin(s)
			case "account.nicovideo.jp":
				a.loadPastLogin(s, watchHome)
			default:
				a.endPastLogin(nil)
			}
		})
	})
	s.win.OnClosed(func() {
		if a.past.login == s {
			a.endPastLogin(nil)
		}
	})
	v, err := s.win.NewWebView(mygo.WebViewOptions{Page: mygo.PageOptions{
		Session: a.pastSession(), Untrusted: true, DevTools: mygo.DevToolsDisabled, ZoomControl: true,
	}})
	if err != nil {
		a.endPastLogin(errors.New("ログインを開始できません。WebView2 Runtime を確認してください。"))
		return
	}
	s.view = v
	page := v.Page()
	s.eval = page.EvalContext
	page.SetWindowOpenHandler(func(mygo.WindowOpenRequest) *mygo.WindowOptions { return nil })
	page.OnPageTitleUpdated(func(e *mygo.TitleEvent) { e.PreventDefault() })
	page.OnWillNavigate(func(e *mygo.NavigateEvent) {
		if a.past.login != s || s.fetch != nil || s.checking != nil || pastLoginHost(e.URL) == "" {
			e.PreventDefault()
		}
	})
	page.OnDidStartLoad(func(string) {
		s.host, s.status = "", "公式ページを読み込み中…"
		s.win.Invalidate()
	})
	page.OnDidFinishLoad(func() {
		s.host = pastLoginHost(page.URL())
		s.status = "表示中の公式サイト  " + s.host
		if s.host == "" {
			s.status = "公式ページを確認できません。"
		}
		if a.past.login == s && s.resume && s.host == "www.nicovideo.jp" {
			if s.opening != nil {
				s.opening.Stop()
			}
			a.checkPastLogin(s)
		}
		s.win.Invalidate()
	})
	page.OnDidFailLoad(func(*mygo.LoadError) {
		s.host, s.status = "", "公式ページを読み込めませんでした。"
		s.win.Invalidate()
	})
	page.OnRenderProcessGone(func(string) {
		if a.past.login == s {
			a.endPastLogin(errors.New("WebView2 が終了しました。"))
		}
	})
	destination := "https://account.nicovideo.jp/login"
	if restore {
		destination = watchHome
	}
	a.loadPastLogin(s, destination)
}

func (a *application) loadPastLogin(s *pastLogin, destination string) {
	if s.resume {
		post := a.post
		s.opening = time.AfterFunc(16*time.Second, func() {
			post(func() {
				if !a.closed && a.past.login == s && s.resume && s.checking == nil {
					a.endPastLogin(errors.New("公式トップを開けなかったため、ログイン状態を確認できませんでした。"))
				}
			})
		})
	}
	if a.past.loadLogin(s.view.Page(), destination) != nil {
		a.endPastLogin(errors.New("公式ログイン画面を開けませんでした。"))
	}
}

func (a *application) drawPastLogin(c *ui.Context, s *pastLogin) {
	if a.past.login != s || s.fetch != nil {
		return
	}
	ui.Column(c).Fill().Background(c.Theme().Surface).Children(func() {
		ui.Column(c).FillWidth().Padding(12, 16).Gap(6).Children(func() {
			ui.Text(c, "公式サイトでログイン後、公式トップでログインを確認してください。確認済みのログインは Niconeon 専用プロファイルに残ります。").FillWidth().Wrap()
			ui.Text(c, s.status).Role(ui.RoleStatus).FillWidth().Wrap()
			if s.checking != nil || s.view == nil {
				return
			}
			if s.host == "account.nicovideo.jp" && ui.Button(c, "ログイン完了後に公式トップへ").Clicked() {
				s.host = ""
				s.win.Update(func() {
					if a.past.login == s && s.view.Page().LoadURL(watchHome) != nil {
						a.endPastLogin(errors.New("公式トップを開けませんでした。"))
					}
				})
			}
			if s.host == "www.nicovideo.jp" && ui.Button(c, "ログインを確認して閉じる").Clicked() {
				a.checkPastLogin(s)
			}
		})
		if s.view != nil {
			ui.WebView(c, s.view).FillWidth().Grow(1).MinHeight(0)
		}
	})
}

func (a *application) checkPastLogin(s *pastLogin) {
	if a.closed || a.settings.values.Offline || s != a.past.login || s.checking != nil || s.eval == nil || a.past.guard.isStopped() {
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
	go func() {
		defer cancel()
		_, err := eval.request(ctx, "", 0, key)
		post(func() {
			if a.past.login != s || a.closed {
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
			s.fetch = func(ctx context.Context, id string, before int64) (fetchedComments, error) {
				return eval.request(ctx, id, before, key)
			}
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
		})
	}()
}

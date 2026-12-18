package main

import (
	"context"
	"net/url"
	"os"
	"slices"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const pastGoalLabel = "過去コメントを指定件数まで自動取得"

type pastLogin struct {
	win          *mygo.Window
	view         *mygo.WebView
	host, status string
	checking     context.CancelFunc
	fetch        pastFetch
}

func (a *application) drawPastSettings(c *ui.Context) {
	ui.Divider(c)
	ui.Text(c, "過去コメントの自動取得").Bold().Wrap()
	labels := []string{"オフ", "100 件", "300 件", "500 件"}
	label := labels[slices.Index(pastGoals, a.settings.values.PastCommentGoal)]
	ui.Row(c).FillWidth().Wrap().AlignItems(ui.Center).Gap(12).Children(func() {
		if ui.Select(c, &label, labels).Width(116).Label(pastGoalLabel).Changed() {
			if i := slices.Index(labels, label); i >= 0 {
				a.setPastGoal(pastGoals[i])
				c.Invalidate()
			}
		}
		if a.settings.values.PastCommentGoal == 0 || a.settings.values.Offline || a.cache.history == nil {
			return
		}
		if a.past.login == nil {
			if !a.past.guard.isStopped() && ui.Button(c, "ニコニコ公式ログイン").Clicked() && a.win != nil {
				a.win.Update(a.openPastLogin)
			}
		} else if ui.Button(c, "一時ログインを終了").Clicked() {
			a.endPastLogin("")
			c.Invalidate()
		}
	})
	ui.Text(c, "ログイン後に開く動画が対象です。通常分より前の投稿を最大 1 ページ取得し、履歴に保存します。進捗と中止はコメント一覧から操作できます。").FillWidth().Wrap().TextColor(c.Theme().TextMuted)
	if a.settings.values.PastCommentGoal != 0 {
		state := a.past.status
		switch {
		case a.settings.values.Offline:
			state = "オフライン中はログインも自動取得も行いません。"
		case a.cache.history == nil:
			state = "このプロファイルでは履歴を保存できません。"
		case a.past.guard.isStopped():
			state = errPastStopped.Error()
		case state == "":
			state = "未ログイン。公式サイトを WebView2 の一時セッションで開きます。"
		}
		ui.Text(c, state).Role(ui.RoleStatus).FillWidth().Wrap()
	}
}

func (a *application) cancelPast() {
	if p := a.current; p != nil && p.pending != nil && p.pending.past {
		p.cancelLookup()
		p.history.message = "過去コメントの自動取得を中止しました"
		a.invalidateCommentWindow()
	}
}

func (a *application) setPastGoal(n int) {
	if a.closed || !slices.Contains(pastGoals, n) || a.settings.values.PastCommentGoal == n {
		return
	}
	a.cancelPast()
	a.settings.values.PastCommentGoal = n
	if n == 0 {
		a.endPastLogin("")
	}
	a.saveSettings(a.settings.values)
}

func (a *application) endPastLogin(message string) {
	s := a.past.login
	a.past.login, a.past.status = nil, message
	a.cancelPast()
	if s != nil {
		if s.checking != nil {
			s.checking()
		}
		if s.win != nil && !s.win.IsDestroyed() {
			s.win.Update(s.win.Destroy)
		}
	}
	a.invalidateSettingsWindow()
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

func (a *application) openPastLogin() {
	if a.closed || a.win == nil || a.settings.values.Offline || a.settings.values.PastCommentGoal == 0 ||
		a.past.login != nil || a.past.guard.isStopped() || a.cache.history == nil {
		return
	}
	for _, name := range []string{"WEBVIEW2_USER_DATA_FOLDER", "WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", "WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", "WEBVIEW2_PIPE_FOR_SCRIPT_DEBUGGER"} {
		if os.Getenv(name) != "" {
			a.endPastLogin("WebView2 の外部設定があるため一時ログインを開始できません。")
			return
		}
	}
	s := &pastLogin{status: "公式ページを開いています…"}
	a.past.login, a.past.status = s, "公式ログイン画面でログインを完了してください。"
	a.invalidateSettingsWindow()
	s.win = mygo.NewWindow(mygo.WindowOptions{
		Title: "ニコニコ公式ログイン | " + appName, Parent: a.win, Width: 960, Height: 740, MinWidth: 580, MinHeight: 400,
		Content: ui.View(func(c *ui.Context) { a.drawPastLogin(c, s) }),
	})
	s.win.OnClosed(func() {
		if a.past.login == s {
			a.endPastLogin("")
		}
	})
	v, err := s.win.NewWebView(mygo.WebViewOptions{Page: mygo.PageOptions{
		Session: mygo.NewEphemeralSession(), Untrusted: true, DevTools: mygo.DevToolsDisabled, ZoomControl: true,
	}})
	if err != nil {
		a.endPastLogin("一時ログインを開始できません。WebView2 Runtime を確認してください。")
		return
	}
	s.view = v
	page := v.Page()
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
		s.win.Invalidate()
	})
	page.OnDidFailLoad(func(*mygo.LoadError) {
		s.host, s.status = "", "公式ページを読み込めませんでした。"
		s.win.Invalidate()
	})
	page.OnRenderProcessGone(func(string) {
		if a.past.login == s {
			a.endPastLogin("WebView2 が終了しました。")
		}
	})
	if page.LoadURL("https://account.nicovideo.jp/login") != nil {
		a.endPastLogin("公式ログイン画面を開けませんでした。")
	}
}

func (a *application) drawPastLogin(c *ui.Context, s *pastLogin) {
	if a.past.login != s || s.fetch != nil {
		return
	}
	ui.Column(c).Fill().Background(c.Theme().Surface).Children(func() {
		ui.Column(c).FillWidth().Padding(12, 16).Gap(6).Children(func() {
			ui.Text(c, "公式サイトでログイン後、公式トップでログインを確認してください。オフ・オフライン・終了時に一時セッションを閉じます。").FillWidth().Wrap()
			ui.Text(c, s.status).Role(ui.RoleStatus).FillWidth().Wrap()
			if s.checking != nil || s.view == nil {
				return
			}
			if s.host == "account.nicovideo.jp" && ui.Button(c, "ログイン完了後に公式トップへ").Clicked() {
				s.host = ""
				s.win.Update(func() {
					if a.past.login == s && s.view.Page().LoadURL(watchHome) != nil {
						a.endPastLogin("公式トップを開けませんでした。")
					}
				})
			}
			if s.host == "www.nicovideo.jp" && ui.Button(c, "ログインを確認して自動取得を有効にする").Clicked() {
				a.checkPastLogin(s)
			}
		})
		if s.view != nil {
			ui.WebView(c, s.view).FillWidth().Grow(1).MinHeight(0)
		}
	})
}

func (a *application) checkPastLogin(s *pastLogin) {
	ctx, cancel := context.WithTimeout(context.Background(), 16*time.Second)
	s.checking, s.status = cancel, "ログイン状態を確認中…"
	s.win.Invalidate()
	eval := pastEval(s.view.Page().EvalContext)
	key, post := a.cache.history.access.key, a.post
	go func() {
		defer cancel()
		_, err := eval.request(ctx, "", 0, key)
		post(func() {
			if a.past.login != s || a.closed {
				return
			}
			s.checking = nil
			if err != nil {
				if err == errPastLimit {
					a.past.guard.stop()
				}
				a.endPastLogin(errPastLogin.Error())
				return
			}
			s.fetch = func(ctx context.Context, id string, before int64) (fetchedComments, error) {
				return eval.request(ctx, id, before, key)
			}
			a.past.status = "ログイン済み。次の動画から自動取得します。"
			s.win.Hide()
			a.invalidateSettingsWindow()
		})
	}()
}

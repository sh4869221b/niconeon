package main

import (
	"errors"
	"net/url"
	"os"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func (s *pastLogin) close() {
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

func (a *application) clearPastSession() {
	session, post := a.pastSession(), a.post
	go func() {
		err := session.ClearData(mygo.SiteDataAll)
		post(func() { a.finishPastLogout(err) })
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
		if !a.ownsPastLogin(s) || s.view == nil || s.host == "" && s.checking == nil {
			return
		}
		e.PreventDefault()
		s.win.Update(func() {
			if !a.ownsPastLogin(s) {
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
		if a.ownsPastLogin(s) {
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
	a.bindPastLoginPage(s, v.Page())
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
				if a.ownsPastLogin(s) && s.resume && s.checking == nil {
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
	if !a.ownsPastLogin(s) || s.fetch != nil {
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
					if a.ownsPastLogin(s) && s.view.Page().LoadURL(watchHome) != nil {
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

func (a *application) bindPastLoginPage(s *pastLogin, page *mygo.Page) {

	s.eval = page.EvalContext
	page.SetWindowOpenHandler(func(mygo.WindowOpenRequest) *mygo.WindowOptions { return nil })
	page.OnPageTitleUpdated(func(e *mygo.TitleEvent) { e.PreventDefault() })
	page.OnWillNavigate(func(e *mygo.NavigateEvent) {
		if !a.ownsPastLogin(s) || s.fetch != nil || s.checking != nil || pastLoginHost(e.URL) == "" {
			e.PreventDefault()
		}
	})
	page.OnDidStartLoad(func(string) {
		if !a.ownsPastLogin(s) {
			return
		}
		s.host, s.status = "", "公式ページを読み込み中…"
		s.win.Invalidate()
	})
	page.OnDidFinishLoad(func() {
		if !a.ownsPastLogin(s) {
			return
		}
		s.host = pastLoginHost(page.URL())
		s.status = "表示中の公式サイト  " + s.host
		if s.host == "" {
			s.status = "公式ページを確認できません。"
		}
		if s.resume && s.host == "www.nicovideo.jp" {
			if s.opening != nil {
				s.opening.Stop()
			}
			a.checkPastLogin(s)
		}
		s.win.Invalidate()
	})
	page.OnDidFailLoad(func(*mygo.LoadError) {
		if !a.ownsPastLogin(s) {
			return
		}
		s.host, s.status = "", "公式ページを読み込めませんでした。"
		s.win.Invalidate()
	})
	page.OnRenderProcessGone(func(string) {
		if a.ownsPastLogin(s) {
			a.endPastLogin(errors.New("WebView2 が終了しました。"))
		}
	})
}

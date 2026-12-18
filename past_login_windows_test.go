//go:build windows && amd64 && mygo_danmaku_render

package main

import (
	"context"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Exercise the actual settings action, child window and private WebView2.
// Replace just the first navigation with inert HTML. No external login.
func TestWindowsPastLoginFromSettings(t *testing.T) {
	if !mygo.WebViewAvailable() {
		t.Skip("WebView2 Runtime not installed")
	}
	dir, err := mygo.App.Path(mygo.PathUserData)
	if err != nil {
		t.Fatal(err)
	}
	t.Setenv("LOCALAPPDATA", dir)
	a := newApplication()
	s := testHistoryStore(t)
	a.cache.history = &s
	a.preferences = &settingsWindow{}
	loaded := make(chan *mygo.Page, 1)
	a.past.loadLogin = func(page *mygo.Page, url string) error {
		if url != "https://account.nicovideo.jp/login" {
			t.Error("wrong login destination")
		}
		page.OnDidFinishLoad(func() {
			select {
			case loaded <- page:
			default:
			}
		})
		page.LoadHTML("<html><body>Local fixture</body></html>", "")
		return nil
	}
	mygo.RunOnMain(func() {
		a.win = mygo.NewWindow(mygo.WindowOptions{Title: "Login fixture", Width: 800, Height: 600, Content: ui.View(a.draw)})
		a.win.OnClosed(a.close)
		a.post = a.win.Update
		editor := ui.NewTester(a.drawSettingsWindow, 640, 1000)
		if a.past.login != nil {
			t.Error("settings created a login session")
		}
		err = editor.Click("ニコニコ公式ログイン")
	})
	defer a.win.Close()
	if err != nil {
		t.Fatal(err)
	}
	select {
	case page := <-loaded:
		ctx, cancel := context.WithTimeout(t.Context(), 5*time.Second)
		defer cancel()
		value, err := page.EvalContext(ctx, "document.body.textContent")
		if err != nil || value != "Local fixture" {
			t.Fatal("inert WebView2 document did not load")
		}
		mygo.RunOnMain(func() {
			if a.loginLabel() != "ログイン操作中" {
				t.Error("unverified page marked logged in")
			}
			a.setOffline(true)
			if a.past.login != nil || a.loginLabel() != "未ログイン" {
				t.Error("offline did not end login")
			}
		})
	case <-time.After(20 * time.Second):
		mygo.RunOnMain(func() { t.Errorf("WebView2 did not open: %s", a.past.status) })
	}
}

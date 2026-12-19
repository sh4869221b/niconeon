//go:build windows && amd64 && mygo_danmaku_render

package main

import (
	"context"
	"sync/atomic"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Exercise the actual settings action, child window and dedicated WebView2 profile.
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
		a.settings.values.RestorePastLogin = true
		a.start(nil)
		if a.past.login != nil || a.loginLabel() != "ログイン未確認" {
			t.Error("startup with automatic history off must not start WebView2")
		}
		a.setPastGoal(0)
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
		var checks atomic.Int32
		mygo.RunOnMain(func() {
			if a.loginLabel() != "ログイン操作中" {
				t.Error("unverified page marked logged in")
			}
			s := a.past.login
			// Mock only the official URL and result. Close the real child through its
			// native lifecycle; verification and hiding happen in product code.
			s.host = "www.nicovideo.jp"
			s.eval = func(context.Context, string) (any, error) {
				checks.Add(1)
				return "ready", nil
			}
			s.win.Close()
		})
		deadline := time.Now().Add(5 * time.Second)
		for {
			var signedIn bool
			mygo.RunOnMain(func() {
				signedIn = a.loginLabel() == "ログイン済み"
			})
			if signedIn {
				break
			}
			if time.Now().After(deadline) {
				t.Fatal("closing the official window dropped the verified session")
			}
			time.Sleep(10 * time.Millisecond)
		}
		mygo.RunOnMain(func() {
			if checks.Load() != 1 || !a.settings.values.RestorePastLogin {
				t.Error("closing must verify exactly once and save a restore preference")
			}
			a.setOffline(true)
			if a.past.login != nil || a.loginLabel() != "未ログイン" || !a.settings.values.RestorePastLogin {
				t.Error("offline must close WebView2 but keep the preference")
			}
		})
	case <-time.After(20 * time.Second):
		mygo.RunOnMain(func() { t.Errorf("WebView2 did not open: %s", a.past.status) })
	}
}

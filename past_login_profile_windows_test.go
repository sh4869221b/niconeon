//go:build windows && amd64 && mygo_danmaku_render

package main

import (
	"context"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestWindowsPastLoginProfileSurvivesRestart(t *testing.T) {
	if !mygo.WebViewAvailable() {
		t.Skip("WebView2 Runtime not installed")
	}
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Cache-Control", "no-store")
		w.Header().Set("Content-Type", "text/plain")
		if r.URL.Path == "/seed" {
			http.SetCookie(w, &http.Cookie{Name: "niconeon_profile_fixture", Value: "synthetic", Path: "/", MaxAge: 3600, HttpOnly: true})
			w.Write([]byte("seeded"))
			return
		}
		if r.URL.Path == "/state" {
			if c, err := r.Cookie("niconeon_profile_fixture"); err == nil && c.Value == "synthetic" {
				w.Write([]byte("retained"))
				return
			}
			w.Write([]byte("absent"))
			return
		}
		http.NotFound(w, r)
	}))
	defer server.Close()
	profile := t.TempDir()
	for _, stage := range []string{"seed", "verify", "isolated", "logout", "cleared"} {
		ctx, cancel := context.WithTimeout(t.Context(), 30*time.Second)
		cmd := exec.CommandContext(ctx, os.Args[0], "-test.run=^TestWindowsPastLoginFixtureProcess$")
		cmd.Env = append(os.Environ(), "NICONEON_TEST_WEBVIEW_PROFILE="+profile,
			"NICONEON_TEST_WEBVIEW_ORIGIN="+server.URL, "NICONEON_TEST_WEBVIEW_STAGE="+stage)
		out, err := cmd.CombinedOutput()
		cancel()
		if err != nil {
			t.Fatalf("%s fixture: %v\n%s", stage, err, out)
		}
	}
}

func TestWindowsPastLoginFixtureProcess(t *testing.T) {
	origin := os.Getenv("NICONEON_TEST_WEBVIEW_ORIGIN")
	if origin == "" {
		t.Skip("run only from the parent fixture")
	}
	stage := os.Getenv("NICONEON_TEST_WEBVIEW_STAGE")
	a := newApplication()
	if stage == "isolated" {
		a.past.sessionName = "niconeon-alternate-fixture"
	}
	session := a.pastSession()
	if stage == "logout" {
		if err := session.ClearData(mygo.SiteDataAll); err != nil {
			t.Fatal(err)
		}
		return
	}
	endpoint, want := "/state", "absent"
	switch stage {
	case "seed":
		endpoint, want = "/seed", "seeded"
	case "verify":
		want = "retained"
	case "isolated", "cleared":
	default:
		t.Fatal("unexpected fixture stage")
	}
	var win *mygo.Window
	var view *mygo.WebView
	var page *mygo.Page
	var err error
	loaded := make(chan struct{}, 1)
	mygo.RunOnMain(func() {
		win = mygo.NewWindow(mygo.WindowOptions{Title: "Niconeon profile fixture", Width: 480, Height: 320,
			Content: ui.View(func(c *ui.Context) {
				if view != nil {
					ui.WebView(c, view).Fill()
				}
			}),
		})
		view, err = win.NewWebView(mygo.WebViewOptions{Page: mygo.PageOptions{Session: session, Untrusted: true, DevTools: mygo.DevToolsDisabled}})
		if err != nil {
			return
		}
		page = view.Page()
		page.OnDidFinishLoad(func() {
			if page.URL() == origin+endpoint {
				select {
				case loaded <- struct{}{}:
				default:
				}
			}
		})
		err = page.LoadURL(origin + endpoint)
		win.Invalidate()
	})
	defer mygo.RunOnMain(win.Destroy) // close the native controller before this process quits
	if err != nil {
		t.Fatal(err)
	}
	select {
	case <-loaded:
	case <-time.After(12 * time.Second):
		t.Fatal("loopback WebView2 page did not load")
	}
	ctx, cancel := context.WithTimeout(t.Context(), 5*time.Second)
	defer cancel()
	value, err := page.EvalContext(ctx, "document.body.textContent.trim()")
	if err != nil || value != want {
		t.Fatalf("expected WebView2 fixture response %q, got %v (%v)", want, value, err)
	}
}

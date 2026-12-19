package main

import (
	"context"
	"strings"
	"testing"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestPastLoginRestoreSettingRoundTrip(t *testing.T) {
	dir := t.TempDir()
	store, values, err := openSettings(dir)
	if err != nil || values.RestorePastLogin {
		t.Fatalf("new profile: restore=%v, error=%v", values.RestorePastLogin, err)
	}
	values.RestorePastLogin = true
	if err := store.save(values); err != nil {
		t.Fatal(err)
	}
	_, reopened, err := openSettings(dir)
	if err != nil || !reopened.RestorePastLogin {
		t.Fatalf("reopened profile: restore=%v, error=%v", reopened.RestorePastLogin, err)
	}
	a := newApplication()
	a.settings.values = reopened
	if a.loginLabel() != "ログイン未確認" {
		t.Fatal("a saved preference alone must not establish authentication")
	}
	a.setPastGoal(0)
	if a.settings.values.RestorePastLogin {
		t.Fatal("explicitly applying zero again must turn off restoration")
	}
	a.setPastGoal(300)
	a.settings.values.RestorePastLogin = true
	a.setPastGoal(0)
	if a.settings.values.RestorePastLogin {
		t.Fatal("turning off automatic history must disable startup verification")
	}
}

func TestPastLoginUsesSeparatePersistentProfiles(t *testing.T) {
	a, b := newApplication(), newApplication()
	standard := a.pastSession()
	b.past.sessionName = "niconeon-alt-fixture"
	alternate := b.pastSession()
	if standard.IsEphemeral() || alternate.IsEphemeral() || standard == alternate ||
		standard == b.pastSession() || alternate != b.pastSession() {
		t.Fatal("expected a stable WebView profile for each isolated Niconeon profile")
	}
}

func TestStartupLoginDoesNotBlockOrDuplicateAutomaticHistory(t *testing.T) {
	for _, superseded := range []bool{false, true} {
		name := "pending guest result resumes"
		if superseded {
			name = "manual reload invalidates earlier automatic lookup"
		}
		t.Run(name, func(t *testing.T) {
			a, updates, _ := pastPlayer(t)
			a.setPastGoal(1)
			release := make(chan struct{})
			pastCalls := make(chan struct{}, 2)
			s := &pastLogin{resume: true, startup: true, eval: func(ctx context.Context, code string) (any, error) {
				if strings.Contains(code, `("",0,"niconeon_`) {
					select {
					case <-release:
						return "ready", nil
					case <-ctx.Done():
						return nil, ctx.Err()
					}
				}
				// An unrelated UI post (e.g. a cache write notice) can arrive
				// before history finishes. Exercise that ordering explicitly.
				a.post(func() {})
				pastCalls <- struct{}{}
				return map[string]any{"targets": `[{"id":"1","fork":"main"},{"id":"1","fork":"owner"}]`, "page": historyReply(historyFirst, "")}, nil
			}}
			a.past.login = s
			a.checkPastLogin(s)
			p := a.replace(testStream(t), "movie [sm9].mp4", false)
			player := ui.NewTester(a.draw, 800, 500)
			player.Frame()
			waitFor(t, updates)()
			if p.pending != nil || p.history.restore == nil || len(p.cues) != 1 || len(pastCalls) != 0 {
				t.Fatal("guest comments did not appear without waiting for sign-in")
			}
			if superseded {
				p.request("sm9", a)
				for p.pending != nil {
					waitFor(t, updates)()
				}
			}
			close(release)
			for s.checking != nil {
				waitFor(t, updates)()
			}
			if s.fetch == nil {
				t.Fatal("startup login did not finish successfully")
			}
			if superseded {
				if p.pending != nil || len(pastCalls) != 0 {
					t.Fatal("stale automatic history started after a manual reload")
				}
				return
			}
			waitFor(t, pastCalls)
			for p.pending != nil {
				waitFor(t, updates)()
			}
			if p.history.restore != nil || len(pastCalls) != 0 || len(p.cues) != 2 || p.history.period == "" {
				t.Fatalf("expected one history request and two merged comments: extra calls=%d, cues=%d, status=%q", len(pastCalls), len(p.cues), p.history.message)
			}
		})
	}
}

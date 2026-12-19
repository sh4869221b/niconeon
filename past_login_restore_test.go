package main

import "testing"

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
	if a.loginLabel() != "未ログイン" {
		t.Fatal("a saved preference alone must not establish authentication")
	}
	a.setPastGoal(300)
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

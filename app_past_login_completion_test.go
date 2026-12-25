package main

import (
	"context"
	"errors"
	"testing"
)

func TestLoginCheckOnlyCommitsActiveSession(t *testing.T) {
	a := newApplication()
	resumed := 0
	old := &pastLogin{startup: true, afterRestore: func() { resumed++ }}
	next := &pastLogin{startup: true, afterRestore: func() { resumed++ }}
	a.past.login = next
	fetch := func(context.Context, string, int64) (fetchedComments, error) {
		t.Fatal("unexpected fetch")
		return fetchedComments{}, nil
	}
	a.finishPastLoginCheck(old, fetch, nil)
	a.finishPastLoginCheck(old, fetch, errPastLimit)
	if old.fetch != nil || a.settings.values.RestorePastLogin || a.past.guard.isStopped() || resumed != 0 || a.past.login != next {
		t.Fatal("stale response changed login state")
	}
	a.finishPastLoginCheck(next, fetch, nil)
	if next.fetch == nil || next.startup || !a.settings.values.RestorePastLogin || resumed != 1 || next.afterRestore != nil {
		t.Fatal("verified session did not resume exactly once")
	}
	a.finishPastLoginCheck(next, fetch, errPastLogin)
	if a.past.login != nil || a.settings.values.RestorePastLogin || a.past.unknown || resumed != 1 {
		t.Fatal("confirmed logout left a restorable login")
	}
}

func TestLogoutCompletionKeepsIntentUntilClearSucceeds(t *testing.T) {
	for _, err := range []error{nil, errors.New("fixture")} {
		a := newApplication()
		a.settings.values.ClearPastLogin = true
		a.past.clearing = true
		closed := false
		a.past.afterLogout = func() { closed = true }
		a.finishPastLogout(err)
		if a.past.clearing || a.past.afterLogout != nil || closed != (err == nil) || a.settings.values.ClearPastLogin != (err != nil) || a.past.unknown != (err != nil) {
			t.Errorf("clear result %v: closed=%v pending=%v unknown=%v", err, closed, a.settings.values.ClearPastLogin, a.past.unknown)
		}
	}
}

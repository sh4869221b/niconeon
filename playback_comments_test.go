package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"testing"
)

func TestLookupNoticesKeepSavedZeroAndFetchFailureDistinct(t *testing.T) {
	empty := []timedComment{}
	for _, tt := range []struct {
		mode          lookupMode
		result        commentLookup
		notice, saved string
	}{
		{guestLookup, commentLookup{rows: empty}, "表示できるコメントはありません", ""},
		{guestLookup, commentLookup{rows: empty, err: fmt.Errorf("fetch: %w", context.DeadlineExceeded)}, "コメント取得がタイムアウトしました", "保存済みコメント 0 件"},
		{guestLookup, commentLookup{err: context.Canceled}, "コメント取得をキャンセルしました", ""},
		{guestLookup, commentLookup{err: errors.New("network"), fallbackErr: errInvalidCommentCache}, "network", "保存分を使えません"},
		{guestLookup, commentLookup{err: errors.New("network"), fallbackErr: os.ErrNotExist}, "network", ""},
		{offlineLookup, commentLookup{rows: empty}, "オフライン", "保存済みコメント 0 件"},
		{offlineLookup, commentLookup{err: fmt.Errorf("cache: %w", os.ErrNotExist)}, "オフライン・動画のみ（保存分なし）", ""},
		{sidecarFallbackLookup, commentLookup{rows: empty}, "", "保存済みコメント 0 件"},
		{sidecarFallbackLookup, commentLookup{err: errInvalidCommentCache}, "動画のみ（保存分を使えません）", ""},
	} {
		notice, saved := tt.mode.notices(tt.result, 0)
		if notice != tt.notice || saved != tt.saved {
			t.Errorf("mode %d: got (%q, %q), want (%q, %q)", tt.mode, notice, saved, tt.notice, tt.saved)
		}
	}
}

func TestHistoryPlanRejectsChangedGoalOrLogin(t *testing.T) {
	a := newApplication()
	p := &playback{autoFetch: true, id: "sm9"}
	a.current = p
	login := &pastLogin{startup: true}
	a.past.login = login
	a.settings.values.PastCommentGoal = 100
	plan := p.planHistory(a)
	job := &commentJob{}
	a.settings.values.PastCommentGoal = 300
	plan.resume(a, p, job)
	if login.afterRestore != nil || p.history.restore != nil {
		t.Fatal("changed goal scheduled a fetch")
	}
	a.settings.values.PastCommentGoal = 100
	a.past.login = &pastLogin{startup: true}
	plan.resume(a, p, job)
	if login.afterRestore != nil || p.history.restore != nil {
		t.Fatal("replaced login scheduled a fetch")
	}
	a.past.login = login
	plan.resume(a, p, job)
	if login.afterRestore == nil || p.history.restore != job {
		t.Fatal("guest response did not wait for startup verification")
	}
	p.clearComments()
	newer := &commentJob{}
	p.history.restore = newer
	login.afterRestore()
	if p.history.restore != newer {
		t.Fatal("old verification consumed a newer request")
	}
}

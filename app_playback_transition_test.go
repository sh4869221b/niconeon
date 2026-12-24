package main

import "testing"

func TestPlaybackVisibilityTransitionsWithoutWindow(t *testing.T) {
	session := false
	for _, step := range []struct {
		failed, ready, ended, playing, buffering bool
		want playbackVisibilityEvent
		session bool
	}{
		{false, false, false, true, false, playbackVisibilityUnchanged, false},
		{false, true, false, true, true, playbackVisibilityUnchanged, false},
		{false, true, false, true, false, playbackVisibilityStarted, true},
		{false, true, false, false, false, playbackVisibilityUnchanged, true},
		{false, true, false, true, false, playbackVisibilityUnchanged, true},
		{false, true, true, false, false, playbackVisibilityEnded, false},
		{false, true, true, false, false, playbackVisibilityUnchanged, false},
		{false, true, false, true, false, playbackVisibilityStarted, true},
		{true, false, false, false, false, playbackVisibilityFailed, true},
	} {
		event, next := nextPlaybackVisibility(session, step.failed, step.ready, step.ended, step.playing, step.buffering)
		if event != step.want || next != step.session {
			t.Fatalf("snapshot %+v: event=%v session=%v", step, event, next)
		}
		session = next
	}
}

func TestCommentCompletionOwnershipWithoutWindow(t *testing.T) {
	a := newApplication()
	p, other := &playback{id: "sm9"}, &playback{id: "sm9"}
	job, replacement := &commentJob{}, &commentJob{}
	a.current, p.pending = p, job
	if !p.acceptsLookup(a, job, "sm9", false) {
		t.Fatal("current request was rejected")
	}
	a.current = other
	if p.acceptsLookup(a, job, "sm9", false) {
		t.Fatal("new file accepted old comments")
	}
	a.current = p
	p.pending = replacement
	if p.acceptsLookup(a, job, "sm9", false) {
		t.Fatal("superseded request accepted")
	}
	p.pending = job
	a.settings.values.Offline = true
	if p.acceptsLookup(a, job, "sm9", false) {
		t.Fatal("offline change accepted online reply")
	}
	a.settings.values.Offline = false
	if p.acceptsLookup(a, job, "sm1", false) {
		t.Fatal("wrong video accepted")
	}
	a.closed = true
	if p.acceptsLookup(a, job, "sm9", false) {
		t.Fatal("closed app accepted reply")
	}
}

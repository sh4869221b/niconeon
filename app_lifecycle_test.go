package main

import (
	"errors"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestStartupRoutesAndPlayerShutdown(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "日本語 sm9.mp4")
	if err := os.WriteFile(path, []byte("fixture"), 0600); err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct {
		name  string
		args  []string
		route playbackRoute
	}{
		{"default demo", []string{"--demo"}, routeDemo},
		{"explicit demo", []string{"--demo", path}, routeDemo},
		{"movie", []string{path}, routeStartup},
	} {
		t.Run(tc.name, func(t *testing.T) {
			a := newApplication()
			defer a.close()
			if tc.name == "default demo" {
				a.demoPath = path
			}
			calls := 0
			a.openVideo = func(got string) (*ui.VideoPlayer, error) {
				calls++
				if got != path {
					t.Fatalf("decoder received %q, want %q", got, path)
				}
				return testStream(t), nil
			}
			a.openStartup(nil)
			if a.current != nil || calls != 0 {
				t.Fatal("bare startup opened a decoder")
			}
			a.openStartup(tc.args)
			p := a.current
			if calls != 1 || p == nil || p.route != tc.route || p.demo != (tc.route == routeDemo) || p.autoFetch == p.demo {
				t.Fatalf("route=%v player=%v calls=%d", tc.route, p, calls)
			}
			source := p.source
			if _, err := source.Stat(); err != nil {
				t.Fatalf("source unavailable during playback: %v", err)
			}
			a.close()
			if !a.closed || a.current != nil || p.stream != nil {
				t.Fatal("decoder retained after shutdown")
			}
			// A second Close reports os.ErrClosed on both Windows and Unix.
			// Stat on Windows instead returns an invalid-handle error.
			if err := source.Close(); !errors.Is(err, os.ErrClosed) {
				t.Fatalf("source still open: %v", err)
			}
		})
	}
}

func TestFinishSavesHonorsProfileFailuresAndOneDeadline(t *testing.T) {
	completed := func(err error) chan error {
		result := make(chan error, 1)
		result <- err
		return result
	}
	failure := errors.New("fixture")
	for _, tc := range []struct {
		name                              string
		settings, panel, posters, filters chan error
		want                              int
	}{
		{"no writes", nil, nil, nil, nil, 0},
		{"completed", completed(nil), completed(nil), completed(nil), completed(nil), 0},
		{"panel failed", completed(nil), completed(failure), completed(nil), nil, 2},
		{"settings failed", completed(failure), nil, nil, completed(nil), 2},
		{"poster failed", nil, nil, completed(failure), nil, 2},
		{"filter failed", nil, nil, nil, completed(failure), 2},
		{"timeout after error", completed(failure), nil, make(chan error), nil, 3},
		{"timeout before error", make(chan error), nil, nil, completed(failure), 3},
	} {
		t.Run(tc.name, func(t *testing.T) {
			a := newApplication()
			a.settings.done, a.panel.memory.done, a.posters.done, a.filters.done = tc.settings, tc.panel, tc.posters, tc.filters
			if got := a.finishSaves(time.Now().Add(250 * time.Millisecond)); got != tc.want {
				t.Fatalf("exit %d, want %d", got, tc.want)
			}
		})
	}
	a := newApplication()
	a.cache.done = make(chan struct{})
	if got := a.finishSaves(time.Now()); got != 0 {
		t.Fatalf("cache changed exit status to %d", got)
	}
}

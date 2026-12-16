//go:build windows && amd64 && panel_frames && !mygo_danmaku_render

package main

import (
	"bytes"
	"encoding/json"
	"log"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"testing"
	"time"
	"unsafe"

	"github.com/egoist/mygo"
)

// An isolated test entry point using the application's real Windows window,
// renderer, sort worker and save queue. No sleeps, screenshots, extra frames
// or file writes are performed by the log writer or the close callbacks.
type frameObserver struct {
	app    *application
	thread uintptr
	events []panelEvent
}

type panelEvent struct {
	Tick       int64
	Kind       string
	Top        string
	Next       string
	Selected   string
	Place      string
	Descending bool
	Pending    bool
	Closed     bool
	Detail     string
}

var queryClock = syscall.NewLazyDLL("kernel32.dll").NewProc("QueryPerformanceCounter")
var queryThread = syscall.NewLazyDLL("kernel32.dll").NewProc("GetCurrentThreadId")

func (o *frameObserver) record(kind, detail string) {
	var tick int64
	if ok, _, _ := queryClock.Call(uintptr(unsafe.Pointer(&tick))); ok == 0 {
		panic("clock unavailable")
	}
	if thread, _, _ := queryThread.Call(); thread != o.thread {
		panic("expected player UI thread")
	}
	b := &o.app.panel
	e := panelEvent{Tick: tick, Kind: kind, Place: b.place.Top.Name, Descending: b.order.descending,
		Pending: b.pending != nil, Closed: o.app.closed, Detail: detail}
	if l := b.list; l != nil {
		first, last := l.state.Visible()
		if first >= 0 && last >= first && last < len(b.rows) {
			e.Top = b.rows[first].name
			if last > first {
				e.Next = b.rows[first+1].name
			}
		}
		for path := range l.selected.All() {
			e.Selected = filepath.Base(path)
		}
	}
	o.events = append(o.events, e)
}

// MyGo calls its standard frame statistics logger after present, layout,
// and (when active) updating accessibility. Ignore non-frame messages.
func (o *frameObserver) Write(p []byte) (int, error) {
	if bytes.HasPrefix(p, []byte("mygo: frame ")) {
		o.record("frame", strings.TrimSpace(string(p)))
	}
	return len(p), nil
}

func TestMain(_ *testing.M) {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("GITHUB_REPOSITORY") != "sh4869221b/niconeon-mygo" ||
		os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" || os.Getenv("MYGO_FRAME_STATS") != "all" ||
		len(os.Args) < 3 || os.Args[1] != "--profile-dir" {
		panic("requires disposable Actions test profile")
	}
	dir := filepath.Clean(os.Args[2])
	root := filepath.Clean(os.Getenv("PANEL_ROOT"))
	if !filepath.IsAbs(root) || filepath.Dir(dir) != root {
		panic("unexpected test profile")
	}
	mygo.App.SetName(appName)
	a := newApplication()
	a.panel.openDir = openLocalFolder
	a.panel.moveToBin = moveToRecycleBin
	trace := &frameObserver{app: a, events: make([]panelEvent, 0, 256)}
	mygo.App.WhenReady(func() {
		args, err := a.configureProfile(os.Args[1:])
		if err != nil {
			panic(err)
		}
		trace.thread, _, _ = queryThread.Call()
		log.SetFlags(0)
		log.SetOutput(trace)
		a.start(args)
		a.win.OnClose(func(*mygo.CloseEvent) { trace.record("close", "") })
		a.win.OnClosed(func() { trace.record("closed", "") })
		// Only the dedicated "hold" case gates delivery. The folder sort
		// still runs to completion. OnClosed runs a.close before we release
		// the work, so the real stale-result guard sees a closed application.
		if os.Getenv("PANEL_WITHHOLD") == "1" {
			initial, post := a.panel.order, a.post
			var pending []func()
			a.post = func(fn func()) {
				post(func() {
					b := &a.panel
					if !a.closed && b.pending != nil && b.list != nil && b.order != initial {
						trace.record("withheld", "")
						pending = append(pending, fn)
						return
					}
					fn()
				})
			}
			a.win.OnClosed(func() {
				for _, fn := range pending {
					fn()
				}
				trace.record("late", "")
			})
		}
	})
	if err := mygo.App.Run(); err != nil {
		panic(err)
	}
	deadline := time.Now().Add(3 * time.Second)
	err := a.settings.waitForSave(time.Until(deadline))
	for _, done := range []<-chan error{a.panel.memory.done, a.posters.done, a.filters.done} {
		if saveErr := waitForSave(done, time.Until(deadline)); err == nil {
			err = saveErr
		}
	}
	a.cache.wait(time.Until(deadline))
	if err != nil {
		panic(err)
	}
	data, err := json.Marshal(trace.events)
	if err != nil {
		panic(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "trace.json"), data, 0600); err != nil {
		panic(err)
	}
	os.Exit(0)
}

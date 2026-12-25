package main

import (
	"os"
	"path/filepath"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui/video"
)

const appName = "NiconeonMyGo"

type application struct {
	win                *mygo.Window
	current, candidate *playback
	closed, picking    bool
	message, title     string
	settings           appSettings
	cache              appCommentCache
	past               pastComments
	files              commentFileSource
	posters            appPosters
	filters            appTextFilters
	preferences        *settingsWindow
	comments           *commentWindow
	about              *aboutWindow
	shortcuts          *shortcutWindow
	lastFailure        playbackSample
	systemInfo         func() diagnosticSystem
	panel              filePanel
	menuButton         ui.Handle
	fullScreenButton   ui.Handle
	autoFullScreen     bool
	clock              localClock
	demoPath           string
	volume             float64
	muted              bool
	reduceMotion       bool
	openVideo          func(string) (*ui.VideoPlayer, error)
	fetch              fetchComments
	post               func(func())
}

func newApplication() *application {
	values := defaultSettings()
	return &application{
		settings: appSettings{values: values}, volume: values.volume(),
		openVideo: video.Open, fetch: commentSource{}.fetch,
		panel: filePanel{width: defaultPanelWidth},
		past:  pastComments{loadLogin: (*mygo.Page).LoadURL},
	}
}

func (a *application) start(args []string) {
	if exe, err := os.Executable(); err == nil {
		sample := filepath.Join(filepath.Dir(exe), "sync.mp4")
		if info, err := os.Stat(sample); err == nil && info.Mode().IsRegular() {
			a.demoPath = sample
		}
	}
	a.win = mygo.NewWindow(mygo.WindowOptions{
		Title: appName, Width: 1060, Height: 720, MinWidth: 640, MinHeight: 400,
		Content: ui.View(a.draw),
	})
	setAppIcon(a.win)
	// Publish worker results on the player thread. A separate window
	// showing the same comments needs a frame even while paused.
	a.post = func(update func()) {
		a.win.Update(func() {
			update()
			a.invalidateCommentWindow()
		})
	}
	a.guardLogout()
	a.win.OnClosed(a.close)
	a.win.OnFileDrop(a.fileDropped)
	a.restorePastLogin()
	a.openStartup(args)
	if a.panel.open {
		a.showPanelFolder()
	}
	a.win.Invalidate()
}

func (a *application) openStartup(args []string) {
	switch {
	case len(args) == 0:
	case len(args) == 1 && args[0] == "--demo":
		a.open(a.demoPath, routeDemo)
	case len(args) == 2 && args[0] == "--demo":
		a.open(args[1], routeDemo)
	default:
		a.openFrom(args, routeStartup)
	}
}

// Stop accepting UI updates and close the queues before decoder shutdown.
// A native close can dispatch more messages on this same thread.
func (a *application) close() {
	if a.closed {
		return
	}
	a.finishPanelSave()
	a.closed = true
	a.endPastLogin(nil)
	a.panel.cancel()
	if b := a.panel.recycle; b != nil && b.cancel != nil {
		b.cancel()
	}
	a.preferences, a.comments, a.about, a.shortcuts = nil, nil, nil, nil
	if a.cache.queue != nil {
		close(a.cache.queue)
	}
	if a.settings.queue != nil {
		close(a.settings.queue)
	}
	a.discardCandidate()
	if a.current != nil {
		a.current.close()
		a.current = nil
	}
}

// Once the event loop exits, all profile saves share one deadline. Any
// timeout outranks an observed save failure. The guest cache is best effort.
func (a *application) finishSaves(deadline time.Time) int {
	settingsErr := a.settings.waitForSave(time.Until(deadline))
	for _, done := range []<-chan error{a.panel.memory.done, a.posters.done, a.filters.done} {
		if err := waitForSave(done, time.Until(deadline)); settingsErr == nil || err == errSettingsTimeout {
			settingsErr = err
		}
	}
	a.cache.wait(time.Until(deadline))
	switch settingsErr {
	case nil:
		return 0
	case errSettingsTimeout:
		return 3
	default:
		return 2
	}
}

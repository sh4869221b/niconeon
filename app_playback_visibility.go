package main

import "github.com/sh4869221b/niconico-mygo-shared/mygo/ui"

// The automatic full-screen session belongs to the window, not to a
// decoder. A successful switch can continue it without restoring the
// window in between. Any manual toggle relinquishes ownership.
func (a *application) leaveAutoFullScreen() {
	if a.autoFullScreen {
		a.setFullScreen(false)
	}
}

// Observe only the active decoder after Video has processed this frame.
// Preparing a candidate, pausing and resuming are not new starts.
func (a *application) updatePlaybackVisibility(c *ui.Context) {
	p := a.current
	if p == nil || a.closed {
		return
	}
	if p.failure != "" {
		a.leaveAutoFullScreen()
		return
	}
	if !p.ready() {
		return
	}
	s, prefs := p.stream, a.settings.values
	switch {
	case s.Ended():
		if !p.playingSession {
			return
		}
		p.playingSession = false
		a.leaveAutoFullScreen()
		if prefs.OpenPanelOnEnd && !p.seekToEnd && a.candidate == nil && !a.fullScreen() && !a.panel.open {
			a.toggleFilePanel(c)
		}
	case s.Playing() && !s.Buffering():
		if p.playingSession {
			return
		}
		p.playingSession = true
		if a.autoFullScreen && !prefs.AutoFullScreen {
			a.leaveAutoFullScreen()
		}
		if a.fullScreen() || a.panel.recycle != nil {
			return
		}
		if prefs.AutoFullScreen {
			a.setFullScreen(true)
			a.autoFullScreen = true
		} else if prefs.ClosePanelOnStart && a.panel.open {
			// Keep the live visit (including multi-selection, scroll
			// offset and a pending sort) for manual or automatic reopen.
			p.scrub.Cancel()
			a.panel.open = false
			c.Invalidate()
		}
	}
}

// Stop is distinct from pause and from replacing a movie. Run outside
// the frame since shutting down a decoder can dispatch window events.
func (a *application) stopPlayback(p *playback) {
	if a.closed || a.current != p || a.candidate != nil {
		return
	}
	a.leaveAutoFullScreen()
	a.current, a.title, a.message = nil, "", ""
	a.lastFailure = playbackSample{}
	if a.win != nil {
		a.win.SetTitle(appName)
	}
	p.close()
	a.invalidateCommentWindow()
}

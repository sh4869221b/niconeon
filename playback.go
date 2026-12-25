package main

import (
	"context"
	"fmt"
	"os"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/danmaku"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
	media "github.com/sh4869221b/niconico-mygo-shared/playback"
)

// One owner per open file. Every field is UI-thread only. The worker
// publishes a complete immutable cue slice through Window.Update.
type playback struct {
	file, folder, sidecar string
	opened                time.Time
	route                 playbackRoute
	startDeadline         time.Duration
	pendingRate           float64
	failure               string
	stream                *ui.VideoPlayer
	source                *os.File
	scrub                 ui.SliderScrub
	density               commentDensity
	viewport              ui.Rect
	danmaku               danmakuOverlay
	danmakuFPS            int
	preparedComments
	cues, textCues                []danmakuCue
	filtering                     context.CancelFunc
	pending, saving               *commentJob
	history                       commentHistory
	fileSource, fileStatus        string
	id, draft, notice, rateNotice string
	savedNotice                   string
	editing, invalidID            bool
	visible, autoFetch            bool
	demo                          bool
	rewindPending                 bool
	playingSession, seekToEnd     bool
}

func (p *playback) ready() bool {
	return p != nil && p.stream != nil && p.stream.Ready() && !p.stream.Preparing() && p.stream.Err() == nil
}

func (p *playback) close() {
	p.cancelComments()
	p.closeStream()
	*p = playback{}
}

func (p *playback) closeStream() {
	p.danmaku.StopVideo()
	if p.stream != nil {
		p.stream.Close()
		p.stream = nil
	}
	if p.source != nil {
		p.source.Close()
		p.source = nil
	}
}

const nativeStartTimeout = 20 * time.Second

// A startup deadline only requests a view rebuild. The current player checks
// it on that frame, after any visibility change, so an old deadline cannot
// close a replacement stream.
func (p *playback) startExpired(c *ui.Context) bool {
	remaining, expired := p.startWait(c.WindowVisibleTime())
	if remaining > 0 {
		c.After(remaining)
	}
	return expired
}

func (p *playback) startWait(elapsed time.Duration, hidden bool) (remaining time.Duration, expired bool) {
	if p.startDeadline == 0 {
		p.startDeadline = elapsed + nativeStartTimeout
	}
	if hidden {
		return 0, false
	}
	remaining = p.startDeadline - elapsed
	return max(0, remaining), remaining <= 0
}

func (p *playback) seek(at time.Duration) {
	p.scrub.Cancel()
	p.danmaku.rebuildActive()
	s := p.stream
	at = max(0, min(at, s.Duration()))
	p.seekToEnd = at == s.Duration()
	s.Seek(at)
	p.rewindPending = at == 0
	p.finishRewind()
}

// Media Foundation can confirm a short rewind without moving its clock.
// Only defer the check while paused. A playing clock may legitimately
// have advanced by the next frame.
func (p *playback) finishRewind() {
	if !p.rewindPending {
		return
	}
	s := p.stream
	pos, ok := s.ConfirmedPosition()
	p.rewindPending = !ok && s.Paused() && s.Err() == nil
	// On a confirmed miss, move just over MyGo's 1/60 s video tick,
	// then request zero immediately. Later user input always wins.
	const step = 17 * time.Millisecond
	if ok && pos > 0 && pos < step && pos+step < s.Duration() {
		s.Seek(pos + step)
		s.Seek(0)
	}
}

func (p *playback) toggle() {
	p.rewindPending = false
	p.scrub.Cancel()
	p.danmaku.Prewarm.Reset()
	if p.stream.Playing() {
		p.stream.Pause()
	} else {
		p.seekToEnd = false
		p.stream.Play()
	}
}

func (p *playback) setRate(rate float64) bool {
	if err := p.stream.TrySetRate(rate); err != nil {
		p.rateNotice = fmt.Sprintf("この動画では Windows が %g× を受け付けませんでした。現在は %g× です。", rate, p.stream.Rate())
		return false
	}
	p.rateNotice = ""
	return true
}

func (p *playback) setVisible(visible bool) {
	p.visible = visible
	p.danmaku.invalidateLayout()
}

// The first ready picture is still paused until Present releases PrepareStart.
// Try the preference once before playback, even if this source rejects it.
func (p *playback) applyPendingRate() {
	if p.pendingRate != 0 && p.stream.Ready() && p.stream.Err() == nil {
		p.setRate(p.pendingRate)
		p.pendingRate = 0
	}
}

// Draw the local picture first. The overlay and the slider use the same
// media position, including while paused. The media engine applies speed.
func (p *playback) drawVideo(c *ui.Context) time.Duration {
	s := p.stream
	var current time.Duration
	ui.Box(c).FillWidth().Grow(1).MinWidth(0).MinHeight(0).Clip().Children(func() {
		view := ui.Video(c, s).Fill().Fit(ui.Contain).Background(ui.RGB(0, 0, 0))
		p.applyPendingRate()
		p.finishRewind()
		vw, vh := s.Size()
		if !s.Ready() || s.Preparing() || s.Err() != nil || vw <= 0 || vh <= 0 {
			current = s.Position()
			p.danmaku.StopVideo()
			if s.Err() == nil && p.visible && len(p.cues) > 0 && (s.Preparing() || !s.Ready()) {
				view.DrawOver(func(painter *ui.Painter, r ui.Rect) {
					if p.stream != s || !p.visible || s.Err() != nil || s.Ready() && !s.Preparing() {
						return
					}
					w, h := vw, vh
					if w <= 0 || h <= 0 {
						w, h = 16, 9
					}
					p.danmaku.syncSource(p.cues)
					p.danmaku.prepareOpening(danmaku.Bounds(r, media.VideoBounds(r, w, h)), painter.Scale())
				})
			} else {
				p.danmaku.cancelOpening()
			}
			return
		}
		view.HitTest(func(x, y float32, r ui.Rect) bool {
			picture := media.VideoBounds(r, vw, vh)
			return x >= picture.X && x < picture.X+picture.W && y >= picture.Y && y < picture.Y+picture.H
		}).Cursor(ui.CursorPointer)
		if view.Clicked() {
			p.toggle()
			c.Invalidate()
		}
		if !p.visible || len(p.cues) == 0 {
			current = s.Position()
			p.danmaku.StopVideo()
			return
		}
		if !s.Playing() || s.Buffering() {
			p.danmaku.Prewarm.Reset()
		}
		r := p.viewport
		picture := media.VideoBounds(r, vw, vh)
		canvas := danmaku.Bounds(r, picture)
		p.danmaku.syncSource(p.cues)
		current = p.danmaku.DrawVideo(c, canvas, p.danmaku.cues, s, p.danmakuFPS, p.danmaku.openingBatch(canvas, c.RenderScale()))
		if p.allCues != nil && p.danmaku.dragSource(c, canvas, picture) {
			p.toggle()
			c.Invalidate()
		}
		view.DrawOver(func(_ *ui.Painter, r ui.Rect) {
			r.X, r.Y = 0, 0
			if p.viewport != r {
				p.viewport = r
				c.Invalidate()
			}
		})
	})
	return current
}

func (p *playback) drawSeekSlider(c *ui.Context, current, duration time.Duration, preparing, showDensity bool, minWidth float32) (time.Duration, bool) {
	if preparing || duration <= 0 || !c.WindowActive() {
		p.scrub.Cancel()
	}
	if duration <= 0 {
		return 0, false
	}
	seconds := current.Seconds()
	slider := ui.ScrubSlider(c, &seconds, 0, duration.Seconds(), &p.scrub).Grow(1).MinWidth(minWidth).
		Label("再生位置").Value(media.FormatTime(current)).Disabled(preparing).KeyboardStep(5, 30)
	const keys = "矢印: 5秒移動 / Page Up・Down: 30秒移動 / Home・End: 先頭・末尾"
	if showDensity {
		hint := p.drawCommentDensity(c, slider, current, duration)
		slider.Description(hint + "\n" + keys)
		if slider.FocusVisible() {
			hint += "\n" + keys
		}
		slider.Tooltip(hint)
	} else {
		slider.Tooltip(keys)
	}
	changed := slider.Changed()
	return time.Duration(seconds * float64(time.Second)), changed
}

func playerToggleShortcut(c *ui.Context, key ui.Key) bool {
	return c.Shortcut(0, key) && !c.ShortcutRepeated()
}

func playerToggleButton(c *ui.Context, button ui.Element) bool {
	// Handle activation keys before the button turns them into clicks.
	space := button.Shortcut(0, ui.KeySpace) && !c.ShortcutRepeated()
	enter := button.Shortcut(0, ui.KeyEnter) && !c.ShortcutRepeated()
	return button.Clicked() || space || enter
}

func formatCommentTime(at time.Duration) string {
	stamp := media.FormatTime(at)
	if ms := at.Milliseconds() % 1000; ms != 0 {
		stamp += fmt.Sprintf(".%03d", ms)
	}
	return stamp
}

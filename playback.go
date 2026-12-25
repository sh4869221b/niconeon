package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"strings"
	"time"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconico-mygo-shared/danmaku"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
	media "github.com/sh4869221b/niconico-mygo-shared/playback"
)

type fetchComments func(context.Context, string) (fetchedComments, error)

type commentJob struct {
	cancel     context.CancelFunc
	manualFile bool
	history    bool
	past       bool
}

// One owner per open file. Every field is UI-thread only. The worker
// publishes a complete immutable cue slice through Window.Update.
type playback struct {
	file, folder, sidecar         string
	opened                        time.Time
	route                         playbackRoute
	startDeadline                 time.Duration
	pendingRate                   float64
	failure                       string
	stream                        *ui.VideoPlayer
	source                        *os.File
	scrub                         ui.SliderScrub
	density                       commentDensity
	viewport                      ui.Rect
	danmaku                       danmakuOverlay
	danmakuFPS                    int
	cues, textCues, allCues       []danmakuCue
	bodies                        []string
	posters                       posterByRow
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

func (p *playback) cancel() {
	p.danmaku.cancelOpening()
	if p.filtering != nil {
		p.filtering()
		p.filtering = nil
	}
	p.bodies, p.textCues, p.posters = nil, nil, nil
	p.density = commentDensity{}
	p.saving = nil // Ignore notifications from a previous request.
	p.cancelLookup()
}

func (p *playback) cancelLookup() {
	if p.pending != nil {
		if p.pending.history {
			p.history.message = ""
		} else if !p.pending.manualFile {
			p.notice = ""
		}
		p.pending.cancel()
		p.pending = nil
	}
}

func (p *playback) close() {
	p.cancel()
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
	elapsed, hidden := c.WindowVisibleTime()
	if p.startDeadline == 0 {
		p.startDeadline = elapsed + nativeStartTimeout
	}
	if hidden {
		return false
	}
	remaining := p.startDeadline - elapsed
	if remaining <= 0 {
		return true
	}
	c.After(remaining)
	return false
}

func (p *playback) request(raw string, a *application) {
	id := strings.ToLower(strings.TrimSpace(raw))
	// Validation belongs to the editor. Keep the active source/status intact
	// if the viewer cancels an invalid edit.
	p.invalidID = !mediafile.ValidID(id)
	if p.invalidID {
		return
	}
	p.id, p.draft, p.editing = id, id, false
	p.sidecar = "" // An explicit ID or retry bypasses automatic detection.
	p.loadComments(a)
}

func (p *playback) clearComments() {
	p.cancel()
	p.fileSource, p.fileStatus = "", ""
	p.history = commentHistory{}
	p.notice = ""
	p.cues, p.allCues, p.danmaku, p.savedNotice = nil, nil, danmakuOverlay{}, ""
}

func (p *playback) loadComments(a *application) {
	a.invalidateCommentWindow()
	if p.sidecar != "" {
		p.readCommentFile(a, p.sidecar, true)
		return
	}
	p.lookupID(a, false)
}

// All ID-based entry points select the source here, including manual IDs and retry.
// A mode change invalidates the job even on an offline → online round trip
// for the same ID. Workers never consult mutable player or settings state.
// acceptsLookup is the owner-thread commit gate for a completed request.
func (p *playback) acceptsLookup(a *application, job *commentJob, id string, offline bool) bool {
	return !a.closed && a.current == p && p.pending == job && p.id == id && a.settings.values.Offline == offline
}

func (p *playback) lookupID(a *application, localFallback bool) {
	login, goal := a.past.login, a.settings.values.PastCommentGoal
	automatic := p.autoFetch && (login == nil || login.startup || login.fetch != nil && login.checking == nil)
	p.clearComments()
	p.autoFetch = false
	id, offline := p.id, a.settings.values.Offline
	cacheOnly := offline || localFallback
	p.notice = "取得中…"
	if offline {
		p.notice = "オフライン・保存分を確認中…"
	} else if cacheOnly {
		p.notice = "保存分を確認中…"
	}
	ctx, cancel := context.WithCancel(context.Background())
	job := &commentJob{cancel: cancel}
	p.pending = job
	fetch, cache, post := a.fetch, a.cache.reader(id), a.post
	canImport := a.cache.history != nil
	go func() {
		defer cancel()
		result := cache.lookup(ctx, id, cacheOnly, fetch)
		cues, bodies, posters := prepareComments(result.rows)
		var seed []timedComment
		if canImport && result.snapshot != nil {
			seed = historySeed(result.rows)
		}
		post(func() {
			// A decoder can pump queued UI updates during shutdown, after
			// the save queue closes but before the current file is released.
			if !p.acceptsLookup(a, job, id, offline) {
				return
			}
			p.pending = nil
			if result.rows != nil {
				p.allCues, p.bodies, p.posters = cues, bodies, posters
				p.filterText(a)
			}
			if err := result.err; cacheOnly || err != nil {
				prefix := ""
				if offline {
					prefix = "オフライン・"
				}
				switch {
				case cacheOnly && errors.Is(err, os.ErrNotExist):
					p.notice = prefix + "動画のみ（保存分なし）"
				case cacheOnly && err != nil:
					p.notice = prefix + "動画のみ（保存分を使えません）"
				case offline:
					p.notice = "オフライン"
				case cacheOnly:
					p.notice = ""
				case errors.Is(err, context.DeadlineExceeded):
					p.notice = "コメント取得がタイムアウトしました"
				case errors.Is(err, context.Canceled):
					p.notice = "コメント取得をキャンセルしました"
				default:
					p.notice = err.Error()
				}
				if result.rows != nil {
					p.savedNotice = fmt.Sprintf("保存済みコメント %d 件", len(cues))
				} else if result.fallbackErr != nil && !errors.Is(result.fallbackErr, os.ErrNotExist) {
					p.savedNotice = "保存分を使えません"
				}
				return
			}
			if len(cues) == 0 {
				p.notice = "表示できるコメントはありません"
			} else {
				p.notice = fmt.Sprintf("コメント %d 件", len(cues))
			}
			if result.snapshot != nil {
				p.history.seed = seed
				a.cache.enqueue(*result.snapshot, p, job, post)
			}
			if automatic && login == a.past.login && goal == a.settings.values.PastCommentGoal {
				if login != nil && login.startup && login.fetch == nil && goal > 0 {
					// The regular comments are already displayed. Wait only for the
					// startup verification, not for another guest request or poll.
					p.history.restore = job
					login.afterRestore = func() {
						if !a.closed && a.current == p && p.id == id &&
							p.history.restore == job && goal == a.settings.values.PastCommentGoal {
							p.history.restore = nil
							p.startHistory(a, automaticHistory)
						}
					}
				} else {
					p.startHistory(a, automaticHistory)
				}
			}
		})
	}()
}

// Hold the original text and poster tokens for future edits without retaining
// the commands, metadata or the whole queued cache snapshot.
func prepareComments(rows []timedComment) ([]danmakuCue, []string, posterByRow) {
	bodies := make([]string, len(rows))
	var posters posterByRow
	for i := range rows {
		bodies[i] = rows[i].Body
		if rows[i].poster != "" {
			if posters == nil {
				posters = make(posterByRow, len(rows))
			}
			posters[i] = rows[i].poster
		}
	}
	return makeDanmakuCues(rows), bodies, posters
}

// All sources and successful edits use the same path. Keep the last
// complete overlay during an edit. A new source starts with no visible cues
// until its text matches are known. Never run regexps in the frame loop.
func (p *playback) filterText(a *application) {
	if p.allCues == nil {
		return // demo or no comments loaded yet
	}
	if p.filtering != nil {
		p.filtering()
		p.filtering = nil
	}
	rules, cues, bodies, post := a.filters.rules, p.allCues, p.bodies, a.post
	if len(rules) == 0 || len(cues) == 0 {
		p.textCues = cues
		p.filterPosters(a.posters.entries)
		return
	}
	ctx, cancel := context.WithCancel(context.Background())
	p.filtering = cancel
	go func() {
		visible := rules.filter(ctx, cues, bodies)
		if ctx.Err() != nil {
			return
		}
		post(func() {
			defer cancel()
			if ctx.Err() != nil || a.closed || a.current != p {
				return
			}
			p.filtering = nil
			p.textCues = visible
			p.filterPosters(a.posters.entries)
		})
	}()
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

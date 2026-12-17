package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"strconv"
	"strings"
	"time"

	"github.com/egoist/mygo/ui"
)

type fetchComments func(context.Context, string) (fetchedComments, error)

type commentJob struct {
	cancel     context.CancelFunc
	manualFile bool
	history    bool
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
	cues, textCues, allCues       []danmakuCue
	bodies                        []string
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
	if p.filtering != nil {
		p.filtering()
		p.filtering = nil
	}
	p.bodies, p.textCues = nil, nil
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
	p.invalidID = !validID.MatchString(id)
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
func (p *playback) lookupID(a *application, localFallback bool) {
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
		cues, bodies := prepareComments(result.rows)
		var seed []timedComment
		if canImport && result.snapshot != nil {
			seed = historySeed(result.rows)
		}
		post(func() {
			// A decoder can pump queued UI updates during shutdown, after
			// the save queue closes but before the current file is released.
			if a.closed || a.current != p || p.pending != job || p.id != id || a.settings.values.Offline != offline {
				return
			}
			p.pending = nil
			if result.rows != nil {
				p.allCues, p.bodies = cues, bodies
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
		})
	}()
}

// Hold just the original text for future edits, without retaining
// the commands, metadata or the whole queued cache snapshot.
func prepareComments(rows []timedComment) ([]danmakuCue, []string) {
	bodies := make([]string, len(rows))
	for i := range rows {
		bodies[i] = rows[i].Body
	}
	return makeDanmakuCues(rows), bodies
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
	p.danmaku.prewarm.reset()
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
	// Media Foundation resumes at the engine's default rate. In this
	// MyGo version TrySetRate checks and changes only the current rate.
	// SetRate also sets the default, but must only see accepted values.
	p.stream.SetRate(rate)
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
		current = s.Position()
		vw, vh := s.Size()
		if !s.Ready() || s.Preparing() || s.Err() != nil || vw <= 0 || vh <= 0 {
			return
		}
		view.HitTest(func(x, y float32, r ui.Rect) bool {
			picture := videoBounds(r, vw, vh)
			return x >= picture.X && x < picture.X+picture.W && y >= picture.Y && y < picture.Y+picture.H
		}).Cursor(ui.CursorPointer)
		if view.Clicked() {
			p.toggle()
			c.Invalidate()
		}
		if !p.visible || len(p.cues) == 0 {
			return
		}
		canPrepare := s.Playing() && !s.Buffering()
		if !canPrepare {
			p.danmaku.prewarm.reset()
		}
		ms := current.Milliseconds()
		r := p.viewport
		picture := videoBounds(r, vw, vh)
		canvas := danmakuBounds(r, picture)
		p.danmaku.draw(c, canvas, p.cues, ms)
		if p.allCues != nil && p.danmaku.dragSource(c, canvas, picture) {
			p.toggle()
			c.Invalidate()
		}
		revision, frame := p.danmaku.prewarm.revision, c.Now()
		view.DrawOver(func(painter *ui.Painter, r ui.Rect) {
			r.X, r.Y = 0, 0
			if p.viewport != r {
				p.viewport = r
				c.Invalidate()
			}
			if canPrepare && p.stream == s && p.visible && s.Playing() && !s.Preparing() && !s.Buffering() {
				p.danmaku.prepareFrame(danmakuBounds(r, videoBounds(r, vw, vh)), painter.Scale(), p.cues, ms, frame, revision)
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
		Label("再生位置").Value(formatPlaybackTime(current)).Disabled(preparing).KeyboardStep(5, 30)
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

func formatPlaybackDuration(d time.Duration) string {
	if d <= 0 {
		return "—"
	}
	return formatPlaybackTime(d)
}

// The list and seek bar use the original video time. A scrolling cue
// enters a second before that time, even for a comment recorded at zero.
func (cue danmakuCue) commentTime() time.Duration {
	ms := cue.start
	if cue.style.position == scrollComment {
		ms += scrollLeadMS
	}
	return time.Duration(ms) * time.Millisecond
}

func formatCommentTime(at time.Duration) string {
	stamp := formatPlaybackTime(at)
	if ms := at.Milliseconds() % 1000; ms != 0 {
		stamp += fmt.Sprintf(".%03d", ms)
	}
	return stamp
}

func formatPlaybackTime(d time.Duration) string {
	s := int(max(0, d) / time.Second)
	if s >= 3600 {
		var buf [24]byte
		text := strconv.AppendInt(buf[:0], int64(s/3600), 10)
		text = appendClockField(text, s/60%60)
		return string(appendClockField(text, s%60))
	}
	return formatMinutes(s)
}

func formatMinutes(s int) string {
	var buf [24]byte
	return string(appendClockField(strconv.AppendInt(buf[:0], int64(s/60), 10), s%60))
}

func appendClockField(dst []byte, n int) []byte {
	return append(dst, ':', '0'+byte(n/10), '0'+byte(n%10))
}

func videoBounds(r ui.Rect, w, h int) ui.Rect {
	if w <= 0 || h <= 0 || r.W <= 0 || r.H <= 0 {
		return r
	}
	scale := min(r.W/float32(w), r.H/float32(h))
	width, height := float32(w)*scale, float32(h)*scale
	return ui.Rect{X: r.X + (r.W-width)/2, Y: r.Y + (r.H-height)/2, W: width, H: height}
}

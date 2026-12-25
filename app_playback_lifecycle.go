package main

import (
	"errors"
	"path/filepath"
	"strings"
	"time"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func (a *application) open(path string, route playbackRoute) {
	if a.closed || a.panel.recycle != nil {
		return
	}
	// Even a rejected selection supersedes an earlier, still loading file.
	a.discardCandidate()
	start := time.Now()
	source, err := openLocalVideo(path)
	if err != nil {
		code := issueInput
		if errors.Is(err, errUnreadable) {
			code = issueRead
		}
		a.failedOpen(route, start, code)
		a.message = err.Error()
		return
	}
	stream, err := a.openVideo(source.Name())
	if err != nil {
		source.Close()
		a.failedOpen(route, start, mediaIssue(err))
		a.message = "Windows の動画再生機能で開けませんでした"
		return
	}
	p := a.replace(stream, source.Name(), route == routeDemo)
	p.source, p.opened, p.route = source, start, route
}

func (a *application) replace(stream *ui.VideoPlayer, path string, demo bool) *playback {
	a.lastFailure = playbackSample{}
	p := &playback{file: filepath.Base(path), stream: stream, demo: demo, opened: time.Now()}
	if filepath.IsAbs(path) {
		p.folder = filepath.Dir(path)
	}
	if rate := a.settings.values.rate(); rate != stream.Rate() {
		p.pendingRate = rate
	}
	if demo {
		p.route = routeDemo
		p.cues, p.notice = demoCues(), "同期デモ（合成コメント・通信なし）"
	} else {
		id, conflict := mediafile.VideoID(p.file)
		p.id, p.draft = id, id
		if conflict {
			p.notice = "動画IDが複数あるため、動画のみ再生します"
		} else if id == "" {
			p.notice = "ID なし・ローカル再生"
		}
		// Derive just one sibling from the validated absolute video path.
		// Don't open it until the candidate becomes the active player.
		ext := filepath.Ext(path)
		if !conflict && p.file != ext && a.files.open != nil && filepath.IsAbs(path) {
			p.sidecar = strings.TrimSuffix(path, ext) + ".comments.json"
		}
		p.autoFetch = id != "" || p.sidecar != ""
	}
	stream.PrepareStart(0)
	if a.current != nil && a.current.stream != nil && !stream.Ready() {
		stream.Pause()
		stream.SetMuted(true)
		a.candidate, a.message = p, ""
		return p
	}
	a.activate(p)
	return p
}

func (a *application) discardCandidate() {
	if a.candidate != nil {
		a.candidate.close()
		a.candidate = nil
	}
}

func (a *application) activate(p *playback) {
	if a.current != nil {
		a.current.close()
	}
	// A candidate stays hidden through its prepared still. Read the latest
	// preference here, including any toggle made while it was loading.
	p.visible = !a.settings.values.DanmakuHidden
	a.current, a.message, a.title = p, "", ""
	a.lastFailure = playbackSample{}
	if w := a.comments; w != nil {
		w.registered = false
		a.posters.message = ""
		a.invalidateCommentWindow()
	}
	a.applyAudio(p.stream)
	// Only the active movie may open its local sibling. Start the existing
	// asynchronous read now so an early reply can overlap video preparation.
	// A missing file leaves the ID lookup to drawComments after readiness.
	if p.visible && p.autoFetch && p.sidecar != "" && p.stream.Err() == nil && (!p.stream.Ready() || p.stream.Preparing()) {
		p.readCommentFile(a, p.sidecar, true)
	}
}

// Video advances the native decoder even when hidden. drawPlayer will submit
// the first decoded picture for Present. Keep the candidate paused and muted
// until the frame after that acknowledgement. Late decoder wakes only request
// a redraw, so they can never commit an earlier selection.
func (a *application) prepareSwitch(c *ui.Context, p *playback) {
	s := p.stream
	ui.Video(c, s).Hidden(true)
	if failure := a.startFailure(c, p); failure != "" {
		a.discardCandidate()
		a.message = failure
		return
	}
	p.applyPendingRate()
	if !s.Ready() || s.Preparing() {
		return
	}
	a.candidate = nil
	a.activate(p)
	s.Play()
}

func (a *application) startFailure(c *ui.Context, p *playback) string {
	if err := p.stream.Err(); err != nil {
		code := mediaIssue(err)
		a.lastFailure = p.sample(a.candidate == p, code)
		if code == issueAudio {
			return "音声出力先がありません。Windows の音声設定を確認してください（0xC00D36FA）"
		}
		return "動画を再生できません。ファイルの破損や対応形式を確認してください。"
	}
	if !p.stream.Ready() || p.stream.Preparing() {
		if p.stream.Ended() {
			a.lastFailure = p.sample(a.candidate == p, issueNoFrame)
			return "動画の最初のフレームを読み取れません"
		}
		if p.startExpired(c) {
			a.lastFailure = p.sample(a.candidate == p, issueTimeout)
			return "動画の準備がタイムアウトしました。別の動画を開いてください。"
		}
	}
	return ""
}

// A failed replacement is discarded without touching the playing movie.
// A failure on the active decoder releases its file and comment work once.
func (a *application) checkCurrent(c *ui.Context, p *playback) {
	if p.failure != "" {
		return
	}
	p.failure = a.startFailure(c, p)
	if p.failure == "" {
		return
	}
	p.cancelComments()
	p.closeStream()
	p.cues, p.danmaku = nil, danmakuOverlay{}
	a.invalidateCommentWindow()
}

func (a *application) toggleMute(s *ui.VideoPlayer) {
	a.muted = !a.muted
	a.applyAudio(s)
}

// MyGo holds muted videos still when Windows animation effects are off.
// For a user-started movie silence only the output in that mode. Always
// apply the new mute before raising the volume, or zero it before unmuting.
func (a *application) applyAudio(s *ui.VideoPlayer) {
	if a.muted && a.reduceMotion {
		s.SetVolume(0).SetMuted(false)
	} else {
		s.SetMuted(a.muted).SetVolume(a.volume)
	}
}

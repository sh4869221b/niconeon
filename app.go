package main

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui/video"
	media "github.com/sh4869221b/niconico-mygo-shared/playback"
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
	switch {
	case len(args) == 0:
	case len(args) == 1 && args[0] == "--demo":
		a.open(a.demoPath, routeDemo)
	case len(args) == 2 && args[0] == "--demo":
		a.open(args[1], routeDemo)
	default:
		a.openFrom(args, routeStartup)
	}
	if a.panel.open {
		a.showPanelFolder()
	}
	a.win.Invalidate()
}

func (a *application) fileDropped(ev *mygo.FileDropEvent) {
	// Media Foundation can dispatch an OLE drop while closing a failed
	// candidate. Return from the drop before touching either decoder.
	paths := slices.Clone(ev.Paths)
	a.post(func() {
		if !a.closed {
			a.openFrom(paths, routeDrop)
		}
	})
}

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

func (a *application) choose() {
	start := time.Now()
	a.pickFile("動画を開く", mygo.FileFilter{Name: "動画ファイル", Extensions: videoExtensions}, func(paths []string, err error) {
		if err != nil {
			a.discardCandidate()
			a.failedOpen(routePicker, start, issuePicker)
			a.message = "ファイル選択画面を開けませんでした"
		} else {
			a.openSelection(paths)
		}
	})
}

func (a *application) pickFile(title string, filter mygo.FileFilter, selected func([]string, error)) {
	a.pick(mygo.OpenDialogOptions{Title: title, Filters: []mygo.FileFilter{filter}}, selected)
}

func (a *application) pick(opts mygo.OpenDialogOptions, selected func([]string, error)) {
	if a.picking || a.closed || a.win == nil || a.panel.recycle != nil {
		return
	}
	a.picking = true
	// Dialog.Open can run a nested event loop. Keep it outside the frame.
	opts.Parent = a.win
	go func() {
		paths, err := mygo.Dialog.Open(opts)
		a.post(func() {
			a.picking = false
			if !a.closed {
				selected(paths, err)
			}
		})
	}()
}

func (a *application) openSelection(paths []string) {
	a.openFrom(paths, routePicker)
}

func (a *application) openFrom(paths []string, route playbackRoute) {
	if a.panel.recycle != nil {
		return
	}
	switch len(paths) {
	case 0: // Picker cancelled.
	case 1:
		a.open(paths[0], route)
	default:
		a.discardCandidate()
		a.failedOpen(route, time.Now(), issueInput)
		a.message = "動画を 1 本だけ選んでください"
	}
}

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
		id, conflict := fileVideoID(p.file)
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

func (a *application) setDanmakuVisible(visible bool) {
	if a.closed || a.settings.values.DanmakuHidden == !visible {
		return
	}
	if a.current != nil {
		a.current.setVisible(visible)
	}
	a.settings.values.DanmakuHidden = !visible
	a.saveSettings(a.settings.values)
}

func (a *application) drawOffline(c *ui.Context) {
	offline := a.settings.values.Offline
	if ui.Checkbox(c, &offline, "オフラインモード").Tooltip("通信せず、コメントファイルや保存分を使います").Changed() {
		a.setOffline(offline)
		c.Invalidate()
	}
}

func (a *application) setOffline(offline bool) {
	if a.closed || a.settings.values.Offline == offline {
		return
	}
	// Keep a loaded file or a manual selection. Restart automatic work,
	// including a pending sibling read for a video without an ID.
	if p := a.current; p != nil && (p.id != "" || p.sidecar != "") && !p.usingCommentFile() {
		p.clearComments()
		p.autoFetch = true
	}
	if offline {
		a.cache.stopWrites()
		a.endPastLogin(nil)
	}
	a.panel.thumbnails.stop()
	a.settings.values.Offline = offline
	if !offline {
		a.restorePastLogin()
	}
	a.invalidateCommentWindow()
	a.saveSettings(a.settings.values)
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

func (a *application) setTitle(state string) {
	if a.win != nil && a.title != state {
		a.title = state
		a.win.SetTitle(a.current.file + "  ・  " + state + "  |  " + appName)
	}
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

func (a *application) draw(c *ui.Context) {
	if reduced := c.Preferences().ReduceMotion; reduced != a.reduceMotion {
		a.reduceMotion = reduced
		if p := a.current; p != nil && p.stream != nil {
			a.applyAudio(p.stream)
		}
	}
	if a.candidate != nil {
		a.prepareSwitch(c, a.candidate)
	}
	t := c.Theme()
	menuOpen := false
	// Full screen temporarily hides the split. Keep the user's choice and
	// preferred width even when the window was maximized or width-limited.
	full := a.fullScreen()
	showPanel := a.panel.open && !full
	fullScreenFocused := a.fullScreenButton.Focused(c)
	a.drawPanes(c, showPanel, func(root ui.Element) {
		// Keep the controls' identities and keyboard focus when an
		// asynchronous save adds or clears the status above them.
		ui.Text(c, a.settings.notice).Padding(6, 12).Role(ui.RoleStatus).Wrap().Hidden(a.settings.notice == "")
		ui.Text(c, a.panel.memory.notice).Padding(6, 12).Role(ui.RoleStatus).Wrap().Hidden(a.panel.memory.notice == "")
		ui.Text(c, a.posters.notice).Padding(6, 12).Role(ui.RoleStatus).Wrap().Hidden(a.posters.notice == "")
		ui.Text(c, a.filters.notice).Padding(6, 12).Role(ui.RoleStatus).Wrap().Hidden(a.filters.notice == "" || a.filters.open)
		if p := a.current; p != nil {
			ui.Row(c).FillWidth().Padding(3, 12).Gap(6).AlignItems(ui.Center).Children(func() {
				// Let the NG drop target expand into the filename without
				// covering the danmaku toggle or moving it during a drag.
				a.drawHeaderButtons(c, p)
				// Keep a rejected switch within the header so the active
				// picture and its comments retain their size and position.
				ui.Column(c).Grow(1).MinWidth(0).Height(38).Justify(ui.Center).Children(func() {
					ui.Text(c, p.file).FillWidth().SingleLine().TruncateMiddle().Tooltip(p.file)
					status := a.message
					if status == "" && a.candidate != nil {
						status = "次の動画を準備中…"
					}
					if status != "" {
						ui.Text(c, status).FillWidth().SingleLine().FontSize(12).Role(ui.RoleStatus).Tooltip(status)
					}
				})
				a.clock.draw(c, full)
				menuOpen = a.drawPlayerMenu(c, root)
			})
			a.drawPlayer(c, p, menuOpen, showPanel)
			// Hiding or restoring the split replaces the button. Keep it
			// focused unless the file list already took focus back.
			if fullScreenFocused && root.Focused() {
				if button := c.Resolve(a.fullScreenButton); button.Valid() {
					button.Focus()
				}
			}
		} else {
			a.clock.draw(c, full).Absolute().Top(8).Right(12)
			ui.Text(c, a.message).Padding(6, 12).Role(ui.RoleStatus).Wrap().Hidden(a.message == "")
			ui.Column(c).Fill().Gap(14).AlignItems(ui.Center).Justify(ui.Center).Children(func() {
				ui.Text(c, "Niconeon").Bold().FontSize(32)
				ui.Text(c, "動画をここにドロップ  ·  MP4 / M4V / MOV").TextColor(t.TextMuted)
				ui.Row(c).Gap(10).Children(func() {
					if ui.PrimaryButton(c, "動画を開く").Tooltip("Ctrl+O").Disabled(a.picking).Clicked() {
						a.choose()
					}
					menuOpen = a.drawPlayerMenu(c, root)
				})
				ui.Text(c, "右クリック または Shift+F10 でメニューを開く").TextColor(t.TextMuted)
				hint := "同名の .comments.json がなければ、動画IDから公開コメントを取得します。"
				if a.settings.values.Offline {
					hint = "オフライン：通信せず、同名の .comments.json や保存分を使います。"
				}
				ui.Text(c, hint).TextColor(t.TextMuted).Padding(0, 12).TextAlign(ui.Center).Wrap()
			})
		}
		a.drawTextFilters(c)
	})
	a.updatePlaybackVisibility(c)
	a.trackPanel(c)
	a.syncSettingsSpeed()
	if a.panel.recycle != nil {
		a.drawRecycle(c)
		return
	}
	if menuOpen {
		return
	}
	if c.Shortcut(ui.Ctrl, ui.KeyO) && !c.ShortcutRepeated() {
		a.choose()
	}
	if playerToggleShortcut(c, ui.KeyF11) {
		a.setFullScreen(!a.fullScreen())
	} else if playerToggleShortcut(c, ui.KeyEscape) && a.fullScreen() {
		a.setFullScreen(false)
	}
}

func (a *application) fullScreen() bool {
	return a.win != nil && a.win.IsFullScreen()
}

func (a *application) setFullScreen(on bool) {
	a.autoFullScreen = false
	if a.win == nil {
		return
	}
	if a.panel.open && a.current != nil {
		// The slider in the old layout won't receive the pointer release.
		a.current.scrub.Cancel()
	}
	a.win.Update(func() { a.win.SetFullScreen(on) })
}

func (a *application) drawPlayer(c *ui.Context, p *playback, menuOpen, showPanel bool) {
	s := p.stream
	if p.failure == "" {
		p.failure = a.startFailure(c, p)
		if p.failure != "" {
			p.cancel()
			p.closeStream()
			p.cues, p.allCues, p.danmaku = nil, nil, danmakuOverlay{}
			a.invalidateCommentWindow()
		}
	}
	// A completely covered image is culled by D3D11 and never gets a
	// Present. Use the normal video slot for the prepared still, without
	// painting the previous video's comments over it.
	var at time.Duration
	previewing := a.candidate != nil && a.candidate.stream.Ready()
	if previewing {
		a.candidate.drawVideo(c)
		if p.failure != "" {
			return
		}
		at = s.Position()
	} else if p.failure != "" {
		a.setTitle("再生エラー")
		a.drawPlayerStatus(c, p.failure)
		return
	} else {
		// A new file or comment request replaces the overlay. Use the
		// current preference even on the first frame after a reply.
		p.danmaku.setFontSize(a.settings.values.DanmakuFontSize)
		p.danmakuFPS = a.settings.values.DanmakuFPS
		at = p.drawVideo(c)
	}
	if s.Err() != nil {
		// Release the failed player before submitting another picture.
		c.Invalidate()
		return
	}
	if !s.Ready() || s.Preparing() {
		a.setTitle("準備中")
		a.drawPlayerStatus(c, "動画を準備中…")
		return
	}
	switch {
	case s.Ended():
		a.setTitle("再生終了")
	case s.Playing():
		a.setTitle("再生中")
	default:
		a.setTitle("一時停止")
	}
	duration := s.Duration()
	ui.Row(c).FillWidth().Padding(5, 12, 3, 12).Gap(6).Wrap().AlignItems(ui.Center).Children(func() {
		// Keep play, track and elapsed time together. Prefer a long track
		// for pointer seeking, letting this group shrink in a split pane.
		// When the file panel is open, share the available width with
		// the split before sacrificing vertical space for another row.
		timeline := float32(580)
		if showPanel {
			timeline = max(300, timeline-a.panel.width)
		}
		var play ui.Element
		ui.Row(c).Basis(timeline).MinWidth(0).Grow(1).Gap(6).AlignItems(ui.Center).Children(func() {
			play = playButton(c, s.Playing())
			if playerToggleButton(c, play) {
				p.toggle()
				c.Invalidate()
			}
			showDensity := !previewing && !a.settings.values.CommentDensityHidden
			// Keep enough track for the density graph even without a split.
			const minSeek = 96
			if target, changed := p.drawSeekSlider(c, at, duration, s.Preparing(), showDensity, minSeek); changed {
				p.seek(target)
				c.Invalidate()
			}
			if preview, ok := p.scrub.Preview(); ok {
				at = time.Duration(preview * float64(time.Second))
			}
			// Reserve the full clock width so crossing 10:00 or 1:00:00
			// during a drag cannot move the seek target under the pointer.
			end := media.FormatDuration(duration)
			clockWidth, _ := c.MeasureText(0, ui.Span{Text: end + " / " + end})
			ui.Text(c, media.FormatTime(at)+" / "+end).MinWidth(clockWidth).TextAlign(ui.End)
		})
		drawControls := func() {
			p.drawSeekButtons(c, play, duration)
			playerHint(c, play, a.drawRate(c, "再生速度"), "再生速度")
			if playerToggleButton(c, a.muteButton(c, play)) {
				a.toggleMute(s)
				c.Invalidate()
			}
			volume := a.volume * 100
			slider := ui.Slider(c, &volume, 0, 100).Step(1).Width(80).Label("音量")
			if playerHint(c, play, slider, "音量 "+strconv.Itoa(int(volume+0.5))+"%").Changed() {
				a.volume = volume / 100
				a.applyAudio(s)
			}
			a.drawFullScreenButton(c, play)
		}
		// Wrap the whole group below the seek bar and clock in a narrow pane.
		ui.Row(c).Gap(6).AlignItems(ui.Center).Children(drawControls)
	})
	if p.rateNotice != "" {
		ui.Text(c, p.rateNotice).Role(ui.RoleStatus).Padding(2, 12).Wrap()
	}
	a.drawComments(c, p)
	if !menuOpen && a.panel.recycle == nil && !c.FocusTakesText() && !a.panel.region.FocusWithin(c) {
		if playerToggleShortcut(c, ui.KeySpace) {
			p.toggle()
			c.Invalidate()
		}
		if playerToggleShortcut(c, ui.KeyM) {
			a.toggleMute(s)
			c.Invalidate()
		}
	}
	if !c.WindowActive() {
		p.scrub.Cancel()
	} else if seconds, released := p.scrub.Commit(); released && duration > 0 {
		p.seek(time.Duration(seconds * float64(time.Second)))
		c.Invalidate()
	}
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

func (a *application) drawPlayerStatus(c *ui.Context, notice string) {
	ui.Text(c, notice).Role(ui.RoleStatus).Padding(10, 12).Wrap()
}

func (a *application) drawComments(c *ui.Context, p *playback) {
	// Loading and source/error reporting never depend on opening the menu.
	if p.autoFetch && (p.sidecar != "" || p.visible || a.settings.values.Offline) {
		p.loadComments(a)
	}
	if p.editing {
		a.drawVideoID(c, p)
	}
	a.drawCommentStatus(c, p)
}

// Shared presentation only. Opening the list must never trigger a fetch.
func (a *application) drawCommentStatus(c *ui.Context, p *playback) {
	ui.Row(c).FillWidth().Padding(2, 12, 8, 12).Gap(8).Wrap().AlignItems(ui.Center).Children(func() {
		if a.settings.values.Offline && !strings.HasPrefix(p.notice, "オフライン") {
			ui.Text(c, "オフライン").Role(ui.RoleStatus)
		}
		if p.id != "" {
			ui.Text(c, p.id).Bold()
		}
		ui.Text(c, a.loginLabel()).Role(ui.RoleStatus).TextColor(c.Theme().TextMuted)
		if p.savedNotice != "" {
			ui.Text(c, p.savedNotice).Role(ui.RoleStatus).Bold()
		}
		if p.fileSource != "" {
			ui.Text(c, p.fileSource).Role(ui.RoleStatus).Bold()
		}
		if p.fileStatus != "" {
			ui.Text(c, p.fileStatus).Role(ui.RoleStatus).Wrap()
		}
		if a.posters.writing {
			ui.Text(c, "NG保存中…").Role(ui.RoleStatus)
		}
		if p.filtering != nil {
			ui.Text(c, "本文を照合中…").Role(ui.RoleStatus)
		} else if hidden := len(p.allCues) - len(p.textCues); hidden > 0 {
			ui.Text(c, fmt.Sprintf("本文で非表示 %d 件", hidden)).Role(ui.RoleStatus)
		}
		if hidden := len(p.textCues) - len(p.cues); hidden > 0 {
			ui.Text(c, fmt.Sprintf("NG非表示 %d 件", hidden)).Role(ui.RoleStatus)
		}
		if p.notice != "" {
			ui.Text(c, p.notice).Role(ui.RoleStatus).TextColor(c.Theme().TextMuted).Grow(1).MinWidth(160).Wrap()
		}
	})
}

// The sample's counter and short tone mark each whole media second.
// Only the explicit offline demo uses these in-memory cues.
func demoCues() []danmakuCue {
	var rows []timedComment
	for second := 0; second < 16; second += 8 {
		ms := int64(second * 1000)
		// Keep the same bottom captions for comparing all three sizes.
		first, last := "medium", "medium"
		if second == 8 {
			first, last = "big", "small"
		}
		rows = append(rows,
			timedComment{Body: fmt.Sprintf("%02d 秒  ・  上固定", second), VposMs: ms, Commands: []string{"ue", "yellow"}},
			timedComment{Body: fmt.Sprintf("下固定  ・  %02d 秒", second+1), VposMs: ms + 1000, Commands: []string{"shita", first}},
			timedComment{Body: "右から左へ  ←  同期テスト", VposMs: ms + 4000, Commands: []string{"cyan"}},
			timedComment{Body: "速度を変えてみよう", VposMs: ms + 4300, Commands: []string{"pink"}},
			timedComment{Body: "シークしても同じ位置", VposMs: ms + 4700},
			timedComment{Body: fmt.Sprintf("下固定  ・  %02d 秒", second+5), VposMs: ms + 5000, Commands: []string{"shita", last}},
		)
	}
	return makeDanmakuCues(rows)
}

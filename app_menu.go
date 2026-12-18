package main

import (
	"strconv"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Both triggers use MyGo's in-window menu. The video keeps presenting
// while it is open, including during keyboard navigation.
func (a *application) drawPlayerMenu(c *ui.Context, root ui.Element) bool {
	const shortcut = "メニュー（右クリック / Shift+F10）"
	hint := shortcut
	p, e := a.current, &a.posters
	canDrop := p != nil && p.visible && p.allCues != nil && e.save != nil && !e.writing && c.WindowActive()
	dropping := canDrop && p.danmaku.drag.moving && p.danmaku.drag.token != ""
	if canDrop {
		hint = shortcut + "　弾幕をここにドラッグしてNG登録"
	}
	var button ui.Element
	if p == nil || dropping {
		label := "メニュー"
		if dropping {
			label = "NGにドロップ"
		}
		button = ui.Button(c, label).Width(122).Label("メニュー").Tooltip(hint)
	} else {
		button = playerIcon(c, ui.ButtonBase(c), menuSymbol, "メニュー").Tooltip(hint)
	}
	button.KeyShortcuts(ui.Shift, ui.KeyF10).Bind(&a.menuButton)
	if canDrop {
		if _, over := ui.DragOver[*posterDrag](button); over {
			button.Background(c.Theme().Accent).TextColor(c.Theme().AccentText)
		}
		if drag, ok := ui.Drop[*posterDrag](button); ok && drag == &p.danmaku.drag {
			a.changePoster(drag.token, true)
		}
	}

	// A chosen item disappears before its editor closes. Restore focus to
	// the visible button on the first build without that editor. Tying this
	// to the button also drops the request when the movie changes.
	hadEditor := ui.Local(button, "player-editor", func() bool { return false })
	editing := a.filters.open || p != nil && p.editing
	if *hadEditor && !editing {
		button.Focus()
	}
	*hadEditor = editing

	shown := false
	build := func(m *ui.Menu) {
		// Dismiss on deactivation, but keep both triggers registered.
		// MyGo dispatches the press that returns from settings using
		// the last frame, when the player was still inactive.
		if !c.WindowActive() {
			return
		}
		if !shown {
			shown = true
			dismissMenuOnPress(c)
		}
		a.playerMenu(c, m)
	}
	panel := func(panel ui.Element) { panel.Label("プレーヤーメニュー") }
	// Opening the keyboard menu takes pointer capture away from a moving
	// comment. Let the drag finish before the panel can replace its source.
	if p == nil || !p.danmaku.drag.moving {
		root.PopoverMenu(build, ui.PopoverMenuOptions{Panel: panel})
	}
	button.PopoverMenuButton(build, ui.PopoverMenuButtonOptions{Panel: panel})
	return shown || a.panel.menuOpen
}

// A press outside either menu must not also reach the picture, a slider,
// a comment or a different file row.
func dismissMenuOnPress(c *ui.Context) {
	ui.Overlay(c, func() {
		ui.Box(c.Key("dismiss-player-menu")).Absolute().Fill().KeepFocus().AccessHidden(true).Clicked()
	})
}

func (a *application) playerMenu(c *ui.Context, m *ui.Menu) {
	p := a.current
	ready := p.ready()
	if m.Item("動画を開く").Shortcut(ui.Ctrl, ui.KeyO).Disabled(a.picking).Chosen() {
		a.choose()
	}
	if p == nil && a.demoPath != "" && m.Item("同期デモ").Disabled(a.picking).Chosen() {
		a.open(a.demoPath, routeDemo)
	}
	if ready && (a.settings.values.AutoFullScreen || a.autoFullScreen) &&
		m.Item("再生を停止").ID("stop").Disabled(a.candidate != nil || a.picking).Chosen() {
		a.post(func() {
			if a.panel.recycle == nil {
				a.stopPlayback(p)
			}
		})
	}
	if ready && !p.demo {
		if m.Item("コメントを開く").Tooltip("yt-dlp のニコニコ .comments.json を選択").
			Disabled(a.picking || a.candidate != nil).Chosen() {
			a.chooseComments(p)
		}
		if m.Item("動画IDを指定").Trailing(p.id).Chosen() {
			p.draft, p.editing, p.invalidID = p.id, true, false
		}
		canRetry := p.pending == nil && (len(p.allCues) == 0 || p.savedNotice != "")
		if p.id != "" && !p.autoFetch && (p.usingCommentFile() || canRetry) {
			retry := "再取得"
			if a.settings.values.Offline {
				retry = "再読み込み"
			}
			if p.usingCommentFile() {
				retry = a.commentAction()
			}
			if m.Item(retry).Chosen() {
				p.request(p.id, a)
			}
		}
	}
	// An asynchronous lookup can add or remove the retry item. Keep the
	// highlight on the same action as the list changes.
	m.Separator()
	if m.Item("コメント一覧・NGユーザー").ID("posters").Tooltip("コメント一覧を別のウィンドウで開く").Chosen() {
		a.openCommentWindow()
	}
	if a.posters.undo != "" && m.Item("NG登録を取り消す").ID("undo").Disabled(a.posters.writing).Chosen() {
		a.changePoster(a.posters.undo, false)
	}
	if m.Item("本文フィルター").ID("filters").Disabled(a.filters.save == nil || a.filters.writing).Chosen() {
		e := &a.filters
		e.open, e.number, e.draft, e.message = true, 0, "", ""
		e.list = ui.ListState{}
		e.field.Focus(c)
	}
	m.Separator()
	fullScreen := a.fullScreen()
	if m.Item("ファイルパネル").ID("file-panel").Disabled(fullScreen).Checked(a.panel.open && !fullScreen).Chosen() {
		a.toggleFilePanel(c)
	}
	if m.Item(shortcutTitle).ID("shortcuts").Tooltip("キーと操作の一覧を別のウィンドウで開く").Chosen() {
		a.openShortcutWindow()
	}
	if m.Item(aboutTitle).ID("about").Tooltip("出典・依存ライセンス・診断情報を確認").Chosen() {
		a.openAboutWindow()
	}
	if m.Item("設定").ID("settings").Tooltip("設定を別のウィンドウで開く").Chosen() {
		a.openSettingsWindow(settingsHome)
	}
	offline := a.settings.values.Offline
	if m.Item("オフラインモード").ID("offline").Checked(offline).Tooltip("通信せず、コメントファイルや保存分を使います").Chosen() {
		a.setOffline(!offline)
	}
	if p != nil {
		value := strconv.Itoa(int(a.settings.values.DanmakuFontSize))
		if m.Item("文字サイズ " + value).ID("size").Tooltip("弾幕の標準文字サイズを変更").Chosen() {
			a.openSettingsWindow(settingsFont)
		}
		if m.Item("速度を編集").ID("rates").Disabled(!ready).Tooltip("再生速度を追加・削除・初期化").Chosen() {
			a.openSettingsWindow(settingsRates)
		}
	}
	if m.Item("全画面").ID("fullscreen").Shortcut(0, ui.KeyF11).Checked(fullScreen).Chosen() {
		a.setFullScreen(!fullScreen)
	}
}

func (a *application) commentAction() string {
	if a.settings.values.Offline {
		return "保存分を表示"
	}
	return "コメント取得"
}

// Key each editor independently of its position in the overlay. During
// selection it shares the layer with the closing menu for one build.
// The next build must retain both the opener and the input selection.
func (a *application) drawVideoID(c *ui.Context, p *playback) {
	ui.Modal(c.Key(p), &p.editing, func() {
		ui.Text(c, "動画IDを指定").Bold().FontSize(18)
		a.drawOffline(c)
		ui.Row(c).Gap(8).AlignItems(ui.Center).Children(func() {
			input := ui.TextInput(c.Key(p), &p.draft).Placeholder("例  sm9").Label("動画ID").MaxLength(64).Width(180).AutoFocus()
			if input.Changed() {
				p.invalidID = false
			}
			if ui.PrimaryButton(c, a.commentAction()).Clicked() || input.Submitted() {
				p.request(p.draft, a)
				c.Invalidate()
			}
			if ui.Button(c, "閉じる").Clicked() || input.Shortcut(0, ui.KeyEscape) {
				p.editing = false
				c.Invalidate()
			}
		})
		if p.invalidID {
			ui.Text(c, errInvalidID.Error()).Role(ui.RoleStatus).Wrap()
		}
	}).Label("動画IDの指定")
}

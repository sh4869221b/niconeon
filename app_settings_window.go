package main

import (
	"strconv"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

type settingsTarget int

const (
	settingsHome settingsTarget = iota
	settingsFont
	settingsRates
)

// Only uncommitted input belongs to this window. Every action reads the
// current player and the latest settings, even after a movie switch.
type settingsWindow struct {
	win     *mygo.Window
	visible ui.Handle
	font    fontSizeEditor
	past    pastGoalEditor
	rates   rateEditor
	// Last player state sent to this window. A zero speed means unavailable.
	speed      float64
	rateNotice string
}

func (a *application) openSettingsWindow(target settingsTarget) {
	if a.closed {
		return
	}
	e := a.preferences
	if e == nil {
		e = &settingsWindow{}
		e.font.draft = strconv.Itoa(int(a.settings.values.DanmakuFontSize))
		e.past.draft = strconv.Itoa(a.settings.values.PastCommentGoal)
		e.rates.remove = rateLabel(a.settings.values.rate())
		// Request just one initial target. AutoFocus on the checkbox
		// would take focus back on the first frame's second layout pass.
		if target == settingsHome {
			e.visible.Focus()
		}
		a.preferences = e
	}
	switch target {
	case settingsFont:
		e.font.field.SelectAll()
	case settingsRates:
		e.rates.field.SelectAll()
	}

	a.showPlayerWindow(&e.win, mygo.WindowOptions{
		Title: "設定 | " + appName,
		Width: 496, Height: 560, MinWidth: 440, MinHeight: 360,
		Content: ui.View(a.drawSettingsWindow),
	}, func() { a.preferences = nil })
}

func (a *application) invalidateSettingsWindow() {
	if e := a.preferences; e != nil && e.win != nil {
		e.win.Invalidate()
	}
}

// A movie can start, fail or reject a saved speed without a settings
// change. Refresh the other window on those transitions, not every frame.
func (a *application) syncSettingsSpeed() {
	e := a.preferences
	if e == nil {
		return
	}
	var speed float64
	var notice string
	if p := a.current; p.ready() {
		speed, notice = p.stream.Rate(), p.rateNotice
	}
	if e.speed != speed || e.rateNotice != notice {
		e.speed, e.rateNotice = speed, notice
		a.invalidateSettingsWindow()
	}
}

func (a *application) drawSettingsWindow(c *ui.Context) {
	e := a.preferences
	if a.closed || e == nil {
		return
	}
	t := c.Theme()
	ui.Column(c).Fill().Background(t.Background).Children(func() {
		ui.Scroll(c).FillWidth().Grow(1).MinHeight(0).Padding(20).Gap(10).Children(func() {
			ui.Text(c, "コメント").Bold().FontSize(18)
			ui.Row(c).FillWidth().Gap(14).Wrap().Children(func() {
				visible := !a.settings.values.DanmakuHidden
				if ui.Checkbox(c, &visible, "弾幕を表示").Bind(&e.visible).Changed() {
					a.setDanmakuVisible(visible)
					c.Invalidate()
				}
				a.drawOffline(c)
				density := !a.settings.values.CommentDensityHidden
				if ui.Checkbox(c, &density, "コメント密度").Tooltip("シークバーに読み込み済みのコメント数を時間帯ごとに表示します").Changed() {
					a.settings.values.CommentDensityHidden = !density
					a.saveSettings(a.settings.values)
					c.Invalidate()
				}
			})
			a.drawFontSize(c, &e.font)
			ui.Divider(c)
			ready := a.current.ready()
			ui.Row(c).FillWidth().Gap(16).AlignItems(ui.Center).Children(func() {
				ui.Text(c, "再生速度").Bold().FontSize(18).AccessHidden(true)
				if ready {
					a.drawRate(c, "設定の再生速度").Tooltip("再生速度")
				}
			})
			if ready {
				a.drawRateEditor(c, &e.rates)
			} else {
				ui.Text(c, "動画を開くと再生速度を編集できます。").TextColor(t.TextMuted)
			}
			ui.Divider(c)
			ui.Text(c, "再生時の表示").Bold().FontSize(18)
			a.drawDanmakuFPS(c)
			v := &a.settings.values
			option := func(value *bool, label string, disabled bool) {
				if ui.Checkbox(c, value, label).Disabled(disabled).Changed() {
					a.saveSettings(*v)
					c.Invalidate()
				}
			}
			option(&v.ClosePanelOnStart, "再生開始時にファイルパネルを閉じる", v.AutoFullScreen)
			option(&v.OpenPanelOnEnd, "再生終了時にファイルパネルを開く", v.AutoFullScreen)
			option(&v.AutoFullScreen, "再生中だけ自動で全画面にする", v.ClosePanelOnStart || v.OpenPanelOnEnd)
			ui.Text(c, "全画面を解除すると元のパネル表示に戻るため、自動全画面とパネルの自動開閉は併用できません。").FillWidth().Wrap().TextColor(t.TextMuted)
			a.drawPastSettings(c)
		})
		ui.Divider(c)
		ui.Row(c).FillWidth().Shrink(0).Padding(12, 20).Gap(12).AlignItems(ui.Center).Children(func() {
			notice := a.settings.notice
			if notice == "" {
				notice = "確定した変更を自動保存します。"
				if a.settings.writing != nil {
					notice = "設定を保存中…"
				}
			}
			ui.Text(c, notice).Role(ui.RoleStatus).Grow(1).MinWidth(0).Wrap()
			if ui.Button(c, "閉じる").Clicked() || playerToggleShortcut(c, ui.KeyEscape) {
				if e.win != nil {
					e.win.Update(e.win.Close)
				} else {
					a.preferences = nil
					a.menuButton.Focus()
				}
			}
		})
	})
}

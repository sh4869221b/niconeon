package main

import (
	"strconv"

	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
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
	win   *mygo.Window
	font  fontSizeEditor
	rates rateEditor
	speed float64 // last available player speed, zero while unavailable
}

func (a *application) openSettingsWindow(target settingsTarget) {
	if a.closed {
		return
	}
	e := a.preferences
	if e == nil {
		e = &settingsWindow{}
		e.font.draft = strconv.Itoa(int(a.settings.values.DanmakuFontSize))
		e.rates.remove = rateLabel(a.settings.values.rate())
		a.preferences = e
	}
	switch target {
	case settingsFont:
		e.font.field.SelectAll()
	case settingsRates:
		e.rates.field.SelectAll()
	}

	// Showing or activating a native window can run another frame. Let
	// the menu finish closing first. All requests share the same editor,
	// even if more than one arrives before this turn of the event loop.
	if a.win != nil {
		a.win.Update(func() {
			if a.closed || a.win.IsDestroyed() || a.preferences != e {
				return
			}
			if e.win != nil {
				e.win.Focus() // also restores a minimized window on Windows
				return
			}
			e.win = mygo.NewWindow(mygo.WindowOptions{
				Title: "設定 | " + appName, Parent: a.win,
				Width: 496, Height: 560, MinWidth: 440, MinHeight: 360,
				Content: ui.View(a.drawSettingsWindow),
			})
			e.win.OnClose(func(*mygo.CloseEvent) {
				// Return from the active editor without taking focus from
				// another app or an already active player control.
				if e.win.IsFocused() && !a.win.IsDestroyed() && !a.win.IsMinimized() {
					a.win.Focus()
					a.menuButton.Focus()
				}
			})
			e.win.OnClosed(func() {
				a.preferences = nil
			})
		})
	}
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
	if a.current.ready() {
		speed = a.current.stream.Rate()
	}
	if e.speed != speed {
		e.speed = speed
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
			ui.Row(c).FillWidth().Gap(20).Wrap().Children(func() {
				visible := !a.settings.values.DanmakuHidden
				if ui.Checkbox(c, &visible, "弾幕を表示").AutoFocus().Changed() {
					a.setDanmakuVisible(visible)
					c.Invalidate()
				}
				a.drawOffline(c)
			})
			a.drawFontSize(c, &e.font)
			ui.Divider(c)
			ready := a.current.ready()
			ui.Row(c).FillWidth().Gap(16).AlignItems(ui.Center).Children(func() {
				ui.Text(c, "再生速度").Bold().FontSize(18).AccessHidden(true)
				if ready {
					a.drawRate(c, "設定の再生速度")
				}
			})
			if ready {
				a.drawRateEditor(c, &e.rates)
			} else {
				ui.Text(c, "動画を開くと再生速度を編集できます。").TextColor(t.TextMuted)
			}
		})
		ui.Divider(c)
		ui.Row(c).FillWidth().Shrink(0).Padding(12, 20).Gap(12).AlignItems(ui.Center).Children(func() {
			notice := a.settings.notice
			if notice == "" {
				notice = "変更は自動で保存されます。"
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

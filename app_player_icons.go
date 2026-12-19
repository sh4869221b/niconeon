package main

import (
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Original 24-unit symbols. Parse once, and let MyGo rasterize at the
// window's DPI using the control's foreground (including dark themes).
func playerSymbol(shapes string) *ui.SVG {
	return ui.MustParseSVG([]byte(`<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">` + shapes + `</svg>`))
}

const five = `<path d="M14.5 9H10l-.5 4h3a2.5 2.5 0 1 1 0 5H10" stroke-width="1.7"/>`

const speaker = `<path d="M3 9h4l5-4v14l-5-4H3z" fill="currentColor"/>`

var (
	openSymbol           = playerSymbol(`<path d="M3 18V6q0-2 2-2h4l3 3h7q2 0 2 2M3 18l3-7h16l-3 8H4q-1 0-1-1Z"/>`)
	commentsSymbol       = playerSymbol(`<path d="M5 4h14q2 0 2 2v9q0 2-2 2h-8l-5 4v-4H5q-2 0-2-2V6q0-2 2-2ZM7 9h10M7 13h6"/>`)
	hiddenCommentsSymbol = playerSymbol(`<path d="M8 4h11q2 0 2 2v10m-5 1h-5l-5 4v-4H5q-2 0-2-2V7m10 2h4M3 3l18 18"/>`)
	menuSymbol           = playerSymbol(`<path d="M5 12h.1M12 12h.1M19 12h.1" stroke-width="4"/>`)
	startSymbol          = playerSymbol(`<path d="M5 5v14"/><path d="M19 5 8 12l11 7Z" fill="currentColor"/>`)
	backFiveSymbol       = playerSymbol(five + `<path d="M12 2 8 5l4 3M8 5h5a8 8 0 1 1-8 8"/>`)
	forwardFiveSymbol    = playerSymbol(five + `<path d="M12 2l4 3-4 3M16 5h-5a8 8 0 1 0 8 8"/>`)
	playSymbol           = playerSymbol(`<path d="M7 5l12 7-12 7Z" fill="currentColor"/>`)
	pauseSymbol          = playerSymbol(`<path d="M8 6v12M16 6v12" stroke-width="4"/>`)
	volumeZeroSymbol     = playerSymbol(speaker)
	volumeLowSymbol      = playerSymbol(speaker + `<path d="M16 9q3 3 0 6"/>`)
	volumeSymbol         = playerSymbol(speaker + `<path d="M16 9q3 3 0 6M19 6q6 6 0 12"/>`)
	mutedSymbol          = playerSymbol(speaker + `<path d="M16 9.5l5 5m0-5-5 5"/>`)
	fullScreenSymbol     = playerSymbol(`<path d="M9 4H4v5m11-5h5v5M4 15v5h5m6 0h5v-5"/>`)
	restoreSymbol        = playerSymbol(`<path d="M4 9h5V4m6 0v5h5M4 15h5v5m6 0v-5h5"/>`)
)

// Keep the button or checkbox as the single named, focusable input
// target. The icon is decoration and never changes the hit area.
func playerIcon(c *ui.Context, button ui.Element, icon *ui.SVG, name string) ui.Element {
	t := c.Theme()
	button.Size(38, 34).Center().Radius(t.Radius).Label(name)
	if button.Pressed() {
		button.Background(t.SurfacePressed)
	} else if button.Hovered() {
		button.Background(t.SurfaceHover)
	}
	button.Children(func() {
		ui.Icon(c, icon).Size(22, 22).AccessHidden(true)
	})
	return button
}

// When the second row wraps, a tooltip directly above its control would
// cover play or the seek bar. Keep the hint above the first row instead.
func playerHint(c *ui.Context, play, control ui.Element, hint string) ui.Element {
	first := play.Bounds()
	offset := control.Bounds().Y - first.Y
	if first.H == 0 || offset < first.H {
		return control.Tooltip(hint)
	}
	control.Description(hint)
	ui.TooltipBase(c, control, func(tip ui.Element) {
		t := c.Theme()
		tip.AttachTo(control, ui.AnchorTop, ui.AnchorBottom).MarginBottom(offset+6).
			Background(t.Text).TextColor(t.Background).FontSize(t.FontSize-1).Padding(5, 8).Radius(t.Radius).
			Children(func() { ui.Text(c, hint) })
	})
	return control
}

func (a *application) drawHeaderButtons(c *ui.Context, p *playback) {
	open := ui.ButtonBase(c).Disabled(a.picking).KeyShortcuts(ui.Ctrl, ui.KeyO)
	if playerIcon(c, open, openSymbol, "開く").Tooltip("動画を開く（Ctrl+O）").Clicked() {
		a.choose()
	}

	visible := p.visible
	box := ui.CheckboxBase(c, &visible)
	icon, hint := commentsSymbol, "弾幕を非表示にする"
	if !visible {
		icon, hint = hiddenCommentsSymbol, "弾幕を表示する"
	}
	if playerIcon(c, box, icon, "弾幕").Tooltip(hint).Changed() {
		a.setDanmakuVisible(visible)
	}
}

func playButton(c *ui.Context, playing bool) ui.Element {
	icon, name := playSymbol, "再生"
	if playing {
		icon, name = pauseSymbol, "一時停止"
	}
	button := ui.ButtonBase(c).KeyShortcuts(0, ui.KeySpace)
	return playerIcon(c, button, icon, name).Tooltip(name + "（Space）")
}

func (a *application) muteButton(c *ui.Context, play ui.Element) ui.Element {
	icon, name := volumeSymbol, "消音"
	switch {
	case a.muted:
		icon, name = mutedSymbol, "消音解除"
	case a.volume == 0:
		icon = volumeZeroSymbol
	case a.volume < 0.5:
		icon = volumeLowSymbol
	}
	button := ui.ButtonBase(c).KeyShortcuts(0, ui.KeyM)
	return playerHint(c, play, playerIcon(c, button, icon, name), name+"（M）")
}

func (a *application) drawFullScreenButton(c *ui.Context, play ui.Element) {
	full := a.fullScreen()
	icon, name := fullScreenSymbol, "全画面にする"
	if full {
		icon, name = restoreSymbol, "全画面を終了"
	}
	button := ui.ButtonBase(c).KeyShortcuts(0, ui.KeyF11).Bind(&a.fullScreenButton)
	if playerToggleButton(c, playerHint(c, play, playerIcon(c, button, icon, name), name+"（F11）")) {
		a.setFullScreen(!full)
	}
}

// Use the same seek path as the slider, including the native first-frame
// correction, cancellation of a pending scrub and the end-of-file guard.
func (p *playback) drawSeekButtons(c *ui.Context, play ui.Element, duration time.Duration) {
	button := func(icon *ui.SVG, name, hint string) bool {
		control := playerIcon(c, ui.ButtonBase(c).Disabled(duration <= 0), icon, name)
		return playerToggleButton(c, playerHint(c, play, control, hint))
	}
	if button(startSymbol, "先頭へ戻る", "先頭へ戻る（0:00）") {
		p.seek(0)
		c.Invalidate()
	}
	if button(backFiveSymbol, "5秒戻る", "5秒戻る") {
		p.seek(p.stream.Position() - 5*time.Second)
		c.Invalidate()
	}
	if button(forwardFiveSymbol, "5秒進む", "5秒進む") {
		p.seek(p.stream.Position() + 5*time.Second)
		c.Invalidate()
	}
}

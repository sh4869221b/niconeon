package main

import (
	"fmt"
	"strconv"
	"strings"

	"github.com/egoist/mygo/ui"
)

type fontSizeEditor struct {
	open, invalid bool
	draft         string
	field         ui.Handle
}

func parseFontSize(raw string) (danmakuFontSize, bool) {
	n, err := strconv.ParseUint(strings.TrimSpace(raw), 10, 8)
	size := danmakuFontSize(n)
	return size, err == nil && size.valid()
}

func (a *application) drawFontSize(c *ui.Context) {
	e := &a.fontEditor
	current := a.settings.values.DanmakuFontSize
	value := strconv.Itoa(int(current))
	if ui.Button(c, "文字サイズ "+value).Tooltip("弾幕の標準文字サイズを変更").Clicked() {
		e.open, e.invalid, e.draft = true, false, value
		e.field.SelectAll(c)
	}
	if !e.open {
		return
	}
	apply := func(size danmakuFontSize) {
		if size != current {
			a.settings.values.DanmakuFontSize = size
			a.saveSettings(a.settings.values)
		}
		e.open = false
		c.Invalidate()
	}
	ui.Modal(c, &e.open, func() {
		ui.Text(c, "弾幕の標準文字サイズ").Bold().FontSize(18)
		ui.Text(c, "映像の高さが 360 論理ピクセルのときの大きさです。")
		ui.Row(c).Gap(8).AlignItems(ui.Center).Children(func() {
			input := ui.TextInput(c, &e.draft).Bind(&e.field).Width(90).Label("標準文字サイズ")
			if input.Changed() {
				e.invalid = false
			}
			ui.Text(c, fmt.Sprintf("px（%d～%d）", minDanmakuFontSize, maxDanmakuFontSize))
			if ui.PrimaryButton(c, "適用").Clicked() || input.Submitted() {
				if size, ok := parseFontSize(e.draft); ok {
					apply(size)
				} else {
					e.invalid = true
					e.field.SelectAll(c)
					c.Invalidate()
				}
			}
		})
		ui.Text(c, "範囲内の半角整数を入力してください。").Role(ui.RoleStatus).Hidden(!e.invalid)
		ui.Row(c).Gap(12).Children(func() {
			if ui.Button(c, fmt.Sprintf("既定値に戻す（%d）", defaultDanmakuFontSize)).Clicked() {
				apply(defaultDanmakuFontSize)
			}
			if ui.Button(c, "閉じる").Clicked() {
				e.open = false
				c.Invalidate()
			}
		})
	}).Label("弾幕の標準文字サイズ")
}

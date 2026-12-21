package main

import (
	"fmt"
	"slices"
	"strconv"
	"strings"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

type fontSizeEditor struct {
	invalid bool
	draft   string
	field   ui.Handle
}

var danmakuRates = []int{0, 30, 60, 120}

func parseFontSize(raw string) (danmakuFontSize, bool) {
	n, err := strconv.ParseUint(strings.TrimSpace(raw), 10, 8)
	size := danmakuFontSize(n)
	return size, err == nil && size.valid()
}

func (a *application) drawFontSize(c *ui.Context, e *fontSizeEditor) {
	apply := func(size danmakuFontSize) {
		if size != a.settings.values.DanmakuFontSize {
			a.settings.values.DanmakuFontSize = size
			a.saveSettings(a.settings.values)
		}
		e.draft, e.invalid = strconv.Itoa(int(size)), false
		c.Invalidate()
	}
	ui.Text(c, fmt.Sprintf("弾幕の標準文字サイズ（%d～%d px）", minDanmakuFontSize, maxDanmakuFontSize)).Bold()
	ui.Row(c).FillWidth().Gap(8).AlignItems(ui.Center).Wrap().Children(func() {
		input := ui.TextInput(c, &e.draft).Bind(&e.field).Width(90).Label("標準文字サイズ")
		if input.Changed() {
			e.invalid = false
		}
		if ui.PrimaryButton(c, "適用").Clicked() || input.Submitted() {
			if size, ok := parseFontSize(e.draft); ok {
				apply(size)
			} else {
				e.invalid = true
				e.field.SelectAll(c)
				c.Invalidate()
			}
		}
		if ui.Button(c, fmt.Sprintf("既定値に戻す（%d）", defaultDanmakuFontSize)).Clicked() {
			apply(defaultDanmakuFontSize)
		}
	})
	if e.invalid {
		ui.Text(c, "範囲内の半角整数を入力してください。").Role(ui.RoleStatus)
	} else {
		ui.Text(c, "映像の高さが 360 論理ピクセルのときの大きさです。").TextColor(c.Theme().TextMuted).Wrap()
	}
}

func (a *application) drawDanmakuFPS(c *ui.Context) {
	ui.Row(c).Wrap().Gap(8).AlignItems(ui.Center).Children(func() {
		ui.Text(c, "弾幕の描画上限")
		labels := []string{"ディスプレイ同期", "30 fps", "60 fps", "120 fps"}
		label := labels[max(0, slices.Index(danmakuRates, a.settings.values.DanmakuFPS))]
		if ui.Select(c, &label, labels).Label("弾幕の描画上限").Width(210).Changed() {
			a.settings.values.DanmakuFPS = danmakuRates[slices.Index(labels, label)]
			a.saveSettings(a.settings.values)
			c.Invalidate()
		}
	})
}

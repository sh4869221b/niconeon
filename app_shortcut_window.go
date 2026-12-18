package main

import (
	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const shortcutTitle = "ショートカットキー"

type shortcutWindow struct {
	win *mygo.Window
}

func (a *application) openShortcutWindow() {
	if a.closed {
		return
	}
	if a.shortcuts == nil {
		a.shortcuts = &shortcutWindow{}
	}
	w := a.shortcuts
	a.showPlayerWindow(&w.win, mygo.WindowOptions{
		Title: shortcutTitle + " | " + appName,
		Width: 560, Height: 640, MinWidth: 432, MinHeight: 360,
		Content: ui.View(a.drawShortcutWindow),
	}, func() { a.shortcuts = nil })
}

func (a *application) drawShortcutWindow(c *ui.Context) {
	w := a.shortcuts
	if a.closed || w == nil {
		return
	}
	t := c.Theme()
	section := func(label string) {
		ui.Text(c, label).Bold().FontSize(18).Padding(8, 0, 2, 0)
	}
	row := func(keys, action string) {
		ui.Row(c).FillWidth().Gap(12).AlignItems(ui.Center).Children(func() {
			ui.Text(c, keys).Width(184).Wrap().Bold()
			ui.Text(c, action).Grow(1).MinWidth(0).Wrap()
		})
	}
	ui.Column(c).Fill().Background(t.Background).Children(func() {
		ui.Scroll(c).FillWidth().Grow(1).MinHeight(0).Padding(16, 20).Gap(8).
			Focusable().AutoFocus().Label("キーと操作の一覧").Children(func() {
			section("プレーヤー")
			row("Ctrl+O", "動画を開く")
			row("Shift+F10 / メニューキー", "メニューを開く")
			row("Tab / Shift+Tab", "次の操作 / 前の操作に移動")
			row("F11", "全画面を切り替える")
			row("Esc", "メニューや編集画面を閉じる / 全画面を終了")
			row("Space", "再生 / 一時停止")
			row("M", "消音 / 消音解除")
			ui.Text(c, "入力欄やファイルパネルでは Space・M で再生や消音は切り替わりません。ボタン上の Space はそのボタンを押します。").FillWidth().Wrap().TextColor(t.TextMuted)
			ui.Divider(c)
			section("再生位置にフォーカス")
			row("←・↓ / →・↑", "5 秒戻る / 進む")
			row("Page Down / Page Up", "30 秒戻る / 進む")
			row("Home / End", "先頭 / 末尾へ移動")
			section("音量にフォーカス")
			row("←・↓ / →・↑", "1 ポイント下げる / 上げる")
			row("Page Down / Page Up", "10 ポイント下げる / 上げる")
			row("Home / End", "最小 / 最大にする")
			ui.Divider(c)
			section("ファイルパネル")
			ui.Text(c, "ファイル一覧にフォーカスがあるとき").TextColor(t.TextMuted).FillWidth().Wrap()
			row("↑ / ↓", "前の行 / 次の行を選択")
			row("Page Up / Page Down", "ページ単位で移動")
			row("Home / End", "先頭行 / 末尾行を選択")
			row("Shift + 移動キー", "範囲を選択")
			row("Ctrl + 移動キー", "選択を保ちカーソルだけ移動")
			row("Ctrl+Space", "現在の行の選択を切り替える")
			row("Ctrl+A", "すべて選択")
			row("Enter", "選択した動画 1 本を再生")
			if a.panel.moveToBin != nil {
				row("Delete", "ファイルだけを選択時、ごみ箱への移動を確認")
			}
			if a.panel.deleteFile != nil {
				row("Shift+Delete", "ファイルだけを選択時、完全削除を確認")
			}
			row("Tab → Enter / Space", "選択したフォルダーの › に移動して開く")
			row("← / →", "境界にフォーカスがあるとき、パネル幅を調整")
		})
		ui.Divider(c)
		ui.Row(c).FillWidth().Shrink(0).Padding(12, 20).Justify(ui.End).Children(func() {
			if ui.Button(c, "閉じる").Clicked() || playerToggleShortcut(c, ui.KeyEscape) {
				if w.win != nil {
					w.win.Update(w.win.Close)
				} else {
					a.shortcuts = nil
					a.menuButton.Focus()
				}
			}
		})
	})
}

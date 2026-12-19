package main

import (
	"context"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestShortcutWindow(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.replace(testStream(t), "A.mp4", true)
	p := a.current
	v := ui.NewTester(a.draw, 1060, 720)
	v.RightClickAt(640, 320)
	if err := v.ChooseMenuItem(shortcutTitle); err != nil {
		t.Fatal(err)
	}
	if a.shortcuts == nil || v.HasText("キーと操作の一覧") || len(v.Menu()) != 0 {
		t.Fatal("missing separate window")
	}
	first := a.shortcuts
	help := ui.NewTester(a.drawShortcutWindow, 432, 360)
	help.SetScale(1.5)
	for _, label := range []string{"プレーヤー", "Ctrl+O", "Space", "M", "F11", "再生位置にフォーカス", "5 秒戻る / 進む", "音量にフォーカス", "ファイルパネル", "Ctrl+Space", "Enter", "閉じる"} {
		if !help.HasText(label) {
			t.Fatal(label)
		}
	}
	if help.HasText("Delete") || help.HasText("Shift+Delete") {
		t.Fatal("unavailable commands listed")
	}
	a.panel.moveToBin = func(context.Context, folderEntry, *recyclePlayer) recycleResult {
		t.Fatal("dispatched")
		return recycleResult{}
	}
	a.panel.deleteFile = a.panel.moveToBin
	help.Frame()
	if !help.HasText("Delete") || !help.HasText("Shift+Delete") {
		t.Fatal("missing delete commands")
	}
	for _, k := range []ui.Key{ui.KeySpace, ui.KeyM, ui.KeyEnd, ui.KeyDelete} {
		help.Key(0, k)
	}
	v.Advance(time.Second)
	v.Frame()
	if !p.stream.Playing() || p.stream.Position() != time.Second || p.danmaku.Last != 1000 || a.muted {
		t.Fatal("help interrupted playback")
	}
	click(t, v, "一時停止")
	chooseMenu(t, v, shortcutTitle)
	if first != a.shortcuts {
		t.Fatal("duplicate shortcut window")
	}
	help.Key(0, ui.KeyEscape)
	v.Advance(time.Second)
	v.Frame()
	if a.shortcuts != nil || !controlFocused(v, "メニュー") || p.stream.Playing() || p.stream.Position() != time.Second || p.danmaku.Last != 1000 {
		t.Fatal("dismissal changed playback or focus")
	}
	keyboardMenu(t, v, shortcutTitle, ui.KeyEnter)
	help = ui.NewTester(a.drawShortcutWindow, 560, 640)
	click(t, help, "閉じる")
	v.Frame()
	if a.shortcuts != nil || !controlFocused(v, "メニュー") {
		t.Fatal("close failed")
	}
}

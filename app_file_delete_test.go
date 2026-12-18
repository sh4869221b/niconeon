package main

import (
	"context"
	"os"
	"path/filepath"
	"slices"
	"testing"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestFileDeleteScopeAndCancel(t *testing.T) {
	a, v, updates := listedPlayer(t, "A.mp4", "B.mp4", "フォルダー.mp4")
	before := a.current
	before.demo = false
	b := &a.panel
	b.moveToBin = func(context.Context, folderEntry, *recyclePlayer) recycleResult {
		t.Error("unexpected operation")
		return recycleResult{}
	}
	b.deleteFile = b.moveToBin
	refuse := func() {
		t.Helper()
		for _, mods := range []ui.Modifiers{0, ui.Shift} {
			v.Key(mods, ui.KeyDelete)
			if b.recycle != nil {
				t.Fatal("accepted an invalid selection or focus")
			}
		}
	}
	tabToControl(t, v, "フォルダーの内容")
	refuse()
	click(t, v, "フォルダー項目 フォルダー.mp4")
	refuse()
	v.Key(ui.Shift, ui.KeyDown)
	refuse()
	click(t, v, "ファイル A.mp4")
	v.SetWindowActive(false)
	refuse()
	v.SetWindowActive(true)
	tabToControl(t, v, "再生位置")
	refuse()
	chooseMenu(t, v, "動画IDを指定")
	refuse()
	v.Key(0, ui.KeyEscape)
	click(t, v, "ファイル A.mp4")
	v.Key(ui.Ctrl, ui.KeyDown)
	v.Key(ui.Ctrl, ui.KeyDelete)
	for _, mods := range []ui.Modifiers{ui.Shift, 0} {
		v.KeyRepeat(mods, ui.KeyDelete)
		if b.recycle != nil {
			t.Fatal("repeat opened a dialog")
		}
		v.Key(mods, ui.KeyDelete)
		v.Frame()
		batch := b.recycle
		if batch == nil || batch.permanent != (mods == ui.Shift) || !controlFocused(v, "キャンセル") ||
			!v.HasText(b.dir) || !v.HasText("ファイル　A.mp4") || v.HasText("ファイル　B.mp4") {
			t.Fatalf("wrong confirmation: %q", v.Texts())
		}
		v.KeyRepeat(mods, ui.KeyDelete)
		v.Key(0, ui.KeyDelete)
		v.Key(ui.Shift, ui.KeyDelete)
		if b.recycle != batch || batch.cancel != nil {
			t.Fatal("repeat changed or confirmed the operation")
		}
		v.Key(0, ui.KeyEnter)
		v.Frame()
		if b.recycle != nil || a.current != before || len(updates) != 0 {
			t.Fatal("unsafe default")
		}
	}
}

func TestFileDeleteSeparateOperations(t *testing.T) {
	a, v, updates := listedPlayer(t, "A.mp4", "B.mp4", "C.mp4")
	b := &a.panel
	var moved, deleted []string
	b.moveToBin = func(_ context.Context, e folderEntry, _ *recyclePlayer) recycleResult {
		moved = append(moved, e.name)
		return recycleResult{reason: "ごみ箱を使用できません"}
	}
	b.deleteFile = func(_ context.Context, e folderEntry, _ *recyclePlayer) recycleResult {
		deleted = append(deleted, e.name)
		if e.name != "A.mp4" {
			return recycleResult{reason: "使用中"}
		}
		// Only move this one disposable fixture out of the listing.
		if err := os.Rename(e.path, filepath.Join(t.TempDir(), e.name)); err != nil {
			t.Error(err)
		}
		return recycleResult{deleted: true}
	}
	click(t, v, "ファイル A.mp4")
	if err := v.ClickWith(ui.Ctrl, "ファイル C.mp4"); err != nil {
		t.Fatal(err)
	}
	v.Key(0, ui.KeyDelete)
	click(t, v, "2 件をごみ箱に移す")
	waitFor(t, updates)()
	v.Frame()
	want := []string{"A.mp4", "C.mp4"}
	if len(deleted) != 0 || !slices.Equal(moved, want) || !v.HasText("成功 0 件　失敗 2 件　キャンセル 0 件") {
		t.Fatal("bin failure used another operation or lost targets")
	}
	click(t, v, "閉じる")
	v.Frame()
	v.Key(ui.Shift, ui.KeyDelete)
	if !v.HasText("2 件を完全に削除しますか？") || !controlFocused(v, "キャンセル") {
		t.Fatal(v.Texts())
	}
	click(t, v, "2 件を完全に削除")
	waitFor(t, updates)()
	v.Frame()
	if !slices.Equal(deleted, want) || !slices.Equal(moved, want) || !v.HasText("成功 1 件　失敗 1 件　キャンセル 0 件") ||
		!v.HasText("完全に削除しました") || !v.HasText("失敗　使用中") {
		t.Fatalf("wrong results %q", v.Texts())
	}
	click(t, v, "閉じる")
	checkSelection(t, v, b, filepath.Join(b.dir, "C.mp4"))
}

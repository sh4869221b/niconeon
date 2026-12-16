package main

import (
	"context"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/egoist/mygo/ui"
)

func openRecycleConfirmation(t *testing.T, v *ui.Tester, row string, n int) {
	t.Helper()
	if err := v.RightClick(row); err != nil {
		t.Fatal(err)
	}
	item, ok := v.AccessByRole(ui.RoleMenuItem, "ごみ箱に移す")
	if !ok || item.Disabled || !strings.Contains(item.Description, fmt.Sprintf("%d 件", n)) {
		t.Fatalf("missing target count for %s: %+v", row, item)
	}
	if err := v.ChooseMenuItem("ごみ箱に移す"); err != nil {
		t.Fatal(err)
	}
	v.Frame()
	if !v.HasText(fmt.Sprintf("%d 件をごみ箱に移しますか？", n)) {
		t.Fatalf("missing confirmation: %q", v.Texts())
	}
}

func TestRecycleCancelAndScope(t *testing.T) {
	a, v, updates := listedPlayer(t, "A.mp4", "B.mp4", "C.mp4", "フォルダー.mp4")
	before := a.current
	a.panel.moveToBin = func(context.Context, folderEntry, *recyclePlayer) recycleResult {
		t.Error("unexpected move")
		return recycleResult{}
	}
	click(t, v, "ファイル A.mp4")
	if err := v.RightClick("ファイル B.mp4"); err != nil {
		t.Fatal(err)
	}
	v.Key(0, ui.KeyEscape)
	checkSelection(t, v, &a.panel, filepath.Join(a.panel.dir, "A.mp4"))
	for _, cancel := range []string{"button", "Escape", "outside", "Enter"} {
		openRecycleConfirmation(t, v, "ファイル B.mp4", 1)
		if !v.HasText("ファイル　B.mp4") || !controlFocused(v, "キャンセル") {
			t.Fatalf("wrong target or unsafe default: %v", v.Texts())
		}
		switch cancel {
		case "button":
			click(t, v, "キャンセル")
		case "Escape":
			v.Key(0, ui.KeyEscape)
		case "outside":
			v.ClickAt(10, 10)
		case "Enter":
			v.Key(0, ui.KeyEnter)
		}
		v.Frame()
		checkSelection(t, v, &a.panel, filepath.Join(a.panel.dir, "A.mp4"))
		if a.panel.recycle != nil || !controlFocused(v, "ファイル A.mp4") {
			t.Fatalf("dismissal %s changed focus", cancel)
		}
	}
	v.Key(ui.Shift, ui.KeyDown)
	if err := v.RightClick("ファイル C.mp4"); err != nil {
		t.Fatal(err)
	}
	if err := v.ChooseMenuItem("ごみ箱に移す"); err == nil {
		t.Fatal("unselected row targeted the batch")
	}
	v.Key(0, ui.KeyEscape)
	openRecycleConfirmation(t, v, "ファイル A.mp4", 2)
	v.Advance(time.Second)
	v.Key(0, ui.KeyEscape)
	if a.current != before || !before.stream.Playing() || before.stream.Position() != 2*time.Second || len(updates) != 0 || a.candidate != nil {
		t.Fatal("preview or dismissal changed playback or launched work")
	}
}

func TestRecycleMixedResults(t *testing.T) {
	a, v, updates := listedPlayer(t, "A.mp4", "B.mp4", "C.mp4", "フォルダー.mp4")
	before := a.current
	var calls []string
	other := filepath.Join(t.TempDir(), "moved")
	a.panel.moveToBin = func(ctx context.Context, row folderEntry, player *recyclePlayer) recycleResult {
		calls = append(calls, row.name)
		switch row.name {
		case "フォルダー.mp4":
			if err := os.Rename(row.path, other); err != nil {
				t.Error(err)
			}
			return recycleResult{moved: true}
		case "A.mp4":
			return recycleResult{reason: "アクセスが拒否されました"}
		default:
			return recycleResult{cancelled: true}
		}
	}
	click(t, v, "フォルダー項目 フォルダー.mp4")
	v.Key(ui.Shift, ui.KeyDown)
	v.Key(ui.Shift, ui.KeyDown)
	openRecycleConfirmation(t, v, "ファイル A.mp4", 3)
	if !v.HasText("フォルダー　フォルダー.mp4") || !v.HasText("ファイル　B.mp4") {
		t.Fatal("missing names")
	}
	click(t, v, "3 件をごみ箱に移す")
	v.Key(0, ui.KeyEscape)
	a.openSelection([]string{filepath.Join(a.panel.dir, "C.mp4")})
	waitFor(t, updates)()
	v.Frame()
	if !slices.Equal(calls, []string{"フォルダー.mp4", "A.mp4", "B.mp4"}) || !v.HasText("成功 1 件　失敗 1 件　キャンセル 1 件") ||
		!v.HasText("失敗　アクセスが拒否されました") || a.current != before || len(updates) != 0 {
		t.Fatalf("wrong batch %v, result %q", calls, v.Texts())
	}
	click(t, v, "閉じる")
	checkSelection(t, v, &a.panel, filepath.Join(a.panel.dir, "A.mp4"), filepath.Join(a.panel.dir, "B.mp4"))
	if !controlFocused(v, "ファイル B.mp4") {
		t.Fatal("lost focus on surviving selection")
	}
	v.Key(ui.Shift, ui.KeyDown)
	checkSelection(t, v, &a.panel, filepath.Join(a.panel.dir, "B.mp4"), filepath.Join(a.panel.dir, "C.mp4"))
}

func TestRecycleCancelSkipsRemainingItems(t *testing.T) {
	a, v, updates := listedPlayer(t, "A.mp4", "B.mp4", "C.mp4")
	calls := 0
	a.panel.moveToBin = func(context.Context, folderEntry, *recyclePlayer) recycleResult {
		calls++
		return recycleResult{cancelled: true}
	}
	click(t, v, "ファイル A.mp4")
	v.Key(ui.Ctrl, ui.KeyA)
	openRecycleConfirmation(t, v, "ファイル C.mp4", 3)
	click(t, v, "3 件をごみ箱に移す")
	waitFor(t, updates)()
	v.Frame()
	if calls != 1 || !v.HasText("成功 0 件　失敗 0 件　キャンセル 3 件") {
		t.Fatalf("unexpected %d calls or summary %q", calls, v.Texts())
	}
	click(t, v, "閉じる")
	if a.panel.list.selected.Len() != 3 || len(a.panel.rows) != 3 {
		t.Fatal("cancelled batch changed the selection")
	}
}

func TestRecycleStopAndRefresh(t *testing.T) {
	a, v, updates := listedPlayer(t, "A.mp4", "B.mp4", "C.mp4")
	p := a.current
	dir := t.TempDir()
	a.panel.moveToBin = func(ctx context.Context, row folderEntry, player *recyclePlayer) recycleResult {
		if row.name == "A.mp4" {
			if player == nil || !player.stop() || p.stream != nil {
				t.Error("decoder not released before first move")
			}
		} else if player != nil {
			t.Error("player stopped more than once")
		}
		if err := os.Rename(row.path, filepath.Join(dir, row.name)); err != nil {
			t.Error(err)
		}
		return recycleResult{moved: true}
	}
	click(t, v, "ファイル A.mp4")
	v.Key(ui.Shift, ui.KeyDown)
	openRecycleConfirmation(t, v, "ファイル B.mp4", 2)
	click(t, v, "2 件をごみ箱に移す")
	waitFor(t, updates)()
	waitFor(t, updates)()
	v.Frame()
	if a.current != nil || !v.HasText("成功 2 件") {
		t.Fatalf("unexpected result %v", v.Texts())
	}
	click(t, v, "閉じる")
	checkSelection(t, v, &a.panel, filepath.Join(a.panel.dir, "C.mp4"))
	if !controlFocused(v, "ファイル C.mp4") {
		t.Fatal("no nearby focus after closing decoder")
	}
	v.Key(0, ui.KeyEnter)
	waitFor(t, updates)()
	v.Frame()
	if a.current == nil || a.current.file != "C.mp4" {
		t.Fatal("could not play next row")
	}
}

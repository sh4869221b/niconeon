package main

import (
	"context"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Use real folder enumeration, path validation, UI, playback and workers.
// Only the decoder is substituted. Windows also exercises the packaged EXE.
func listedPlayer(t *testing.T, names ...string) (*application, *ui.Tester, <-chan func()) {
	t.Helper()
	dir := t.TempDir()
	for _, name := range names {
		path := filepath.Join(dir, name)
		if name == "フォルダー.mp4" {
			if err := os.Mkdir(path, 0700); err != nil {
				t.Fatal(err)
			}
		} else if err := os.WriteFile(path, []byte("video"), 0600); err != nil {
			t.Fatal(err)
		}
	}
	a, updates := folderPlayer(t, dir)
	a.openVideo = func(path string) (*ui.VideoPlayer, error) {
		if filepath.Dir(path) != dir || !slices.Contains(names, filepath.Base(path)) {
			t.Fatalf("unexpected path %q", path)
		}
		return testStream(t), nil
	}
	v := ui.NewTester(a.draw, 1060, 720)
	chooseMenu(t, v, "ファイルパネル")
	waitFor(t, updates)()
	v.Frame()
	return a, v, updates
}

func fileMenu(t *testing.T, v *ui.Tester, label string, enabled bool) {
	t.Helper()
	if err := v.RightClick(label); err != nil {
		t.Fatal(err)
	}
	if !slices.Equal(v.Menu(), []string{"再生", "ごみ箱に移す"}) {
		t.Fatalf("unexpected menu on %s: %v", label, v.Menu())
	}
	if item, ok := v.AccessByRole(ui.RoleMenuItem, "再生"); !ok || item.Disabled == enabled {
		t.Fatalf("play enabled=%t wanted on %s: %+v", enabled, label, item)
	}
}

func TestListedPlaybackExplicitOnly(t *testing.T) {
	a, v, updates := listedPlayer(t, "A.mp4", "B.MOV", "C.m4v", "メモ.txt", "フォルダー.mp4")
	old := a.current
	tabToControl(t, v, "フォルダーの内容")
	v.Key(0, ui.KeyEnter)
	for _, label := range []string{"フォルダー項目 フォルダー.mp4", "ファイル メモ.txt"} {
		click(t, v, label)
		click(t, v, label)
		v.Key(0, ui.KeyEnter)
		fileMenu(t, v, label, false)
		v.Key(0, ui.KeyEscape)
	}
	click(t, v, "ファイル A.mp4")
	if err := v.ClickWith(ui.Shift, "ファイル A.mp4"); err != nil {
		t.Fatal(err)
	}
	v.Key(0, ui.KeyDown)
	v.KeyRepeat(0, ui.KeyEnter)
	v.Key(ui.Shift, ui.KeyEnter)
	v.Key(ui.Ctrl, ui.KeyEnter)
	v.Key(ui.Shift, ui.KeyDown)
	v.Key(0, ui.KeyEnter)
	// Right-click both inside and outside the multiple selection.
	for _, name := range []string{"B.MOV", "A.mp4"} {
		fileMenu(t, v, "ファイル "+name, false)
		if err := v.ChooseMenuItem("再生"); err == nil {
			t.Fatal("enabled playback with multiple rows selected")
		}
		v.Key(0, ui.KeyEscape)
		checkSelection(t, v, &a.panel, filepath.Join(a.panel.dir, "B.MOV"), filepath.Join(a.panel.dir, "C.m4v"))
	}
	click(t, v, "ファイル A.mp4")
	tabToControl(t, v, "再生位置")
	v.Key(0, ui.KeyEnter)
	fileMenu(t, v, "ファイル B.MOV", true)
	v.Key(0, ui.KeyM)
	v.Advance(time.Second)
	v.ClickAt(630, 300) // Dismiss on the picture without pausing it.
	v.RightClickAt(630, 300)
	if !slices.Contains(v.Menu(), "動画を開く") || slices.Contains(v.Menu(), "再生") {
		t.Fatalf("wrong menu on the player: %v", v.Menu())
	}
	v.Key(0, ui.KeyEscape)
	if a.current != old || len(updates) != 0 || a.candidate != nil || a.message != "" ||
		!old.stream.Playing() || !old.stream.Muted() || old.stream.Position() != 2*time.Second || old.danmaku.last != 2000 {
		t.Fatal("browsing, multi-selection or menu dismissal affected playback")
	}
}

func TestListedPlaybackDoubleClick(t *testing.T) {
	a, v, updates := listedPlayer(t, "A.mp4", "B.MOV")
	click(t, v, "弾幕")
	for _, name := range []string{"A.mp4", "B.MOV"} {
		label := "ファイル " + name
		click(t, v, label)
		if len(updates) != 0 {
			t.Fatal("single click started playback")
		}
		click(t, v, label)
		v.Key(0, ui.KeyHome)
		waitFor(t, updates)()
		v.Frame()
		p := a.current
		if p.file != name || !p.stream.Playing() || p.stream.Rate() != 2 ||
			p.stream.Volume() != 0.37 || !p.stream.Muted() || p.visible || len(updates) != 0 {
			t.Fatalf("wrong double-click switch to %s, got %s", name, p.file)
		}
	}
}

func TestListedPlaybackSwitch(t *testing.T) {
	prefix, suffix := strings.Repeat("長い名前", 6), strings.Repeat("同じ末尾", 6)
	first, second := prefix+"一"+suffix+".MP4", prefix+"二"+suffix+".m4v"
	a, v, updates := listedPlayer(t, first, second, "削除済み.mov")
	click(t, v, "弾幕")
	click(t, v, "ファイル "+first)
	v.Key(ui.Ctrl, ui.KeyDown)
	if a.panel.list.cursor < 0 || a.panel.rows[a.panel.list.cursor].name == first {
		t.Fatal("expected an unselected cursor")
	}
	v.Key(0, ui.KeyEnter)
	v.KeyRepeat(0, ui.KeyEnter)
	v.Key(0, ui.KeyHome) // Movement before delivery cannot retarget the request.
	check := func(want string, visible bool) {
		t.Helper()
		v.Frame()
		p := a.current
		if p.file != want || p.folder != a.panel.dir || !p.stream.Playing() || p.stream.Rate() != 2 ||
			p.stream.Volume() != 0.37 || !p.stream.Muted() || p.visible != visible || len(updates) != 0 ||
			a.candidate != nil || a.settings.queue != nil {
			t.Fatalf("wrong target, duplicate open, or changed preferences: %q, updates=%d", p.file, len(updates))
		}
	}
	waitFor(t, updates)()
	check(first, false)
	v.Key(0, ui.KeyDown)
	if !controlFocused(v, "ファイル "+a.panel.rows[1].name) {
		t.Fatal("list lost focus on Enter switch")
	}
	click(t, v, "弾幕")
	click(t, v, "ファイル "+second)
	fileMenu(t, v, "ファイル "+second, true)
	if err := v.ChooseMenuItem("再生"); err != nil {
		t.Fatal(err)
	}
	waitFor(t, updates)()
	check(second, true)
	if !controlFocused(v, "ファイル "+second) {
		t.Fatal("list lost focus on right-click switch")
	}
	old := a.current
	if err := os.Remove(filepath.Join(a.panel.dir, "削除済み.mov")); err != nil {
		t.Fatal(err)
	}
	click(t, v, "ファイル 削除済み.mov")
	click(t, v, "ファイル 削除済み.mov")
	waitFor(t, updates)()
	v.Advance(time.Second)
	check(second, true)
	if a.current != old || old.stream.Position() != 2*time.Second || !v.HasText(errUnreadable.Error()) {
		t.Fatalf("rejected selection lost the player or its error: %v", v.Texts())
	}
}

func TestListedPlaybackLateComments(t *testing.T) {
	t.Run("queued reply", func(t *testing.T) { checkListedComments(t, false) })
	t.Run("fetch still running", func(t *testing.T) { checkListedComments(t, true) })
}

func checkListedComments(t *testing.T, holdFetch bool) {
	a, v, updates := listedPlayer(t, "A [sm9].mp4", "B [so12].mp4")
	started, release := make(chan struct{}), make(chan struct{})
	a.fetch = func(_ context.Context, id string) (fetchedComments, error) {
		if holdFetch && id == "sm9" {
			// Even a source that ignores cancellation must not replace B.
			close(started)
			select {
			case <-release:
			case <-t.Context().Done():
				return fetchedComments{}, t.Context().Err()
			}
		}
		return fetchedComments{rows: []timedComment{{Body: id, Commands: []string{"ue"}}}}, nil
	}
	play := func(name string) {
		t.Helper()
		click(t, v, "ファイル "+name)
		v.Key(0, ui.KeyEnter)
		waitFor(t, updates)()
		v.Frame()
		if a.current.file != name || a.current.pending == nil {
			t.Fatalf("missing comment request for %s", name)
		}
	}
	play("A [sm9].mp4")
	old := a.current
	var late func()
	if holdFetch {
		waitFor(t, started)
	} else {
		late = waitFor(t, updates)
	}
	play("B [so12].mp4")
	waitFor(t, updates)()
	v.Frame()
	if holdFetch {
		close(release)
		late = waitFor(t, updates)
	}
	late()
	v.Key(0, ui.KeySpace)
	v.Key(0, ui.KeyM)
	v.Advance(500 * time.Millisecond)
	v.Frame()
	p := a.current
	if old.stream != nil || old.pending != nil || len(old.cues) > 0 || p.id != "so12" || p.pending != nil || p.notice != "コメント 1 件" ||
		!slices.Equal(p.bodies, []string{"so12"}) || len(p.danmaku.active) != 1 || p.danmaku.active[0].body != "so12" ||
		!controlFocused(v, "ファイル B [so12].mp4") || !p.stream.Muted() || !p.stream.Playing() || p.stream.Position() != time.Second || p.danmaku.last != 1000 {
		t.Fatalf("out-of-order delivery or focused list affected B: %q, %v, %v", v.Texts(), p.bodies, p.danmaku.active)
	}
	t.Log("A → B, delivered B then A: only so12 active at 1000 ms after 500 ms, list focused")
}

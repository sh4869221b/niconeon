package main

import (
	"fmt"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const (
	commentMenu                         = "コメント一覧・NGユーザー"
	commentTestWidth, commentTestHeight = 380, 360
)

// Each native window has its own context, input routing and focus.
func commentView(t *testing.T, a *application, player *ui.Tester) *ui.Tester {
	t.Helper()
	if a.comments == nil || len(player.Menu()) != 0 {
		t.Fatal("menu did not open the comment window")
	}
	for _, name := range []string{"時刻とコメント", "登録済み一覧", "コメント一覧"} {
		if _, ok := player.Access(name); ok {
			t.Fatalf("comment window control %q embedded in the player", name)
		}
	}
	view := ui.NewTester(a.drawCommentWindow, commentTestWidth, commentTestHeight)
	view.SetScale(1.5)
	return view
}

func TestCommentWindowPlaybackAndFocus(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.settings.values.PlaybackRatePercent = 200
	a.replace(testStream(t), "同期.mp4", true)
	p := a.current
	player := ui.NewTester(a.draw, 1060, 720)
	bounds := p.viewport
	player.RightClickAt(530, 330)
	if err := player.ChooseMenuItem(commentMenu); err != nil {
		t.Fatal(err)
	}
	list := commentView(t, a, player)
	first := a.comments
	if !list.HasText("同期.mp4") || !list.HasText("00 秒  ・  上固定") || !list.HasText("表示 12 件") ||
		!controlFocused(list, "時刻とコメント") || bounds != p.viewport {
		t.Fatalf("wrong demo rows, focus or movie bounds: %q", list.Texts())
	}
	list.Key(0, ui.KeyEnd)
	if !list.HasText("下固定  ・  13 秒") {
		t.Fatalf("keyboard cannot reach the end: %q", list.Texts())
	}
	list.Key(0, ui.KeySpace)
	list.Key(0, ui.KeyM)
	player.Advance(time.Second)
	player.Frame()
	if a.muted || !p.stream.Playing() || p.stream.Position() != 2*time.Second || p.danmaku.Last != 2000 {
		t.Fatal("list shortcuts leaked or interrupted 2× playback and danmaku")
	}
	chooseMenu(t, player, "文字サイズ 26")
	settings := settingsView(t, a, player)
	settings.Type("39")
	prefs := a.preferences
	keyboardMenu(t, player, commentMenu, ui.KeyEnter)
	list.Frame()
	if a.comments != first || !list.HasText("下固定  ・  13 秒") || a.preferences != prefs {
		t.Fatal("reopening the list lost its place or replaced another window")
	}
	list.Key(0, ui.KeyEscape)
	player.Frame()
	settings.Frame()
	if field, ok := settings.Access("標準文字サイズ"); !ok || field.Value != "39" ||
		a.comments != nil || a.preferences != prefs || !controlFocused(player, "メニュー") {
		t.Fatal("Esc did not close just the comment list or reset the settings draft")
	}
	player.Advance(time.Second)
	player.Frame()
	if p.stream.Position() != 4*time.Second || p.danmaku.Last != 4000 || p.stream.Rate() != 2 {
		t.Fatal("close interrupted the clock")
	}
	player.Key(ui.Shift, ui.KeyF10)
	if err := player.ChooseMenuItem(commentMenu); err != nil {
		t.Fatal(err)
	}
	list = commentView(t, a, player)
	if a.comments == first || a.settings.queue != nil || p.pending != nil {
		t.Fatal("a fresh list reused a closed editor, saved settings or started a request")
	}
	a.close()
	list.Frame()
	if a.comments != nil || a.preferences != nil || p.stream != nil || list.HasText("同期.mp4") {
		t.Fatal("window or video survived player shutdown")
	}
}

func TestCommentWindowSwitchAndLateReplies(t *testing.T) {
	store := commentCache(t.TempDir())
	if err := store.save(fixtureSnapshot("sm9", 0, "CACHE")); err != nil {
		t.Fatal(err)
	}
	a, updates := fallbackPlayer(t, store)
	a.fetch = unexpectedGuest(t)
	player := ui.NewTester(a.draw, 640, 400)
	chooseMenu(t, player, commentMenu)
	list := commentView(t, a, player)
	w := a.comments
	check := func(want string, absent ...string) {
		t.Helper()
		player.Frame()
		list.Frame()
		if a.comments != w || !list.HasText(want) {
			t.Fatalf("want %q in the same window, got %q", want, list.Texts())
		}
		for _, old := range absent {
			if list.HasText(old) {
				t.Fatalf("stale %q in %q", old, list.Texts())
			}
		}
	}
	check("動画を開くと")
	a.settings.values.DanmakuHidden = true
	a.replace(testStream(t), "A [sm9].mp4", false)
	check("コメントは未取得", "動画を開くと")
	chooseMenu(t, player, commentMenu)
	check("弾幕をオンにすると取得")
	if a.current.pending != nil || !a.current.autoFetch || len(updates) != 0 {
		t.Fatal("opening the list started a deferred online lookup")
	}
	a.fetch = syntheticGuest(testWatch, guestThreads(mainThread, ownerThread))
	click(t, player, "弾幕")
	late := waitFor(t, updates)
	check("取得中…", "CACHE")
	a.fetch = unexpectedGuest(t)
	a.replace(testStream(t), "B.mp4", false)
	late()
	check("B.mp4", "sm9", "LIVE", "CACHE", "取得中…")
	check("コメントは未取得")
	chooseMenu(t, player, offlineControl)
	a.replace(testStream(t), "C [sm9].mp4", false)
	check("オフライン・保存分を確認中…", "B.mp4")
	waitFor(t, updates)()
	check("保存済みコメント 1 件", "LIVE")
	check("CACHE")
	a.openSelection([]string{"invalid.webm"})
	check("CACHE")
	chooseMenu(t, player, "再読み込み")
	lateCache := waitFor(t, updates)
	check("保存分を確認中", "CACHE")
	a.replace(testStream(t), "D [nm9].mp4", false)
	check("nm9", "sm9", "CACHE")
	waitFor(t, updates)()
	lateCache()
	check("オフライン・動画のみ（保存分なし）", "CACHE", "sm9", "LIVE")
	if a.cache.queue != nil || !a.current.stream.Playing() {
		t.Fatal("an old reply saved a snapshot or interrupted the movie")
	}
}

func TestCommentWindowTimesTextAndFiltering(t *testing.T) {
	a := newApplication()
	defer a.close()
	updates := make(chan func(), 5)
	a.post = func(f func()) { updates <- f }
	a.filters.save = func(textFilters) error { return nil }
	a.settings.values.Offline = true
	a.replace(testStream(t), "A [sm9].mp4", false)
	p := a.current
	long := strings.Repeat("長", 260) + "\n末尾"
	rows := []timedComment{
		{Body: "固定", VposMs: 3000, Commands: []string{"ue"}},
		{Body: "流れる", VposMs: 3200},
		{Body: "同じ時刻", VposMs: 3200, Commands: []string{"shita"}},
		{Body: long, VposMs: 3600123},
	}
	p.allCues, p.bodies, p.posters = prepareComments(rows)
	p.filterText(a)
	p.autoFetch = false
	p.fileSource = "同名ファイル 4 件（動画ID一致）"
	original := slices.Clone(p.cues)
	player := ui.NewTester(a.draw, 640, 400)
	click(t, player, "一時停止")
	chooseMenu(t, player, commentMenu)
	list := commentView(t, a, player)
	list.SetSize(680, 520)
	texts := list.Texts()
	fixed, moving, same := slices.Index(texts, "固定"), slices.Index(texts, "流れる"), slices.Index(texts, "同じ時刻")
	if fixed < 0 || fixed >= moving || moving >= same || !list.HasText("0:03.200") || list.HasText("0:02.200") ||
		!list.HasText("0:03") || !list.HasText(p.fileSource) || !slices.Equal(original, p.cues) {
		t.Fatalf("reading list followed or changed overlay order: %q", texts)
	}
	list.Key(0, ui.KeyEnd)
	if !list.HasText("1:00:00.123") || !list.HasText("末尾") {
		t.Fatal("long body or timestamp used the shortened overlay")
	}
	list.SetSize(commentTestWidth, commentTestHeight)
	chooseMenu(t, player, "本文フィルター")
	player.Type("流れる|末尾")
	click(t, player, "追加")
	waitFor(t, updates)()
	waitFor(t, updates)()
	player.Key(0, ui.KeyEscape)
	list.Frame()
	for _, name := range []string{"オフライン", "本文で非表示 2 件", "表示 2 件"} {
		if el, ok := list.Access(name); !ok || el.Offscreen || el.Bounds.W <= 0 || el.Bounds.H <= 0 {
			t.Fatalf("missing or clipped status %q: %+v, %q", name, el, list.Texts())
		}
	}
	if list.HasText("流れる") || list.HasText("末尾") || !list.HasText("本文で非表示 2 件") ||
		!list.HasText("固定") || !list.HasText("同じ時刻") || !p.stream.Paused() || p.stream.Position() != 0 {
		t.Fatalf("a saved filter did not reach the paused reading list: %q", list.Texts())
	}
	a.changeTextFilter(1, ".*", false)
	waitFor(t, updates)()
	waitFor(t, updates)()
	list.Frame()
	if !list.HasText("すべてのコメントがフィルターで非表示") || list.HasText("固定") {
		t.Fatalf("all filtered: %q", list.Texts())
	}
	a.changeTextFilter(1, "固定", false)
	waitFor(t, updates)()
	late := waitFor(t, updates)
	a.replace(testStream(t), "B.mp4", false)
	late()
	list.Frame()
	if !list.HasText("B.mp4") || list.HasText("同じ時刻") || list.HasText("同名ファイル") || list.HasText("本文で非表示") {
		t.Fatalf("filter from old source survived switch: %q", list.Texts())
	}
}

func TestCommentWindowLargeListReplacement(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.settings.values.DanmakuHidden = true
	a.replace(testStream(t), "A.mp4", false)
	p := a.current
	rows := make([]timedComment, nativeCommentLimit)
	for i := range rows {
		rows[i] = timedComment{Body: fmt.Sprintf("row-%d", i), VposMs: int64(i * 2)}
	}
	p.allCues, p.bodies, p.posters = prepareComments(rows)
	p.filterText(a)
	player := ui.NewTester(a.draw, 640, 400)
	chooseMenu(t, player, commentMenu)
	list := commentView(t, a, player)
	list.Key(0, ui.KeyEnd)
	if !list.HasText("row-14999") || len(list.Texts()) > 200 {
		t.Fatal("the list did not virtualize or reach the final item")
	}
	p.allCues, p.bodies, p.posters = prepareComments([]timedComment{{Body: "replacement"}})
	p.filterText(a)
	list.Frame()
	if !list.HasText("replacement") || list.HasText("row-") {
		t.Fatal("same movie kept rows from the replaced comment source")
	}
}

package main

import (
	"context"
	"os"
	"path/filepath"
	"testing"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const (
	sidecarRow = `[{"body":"FILE","vposMs":0,"commands":["ue"]}]`
	sidecarHit = "同名ファイル 1 件（動画ID一致）"
)

func unexpectedGuest(t *testing.T) fetchComments {
	t.Helper()
	return func(_ context.Context, id string) (fetchedComments, error) {
		t.Errorf("unexpected guest request for %q", id)
		return fetchedComments{}, errStreamRead
	}
}

func TestSidecarPriority(t *testing.T) {
	store := commentCache(t.TempDir())
	if err := store.save(fixtureSnapshot("sm9", 0, "CACHE")); err != nil {
		t.Fatal(err)
	}
	zero := fixtureSnapshot("so9", 0, "")
	zero.rows = []timedComment{}
	if err := store.save(zero); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(cacheFile(store, "sm11"), []byte("{"), 0600); err != nil {
		t.Fatal(err)
	}
	const (
		saved  = "保存済みコメント 1 件"
		badID  = `[{"body":"OTHER","vposMs":0,"videoId":"nm9"}]`
		broken = `[{"body":"PARTIAL","vposMs":0},`
	)
	for _, tc := range []struct {
		stem, ext, data string
		offline         bool
		problem         error
		source, body    string
	}{
		{"動画.part.1 [SM9]", ".M4V", sidecarRow, true, nil, sidecarHit, "FILE"},
		{"動画 [sm9]", ".mp4", sidecarRow, false, nil, sidecarHit, "FILE"},
		{"IDなし", ".MOV", badID, true, nil, "同名ファイル 1 件（動画ID未照合）", "OTHER"},
		{"別作品 [sm9]", ".mp4", badID, true, errCommentFileID, saved, "CACHE"},
		{"途中 [sm9]", ".mp4", broken, false, errCommentFileFormat, saved, "CACHE"},
		{"空 [so9]", ".mp4", "[]", true, errCommentFileEmpty, "保存済みコメント 0 件", ""},
		{"保存なし [sm10]", ".mp4", broken, true, errCommentFileFormat, "オフライン・動画のみ（保存分なし）", ""},
		{"破損 [sm11]", ".mp4", badID, false, errCommentFileID, "動画のみ（保存分を使えません）", ""},
		{"無効", ".mp4", broken, true, errCommentFileFormat, "ID なし・ローカル再生", ""},
	} {
		t.Run(tc.stem, func(t *testing.T) {
			a, updates := fallbackPlayer(t, store)
			a.settings.values.Offline = tc.offline
			a.fetch = unexpectedGuest(t)
			dir := filepath.Join(t.TempDir(), "親 [nm88]")
			if err := os.Mkdir(dir, 0700); err != nil {
				t.Fatal(err)
			}
			sibling := filepath.Join(dir, tc.stem+".comments.json")
			if err := os.WriteFile(sibling, []byte(tc.data), 0600); err != nil {
				t.Fatal(err)
			}
			reads := 0
			a.files.open = func(path string) (*os.File, error) {
				reads++
				if path != sibling {
					t.Errorf("unexpected path %q", path)
				}
				return os.Open(path)
			}
			a.cache.load = func(id string) (commentSnapshot, error) {
				if tc.problem == nil || id == "" || id == "nm9" {
					t.Errorf("unexpected cache lookup %q", id)
				}
				return store.load(id)
			}
			a.replace(testStream(t), filepath.Join(dir, tc.stem+tc.ext), false)
			p := a.current
			view := ui.NewTester(a.draw, 640, 400)
			waitFor(t, updates)()
			if tc.problem != nil && p.id != "" {
				waitFor(t, updates)()
			}
			view.Frame()
			if reads != 1 || p.file != tc.stem+tc.ext || p.pending != nil || p.autoFetch ||
				a.cache.queue != nil || !p.stream.Playing() || !view.HasText(tc.source) ||
				tc.problem != nil && !view.HasText("同名ファイル："+tc.problem.Error()) {
				t.Fatalf("wrong source, status or read count (%d): %q", reads, view.Texts())
			}
			if tc.body == "" {
				if len(p.cues) != 0 || len(p.danmaku.active) != 0 {
					t.Fatal("unexpected comments")
				}
			} else if len(p.cues) != 1 || p.cues[0].body != tc.body || len(p.danmaku.active) != 1 {
				t.Fatalf("wrong overlay: %+v", p.cues)
			}
			if tc.stem == "IDなし" && (p.id != "" || p.draft != "" || p.editing) {
				t.Fatal("adopted an ID from the file")
			}
		})
	}
}

func TestSidecarMissingPreservesGuest(t *testing.T) {
	store := commentCache(t.TempDir())
	if err := store.save(fixtureSnapshot("sm9", 0, "CACHE")); err != nil {
		t.Fatal(err)
	}
	a, updates := fallbackPlayer(t, store)
	a.settings.values.DanmakuHidden = true
	a.fetch = unexpectedGuest(t)
	a.files.open = os.Open
	dir := t.TempDir()
	for _, name := range []string{"[sm9].mp4.comments.json", "[sm9].json", "other [sm9].comments.json"} {
		if err := os.WriteFile(filepath.Join(dir, name), []byte(sidecarRow), 0600); err != nil {
			t.Fatal(err)
		}
	}
	a.replace(testStream(t), filepath.Join(dir, "[sm9].mp4"), false)
	p := a.current
	view := ui.NewTester(a.draw, 800, 500)
	waitFor(t, updates)()
	view.Frame()
	if !p.autoFetch || p.pending != nil || p.fileStatus != "" || p.fileSource != "" {
		t.Fatal("missing sibling changed the deferred online lookup")
	}
	a.fetch = syntheticGuest(testWatch, guestThreads(mainThread))
	click(t, view, "弾幕")
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("コメント 1 件") || p.savedNotice != "" || len(p.cues) != 1 || p.cues[0].body != "LIVE" {
		t.Fatalf("ordinary public lookup was replaced: %q", view.Texts())
	}
	a.fetch = unexpectedGuest(t)
	chooseMenu(t, view, offlineControl)
	waitFor(t, updates)()
	view.Frame()
	if !view.HasText("保存済みコメント 1 件") || len(p.cues) != 1 || p.cues[0].body != "CACHE" || a.cache.queue != nil {
		t.Fatalf("lost offline cache or saved a partial guest reply: %q", view.Texts())
	}
}

func TestSidecarLateResults(t *testing.T) {
	a, updates := fallbackPlayer(t, commentCache(t.TempDir()))
	a.files.open = os.Open
	a.fetch = unexpectedGuest(t)
	selected := writeComments(t, "別名.json", `[{"body":"MANUAL","vposMs":0}]`)
	view := ui.NewTester(a.draw, 800, 500)
	open := func(stem string) func() {
		t.Helper()
		a.replace(testStream(t), filepath.Join(filepath.Dir(selected), stem+".mp4"), false)
		view.Frame()
		return waitFor(t, updates)
	}
	const name = "動画 [sm9]"
	for _, stem := range []string{name, "次"} {
		if err := os.WriteFile(filepath.Join(filepath.Dir(selected), stem+".comments.json"), []byte(sidecarRow), 0600); err != nil {
			t.Fatal(err)
		}
	}
	other := open(name)
	reopened := open(name)
	other()
	p := a.current
	if p.pending == nil || p.fileSource != "" || len(p.cues) != 0 {
		t.Fatal("old file won after reopening the same path")
	}
	p.selectComments(a, []string{selected}, nil)
	manual := waitFor(t, updates)
	a.setOffline(true)
	manual()
	reopened()
	view.Frame()
	if !view.HasText("ファイル 1 件（動画ID未照合）") || len(p.cues) != 1 || p.cues[0].body != "MANUAL" {
		t.Fatalf("automatic reply replaced manual selection: %q", view.Texts())
	}

	previous := open(name)
	stale := open("次")
	a.setOffline(false)
	view.Frame()
	online := waitFor(t, updates)
	a.setOffline(true)
	view.Frame()
	fresh := waitFor(t, updates)
	previous()
	stale()
	online()
	view.Frame()
	p = a.current
	if p.pending == nil || p.id != "" || len(p.cues) != 0 || p.fileSource != "" {
		t.Fatal("accepted a result across a switch or a mode round trip without an ID")
	}
	fresh()
	view.Frame()
	if !view.HasText("同名ファイル 1 件（動画ID未照合）") || len(p.cues) != 1 || p.cues[0].body != "FILE" {
		t.Fatalf("did not accept the current result: %q", view.Texts())
	}
	late := open(name)
	a.current.request("sm9", a)
	waitFor(t, updates)()
	late()
	view.Frame()
	if !view.HasText("オフライン・動画のみ（保存分なし）") || len(a.current.cues) != 0 || a.cache.queue != nil {
		t.Fatalf("automatic reply replaced the explicit ID request: %q", view.Texts())
	}
}

func TestSidecarSkipsDemoAndAmbiguousNames(t *testing.T) {
	a, _ := fallbackPlayer(t, commentCache(t.TempDir()))
	a.fetch = unexpectedGuest(t)
	a.files.open = func(string) (*os.File, error) {
		t.Error("unexpected automatic file read")
		return nil, os.ErrNotExist
	}
	view := ui.NewTester(a.draw, 800, 500)
	for _, name := range []string{"demo [sm9].mp4", "sm9 nm9.mp4", ".mp4"} {
		a.replace(testStream(t), filepath.Join(t.TempDir(), name), name == "demo [sm9].mp4")
		view.Frame()
		if p := a.current; p.pending != nil || p.autoFetch || p.sidecar != "" || p.id != "" {
			t.Fatalf("unexpected lookup for %q", name)
		}
	}
}

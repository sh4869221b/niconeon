package main

import (
	"bytes"
	"context"
	"fmt"
	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
	"image"
	"image/color"
	"image/png"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync/atomic"
	"testing"
)

const thumbAPI = "https://ext.nicovideo.jp/api/getthumbinfo/"
const thumbCDN = "https://nicovideo.cdn.nimg.jp/thumbnails/"

func testThumbnail(t *testing.T, width int) string {
	t.Helper()
	var b bytes.Buffer
	img := image.NewRGBA(image.Rect(0, 0, width, 36))
	for y := range 36 {
		for x := range width {
			img.SetRGBA(x, y, color.RGBA{20, uint8(x * 2), uint8(y * 6), 255})
		}
	}
	if err := png.Encode(&b, img); err != nil {
		t.Fatal(err)
	}
	return b.String()
}

func thumbMeta(id, target string) string {
	return `<nicovideo_thumb_response status="ok"><thumb><video_id>` + id + `</video_id><thumbnail_url>` + target + `</thumbnail_url></thumb></nicovideo_thumb_response>`
}

func TestThumbnailID(t *testing.T) {
	for name, want := range map[string]string{
		"本編 [SM9].mp4": "sm9", "別名 [sm9] sm9.mp4": "sm9", "sm9 so10.mov": "", "名前のみ.mp4": "", "xsm9.mp4": "",
		columnSample: "sm987654321", strings.Replace(columnSample, "の空", "の空 [sm9]", 1): "",
	} {
		if got := mediafile.ThumbnailID(name); got != want {
			t.Errorf("%s: %s", name, got)
		}
	}
}

func TestThumbnailCache(t *testing.T) {
	base := t.TempDir()
	data := testThumbnail(t, 224)
	var calls int
	s := thumbnailSource{base: commentCache(base), transport: transportFunc(func(r *http.Request) (*http.Response, error) {
		calls++
		if r.Header.Get("Cookie") != "" || r.Header.Get("Authorization") != "" || r.Method != "GET" {
			t.Fatal("not a public GET")
		}
		switch r.URL.String() {
		case thumbAPI + "sm9":
			res := response(200, thumbMeta("sm9", thumbCDN+"9/9.12345"))
			res.Header.Set("Set-Cookie", "demo=x")
			return res, nil
		case thumbCDN + "9/9.12345":
			return response(200, data), nil
		default:
			t.Fatalf("unexpected URL %s", r.URL)
			return nil, nil
		}
	})}
	if s.load(t.Context(), "sm9", true) != nil || s.load(t.Context(), "../sm9", false) != nil || calls != 0 {
		t.Fatal("unexpected read")
	}
	img := s.load(t.Context(), "sm9", false)
	if img == nil || calls != 2 {
		t.Fatal(calls)
	}
	if w, h := img.Size(); w != 160 || h != 25 {
		t.Fatal(w, h)
	}
	restart := thumbnailSource{base: s.base, transport: s.transport}
	if restart.load(t.Context(), "sm9", true) == nil || restart.load(t.Context(), "sm9", false) == nil || calls != 2 {
		t.Fatal("cache not reused")
	}
	file := filepath.Join(base, appName, "thumbnails", "sm9.img")
	if err := os.WriteFile(file, []byte("broken"), 0600); err != nil {
		t.Fatal(err)
	}
	if restart.load(t.Context(), "sm9", true) != nil || calls != 2 {
		t.Fatal("offline miss requested network")
	}
	if restart.load(t.Context(), "sm9", false) == nil || calls != 4 || restart.load(t.Context(), "sm9", true) == nil {
		t.Fatal("cache not repaired")
	}
}

func TestThumbnailReject(t *testing.T) {
	target := thumbCDN + "9/9"
	for _, meta := range []string{thumbMeta("sm9", "https://example.org/9"), thumbMeta("sm9", target+"?x"), thumbMeta("sm9", thumbCDN+"10/10"), thumbMeta("sm10", target), "<bad>"} {
		calls := 0
		s := thumbnailSource{transport: transportFunc(func(r *http.Request) (*http.Response, error) { calls++; return response(200, meta), nil })}
		if s.load(t.Context(), "sm9", false) != nil || calls != 1 {
			t.Fatalf("unexpected request for %s", meta)
		}
	}
	for _, body := range []string{"broken", testThumbnail(t, 2049), strings.Repeat("x", thumbnailLimit+1)} {
		s := thumbnailSource{base: commentCache(t.TempDir()), transport: transportFunc(func(r *http.Request) (*http.Response, error) {
			if r.URL.String() == target {
				return response(200, body), nil
			}
			return response(200, thumbMeta("sm9", target)), nil
		})}
		if s.load(t.Context(), "sm9", false) != nil {
			t.Fatal("accepted invalid image")
		}
		if _, err := os.Stat(filepath.Join(string(s.base), appName)); !os.IsNotExist(err) {
			t.Fatal("cached broken data")
		}
	}
}

func TestFilePanelThumbnails(t *testing.T) {
	a, v, updates := listedPlayer(t, "A [sm9].mp4", "B [SM9].mov", "C.mp4", "D sm10.txt", columnSample)
	b := &a.panel
	data := testThumbnail(t, 64)
	thumbs := &b.thumbnails
	var calls atomic.Int32
	thumbs.source = thumbnailSource{base: commentCache(t.TempDir()), transport: transportFunc(func(r *http.Request) (*http.Response, error) {
		calls.Add(1)
		switch r.URL.String() {
		case thumbAPI + "sm9":
			return response(200, thumbMeta("sm9", thumbCDN+"9/9")), nil
		case thumbCDN + "9/9":
			return response(200, data), nil
		case thumbAPI + "sm987654321":
			return response(404, ""), nil
		default:
			t.Errorf("unexpected %s", r.URL)
			return response(403, ""), nil
		}
	})}
	click(t, v, "ファイル A [sm9].mp4")
	if err := v.ClickWith(ui.Shift, "ファイル B [SM9].mov"); err != nil {
		t.Fatal(err)
	}
	if thumbs.enabled || calls.Load() != 0 {
		t.Fatal("default on")
	}
	toggleFileColumn(t, v, "サムネイル", false)
	drain := func() {
		v.Frame()
		for thumbs.active > 0 {
			waitFor(t, updates)()
			v.Frame()
		}
	}
	drain()
	check := func() {
		t.Helper()
		if len(thumbs.byID) != 2 || len(thumbs.byRow) != 3 || calls.Load() != 3 || b.list.selected.Len() != 2 {
			t.Fatalf("IDs %v rows %d calls %d selected %d", thumbs.byID, len(thumbs.byRow), calls.Load(), b.list.selected.Len())
		}
		for row, item := range thumbs.byRow {
			if (item.bitmap != nil) != (mediafile.ThumbnailID(row.name) == "sm9") {
				t.Fatalf("misbound thumbnail %s", row.name)
			}
		}
	}
	check()
	loaded := thumbs.byID["sm9"].bitmap
	for _, label := range []string{"中", "大", "小（標準）"} {
		selectFileSize(t, v, label)
		drain()
		check()
		if thumbs.byID["sm9"].bitmap != loaded {
			t.Fatalf("%s decoded an already loaded image", label)
		}
	}
	click(t, v, "昇順")
	waitFor(t, updates)()
	drain()
	check()
	a.setOffline(true)
	drain()
	check()
	toggleFileColumn(t, v, "サムネイル", true)
	if len(thumbs.byID) != 0 || calls.Load() != 3 || b.list.selected.Len() != 2 {
		t.Fatal("toggle changed selection or sent request")
	}
}

func TestThumbnailCancellation(t *testing.T) {
	var names []string
	for i := 1; i <= 80; i++ {
		names = append(names, fmt.Sprintf("sm%03d [sm%d].mp4", i, i))
	}
	a, v, updates := listedPlayer(t, names...)
	b := &a.panel
	thumbs := &b.thumbnails
	started := make(chan *http.Request, 100)
	thumbs.source.transport = transportFunc(func(r *http.Request) (*http.Response, error) {
		started <- r
		<-r.Context().Done()
		return nil, context.Canceled
	})
	checkRequests := func() []*http.Request {
		t.Helper()
		first, last := b.list.state.Visible()
		visible := map[string]bool{}
		for _, row := range b.rows[first : last+1] {
			visible[thumbAPI+mediafile.ThumbnailID(row.name)] = true
		}
		if len(thumbs.byID) != len(visible) || len(visible) >= len(names) || thumbs.active != thumbnailWorkers {
			t.Fatalf("visible %d..%d, workers %d, IDs %d", first, last, thumbs.active, len(thumbs.byID))
		}
		var requests []*http.Request
		for range thumbnailWorkers {
			r := waitFor(t, started)
			if !visible[r.URL.String()] {
				t.Fatal("off-screen or duplicate", r.URL)
			}
			delete(visible, r.URL.String())
			requests = append(requests, r)
		}
		return requests
	}
	cancel := func(reqs []*http.Request) {
		t.Helper()
		for _, r := range reqs {
			waitFor(t, r.Context().Done())
		}
		for thumbs.active > 0 {
			waitFor(t, updates)()
		}
	}
	toggleFileColumn(t, v, "サムネイル", false)
	first := checkRequests()
	click(t, v, "ファイル "+names[0])
	v.Key(0, ui.KeyPageDown)
	v.Key(0, ui.KeyPageDown)
	v.Key(0, ui.KeyPageDown)
	v.Frame()
	cancel(first)
	v.Frame()
	next := checkRequests()
	toggleFileColumn(t, v, "サムネイル", true)
	cancel(next)
	toggleFileColumn(t, v, "サムネイル", false)
	next = checkRequests()
	a.setOffline(true)
	cancel(next)
	v.Frame()
	for thumbs.active > 0 {
		waitFor(t, updates)()
		v.Frame()
	}
	if len(started) > 0 {
		t.Fatal("network while offline")
	}
	a.setOffline(false)
	v.Frame()
	next = checkRequests()
	a.visitFolder(t.TempDir())
	cancel(next)
	if len(thumbs.byRow) > 0 || len(started) > 0 {
		t.Fatal("stale rows")
	}
}

func TestFilePanelEpisodeNames(t *testing.T) {
	prefix := "シリーズ名 とても長いサブタイトル とても長いサブタイトル"
	raw := prefix + " Part 12.mp4"
	split := strings.Replace(columnSample, "架空の空 Part 12", prefix+" 第23話", 1)
	a, v, _ := listedPlayer(t, raw, split)
	a.setOffline(true)
	a.panel.width = 280
	// Make the title column the full available width.
	toggleFileColumn(t, v, "投稿者名", true)
	toggleFileColumn(t, v, "動画時間", true)
	for _, on := range []bool{false, true} {
		if on {
			toggleFileColumn(t, v, "サムネイル", false)
		}
		v.Frame()
		v.Frame()
		for _, suffix := range []string{" Part 12.mp4", " 第23話"} {
			if !slices.Contains(v.Texts(), suffix) {
				t.Fatalf("lost %q: %v", suffix, v.Texts())
			}
		}
		click(t, v, "ファイル "+raw)
		checkSelection(t, v, &a.panel, filepath.Join(a.panel.dir, raw))
	}
	for _, name := range []string{"Part 12 予告.mp4", "Counterpart 12.mp4", "第12回.mov", "Part 23a.mp4"} {
		if episodeEnding.MatchString(name) {
			t.Fatal("guessed episode in", name)
		}
	}
}

// Even a successful request may have posted its result just before
// the user moved to a different folder containing the same ID.
func TestThumbnailDelayedCallback(t *testing.T) {
	pngData := testThumbnail(t, 64)
	thumbs := panelThumbnails{enabled: true}
	thumbs.source.transport = transportFunc(func(r *http.Request) (*http.Response, error) {
		if r.URL.String() == thumbAPI+"sm9" {
			return response(200, thumbMeta("sm9", thumbCDN+"9/9")), nil
		}
		return response(200, pngData), nil
	})
	updates := make(chan func(), 2)
	post := func(fn func()) { updates <- fn }
	thumbs.show([]folderEntry{{name: "以前 [sm9].mp4"}}, false, post)
	late := waitFor(t, updates)
	thumbs.stop()
	rows := []folderEntry{{name: "別名 [sm9].mp4"}}
	thumbs.show(rows, true, post)
	late()
	if current := thumbs.byRow[&rows[0]]; current == nil || current.done || current.bitmap != nil {
		t.Fatal("stale result crossed visits")
	}
	waitFor(t, updates)()
	if current := thumbs.byRow[&rows[0]]; current == nil || !current.done || current.bitmap != nil || thumbs.active != 0 {
		t.Fatal("offline miss lost")
	}
}

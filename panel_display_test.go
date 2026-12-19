package main

import (
	"image"
	"image/color"
	"image/draw"
	"path/filepath"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func selectFileSize(t *testing.T, v *ui.Tester, label string) {
	t.Helper()
	if err := v.RightClick("ファイル一覧の列"); err != nil {
		t.Fatal(err)
	}
	if err := v.ChooseMenuItem("サムネイルとファイル名のサイズ", label); err != nil {
		t.Fatal(err)
	}
	v.Frame()
}

func TestFileDisplaySize(t *testing.T) {
	const raw = "旅の記録.mp4"
	const split = "20240301 ｜ sm123 ｜ 雲の会 ｜ 動画A ｜ 14-58.mp4"
	a, v, updates := listedPlayer(t, raw, split)
	b := &a.panel
	b.width = 510
	click(t, v, "ファイル "+raw)
	if b.displaySize != fileSmall || b.thumbnails.enabled {
		t.Fatal("expected original file layout without thumbnails")
	}
	var rowH, nameH, titleH float32
	for _, label := range []string{"小（標準）", "中", "大"} {
		selectFileSize(t, v, label)
		checkSelection(t, v, b, filepath.Join(b.dir, raw))
		row, _ := v.Access("ファイル " + raw)
		name, _ := v.Find(raw)
		title, _ := v.Find("動画A")
		if row.Bounds.H <= rowH || name.H <= nameH || title.H <= titleH ||
			b.thumbnails.enabled || len(updates) > 0 || !v.HasText("14-58") {
			t.Fatalf("%s: row %v, name %v, title %v, texts %q", label, row.Bounds, name, title, v.Texts())
		}
		t.Logf("%s: row %g, name %g, title %g", label, row.Bounds.H, name.H, title.H)
		rowH, nameH, titleH = row.Bounds.H, name.H, title.H
	}
}

func TestFileDisplaySizeList(t *testing.T) {
	a := newApplication()
	defer a.close()
	b := &a.panel
	b.open, b.width, b.rows = true, minPanelWidth, selectionRows(18700)
	v := ui.NewTester(a.draw, 620, 360)
	v.SetScale(1.5)
	b.list.state.ScrollTo(16000, ui.Start)
	v.Frame()
	first, last := b.list.state.Visible()
	if first != 16000 || last-first > 10 {
		t.Fatalf("unexpected page %d..%d", first, last)
	}
	index := last - 1
	click(t, v, "ファイル "+b.rows[index].name)
	selectFileSize(t, v, "大")
	checkSelection(t, v, b, b.rows[index].path)
	row, ok := v.Access("ファイル " + b.rows[index].name)
	if !ok || row.Offscreen || row.Bounds.H < 69 || b.list.cursor != index || len(v.AccessAll()) > 120 {
		t.Fatalf("lost cursor or virtual rows: %+v (%d nodes)", row, len(v.AccessAll()))
	}
	v.Move(row.Bounds.X+8, row.Bounds.Y+10)
	v.Advance(time.Second)
	if _, ok := v.AccessByRole(ui.RoleTooltip, b.rows[index].name); !ok {
		t.Fatalf("missing complete name: %q", v.Texts())
	}
	b.list.state.ScrollTo(17500, ui.Start)
	v.Frame()
	selectFileSize(t, v, "小（標準）")
	checkSelection(t, v, b, b.rows[index].path)
	if top, _ := b.list.state.Visible(); top != 17500 {
		t.Fatalf("offscreen selection moved viewport to %d", top)
	}
	click(t, v, "ファイル "+b.rows[17500].name)
	v.Key(0, ui.KeyDown)
	checkSelection(t, v, b, b.rows[17501].path)
}

func TestThumbnailPresetPixels(t *testing.T) {
	// A 16:9 bitmap should be letterboxed, with the same image retained
	// for every display scale and preset.
	img := image.NewRGBA(image.Rect(0, 0, 160, 90))
	draw.Draw(img, img.Rect, image.NewUniform(color.RGBA{0, 255, 0, 255}), image.Point{}, draw.Src)
	bitmap := ui.NewBitmap(img)
	a := newApplication()
	defer a.close()
	b := &a.panel
	b.open, b.width = true, 340
	b.rows = []folderEntry{{path: "sm9.mp4", name: "sm9.mp4"}}
	b.thumbnails.enabled = true
	b.thumbnails.byID = map[string]*thumbnail{"sm9": {bitmap: bitmap, done: true}}
	v := ui.NewTester(a.draw, 840, 450)
	for _, scale := range []float32{1, 1.5, 2} {
		v.SetScale(scale)
		for i, label := range []string{"小（標準）", "中", "大"} {
			selectFileSize(t, v, label)
			pixels := v.Image()
			var box image.Rectangle
			for y := 0; y < pixels.Bounds().Dy(); y++ {
				for x := 0; x < int(320*scale); x++ {
					if p := pixels.RGBAAt(x, y); p.R < 30 && p.G > 220 && p.B < 30 {
						box = box.Union(image.Rect(x, y, x+1, y+1))
					}
				}
			}
			w := int(float32(40+i*20) * scale)
			h := w * 9 / 16
			if box.Dx() < w-1 || box.Dx() > w+1 || box.Dy() < h-1 || box.Dy() > h+1 ||
				b.thumbnails.byRow[&b.rows[0]].bitmap != bitmap {
				t.Fatalf("%s %gx: image %v, want %dx%d", label, scale, box, w, h)
			}
			t.Logf("%s %gx: %v", label, scale, box)
		}
	}
}

func TestFileSizeMenu(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.panel.open = true
	v := ui.NewTester(a.draw, 620, 360)
	v.SetScale(1.5)
	for i, label := range []string{"中", "大", "小（標準）"} {
		if err := v.RightClick("ファイル一覧の列"); err != nil {
			t.Fatal(err)
		}
		entry, ok := v.Access("サムネイルとファイル名のサイズ")
		if !ok || entry.Offscreen {
			t.Fatalf("size menu inaccessible: %+v", entry)
		}
		r := entry.Bounds
		v.Move(r.X+r.W/2, r.Y+r.H/2)
		v.Advance(time.Second)
		for j, option := range []string{"小（標準）", "中", "大"} {
			item, ok := v.AccessByRole(ui.RoleMenuItemRadio, option)
			if !ok || item.Offscreen || item.Checked != (i == j) {
				t.Fatalf("wrong radio state %+v, expected %d, texts %q", item, i, v.Texts())
			}
		}
		click(t, v, label)
		if len(v.Menu()) > 0 || a.panel.displaySize != fileDisplaySize((i+1)%3) {
			t.Fatalf("did not choose %q: %v", label, v.Menu())
		}
	}
}

func TestFileSizesWithFiveColumns(t *testing.T) {
	a, v, updates := listedPlayer(t, "20240301｜sm123｜星空制作部｜雲の旅｜14-58.mp4")
	a.setOffline(true)
	toggleFileColumn(t, v, "投稿日", false)
	toggleFileColumn(t, v, "動画ID", false)
	toggleFileColumn(t, v, "サムネイル", false)
	for a.panel.thumbnails.active > 0 {
		waitFor(t, updates)()
		v.Frame()
	}
	var previous float32
	for _, label := range []string{"小（標準）", "中", "大"} {
		selectFileSize(t, v, label)
		author, ok := v.Find("星空制作部")
		date, _ := v.Find("20240301")
		if !ok || author.W < 28 || date.X <= previous {
			t.Fatalf("%s: author %v and date %v, previous date x=%g", label, author, date, previous)
		}
		t.Logf("%s: author %v date %v", label, author, date)
		previous = date.X
	}
}

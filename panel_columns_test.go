package main

import (
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const columnSample = "20240229übsm987654321üb星空制作部üb架空の空 Part 12üb1：07：25.mp4"

func TestSplitFileName(t *testing.T) {
	want := mediafile.Fields{Title: "架空の空 Part 12", Author: "星空制作部", Duration: "1：07：25", Date: "20240229", ID: "sm987654321"}
	if f, ok := mediafile.Parse(columnSample); !ok || f != want {
		t.Fatalf("fields %+v", f)
	}
	if f, ok := mediafile.Parse("20241231übnm12üb架空の投稿者übA.Büb0:09.MOV"); !ok || f.Title != "A.B" || f.Duration != "0:09" {
		t.Fatalf("fields %+v", f)
	}
	for _, pair := range [][2]string{
		{"20240229", "20230229"}, {"20240229", "2024-02-29"}, {"sm987654321", ""}, {"sm987654321", "sm0"}, {"sm987654321", "prefixsm9"},
		{"星空制作部", "  "}, {"星空制作部", "作者üb別名"}, {"架空の空 Part 12", ""}, {"Part 12", "Partüb12"},
		{"1：07：25", "1：60：00"}, {"1：07：25", "3:6"}, {"1：07：25", "12:60"}, {"1：07：25", ""}, {"mp4", "txt"}, {"üb", "ub"},
	} {
		name := strings.Replace(columnSample, pair[0], pair[1], 1)
		if f, ok := mediafile.Parse(name); ok {
			t.Errorf("split ambiguous %q: %+v", name, f)
		}
	}
}

const windowsColumnSample = "20240301｜sm987654321｜星空制作部｜雲の旅 Part 12｜4-02.mp4"

func TestWindowsFileFields(t *testing.T) {
	for _, sep := range []string{"｜", "|", "│", "∣", "￨", "¦", "üb", " ｜ ", "　｜　"} {
		for _, duration := range []string{"7", "59", "4-02", "14-58", "1-04-02", "0:03", "1：05：00"} {
			name := strings.Join([]string{"20240301", "sm987654321", "星空制作部", "雲の旅 Part 12", duration}, sep) + ".mp4"
			want := mediafile.Fields{Title: "雲の旅 Part 12", Author: "星空制作部", Duration: duration, Date: "20240301", ID: "sm987654321"}
			if f, ok := mediafile.Parse(name); !ok || f != want {
				t.Errorf("%q: got %+v, want %+v", name, f, want)
			}
		}
	}
	for _, bad := range []string{"60", "1200", "-4", "4-2", "60-00", "1-60-00", "1-00-60", "1-00：02", "12分", "4--02"} {
		if f, ok := mediafile.Parse(strings.Replace(windowsColumnSample, "4-02", bad, 1)); ok {
			t.Errorf("invalid duration %q accepted: %+v", bad, f)
		}
	}
	for _, name := range []string{
		"20240301｜sm123｜海｜空｜山｜4-2.mp4",
		"20240301｜sm123│海｜山｜7.mp4",
		"20240301｜sm123｜　｜山｜7.mp4",
		"20240301｜sm123｜海｜ ｜7.mp4",
		"20240301｜sm123｜海｜7.mp4",
		"20240230｜sm123｜海｜山｜7.mp4",
		"20240301｜sm0｜海｜山｜7.mp4",
		"20240301｜sm123｜海｜山｜7.mp4.bak",
	} {
		if f, ok := mediafile.Parse(name); ok {
			t.Errorf("ambiguous or invalid %q accepted: %+v", name, f)
		}
	}
	if f, ok := mediafile.Parse("20240301｜sm123｜海｜空│山-旅｜7.mp4"); !ok || f.Title != "空│山-旅" {
		t.Fatalf("different punctuation in title: %+v", f)
	}
}

func TestFullwidthTitleDelimiters(t *testing.T) {
	for _, title := range []string{"空｜山", "｜空｜", "空 ｜ 山｜海", "空｜12-43", "空｜｜海"} {
		for _, duration := range []string{"12-43", "1-12-43"} {
			name := strings.Join([]string{"20240301", "sm123", "架空の投稿者", title, duration}, " ｜ ") + ".mp4"
			want := mediafile.Fields{Title: title, Author: "架空の投稿者", Duration: duration, Date: "20240301", ID: "sm123"}
			if f, ok := mediafile.Parse(name); !ok || f != want {
				t.Errorf("%q: got %+v, want %+v", name, f, want)
			}
		}
	}
}

func TestWindowsFileColumnMenu(t *testing.T) {
	withPipe := strings.Replace(windowsColumnSample, "雲の旅", "雲｜旅", 1)
	unparseable := strings.Replace(windowsColumnSample, "4-02", "4-2", 1)
	a, v, updates := listedPlayer(t, withPipe, unparseable)
	a.panel.width = 510
	label := "ファイル " + withPipe
	click(t, v, label)
	check := func(author, duration bool) {
		t.Helper()
		texts := v.Texts()
		if !slices.Contains(texts, unparseable) || slices.Contains(texts, withPipe) ||
			!slices.Contains(texts, "雲｜旅 Part 12") || slices.Contains(texts, "星空制作部") != author ||
			slices.Contains(texts, "4-02") != duration {
			t.Fatalf("author %t, duration %t: %v", author, duration, texts)
		}
		checkSelection(t, v, &a.panel, filepath.Join(a.panel.dir, withPipe))
	}
	check(true, true)
	toggleFileColumn(t, v, "投稿者名", true)
	check(false, true)
	toggleFileColumn(t, v, "動画時間", true)
	check(false, false)
	toggleFileColumn(t, v, "投稿者名", false)
	check(true, false)
	toggleFileColumn(t, v, "動画時間", false)
	check(true, true)
	if len(updates) != 0 {
		t.Fatal("changing a column started background work")
	}
}

func checkColumnOrder(t *testing.T, items []string, want ...string) {
	t.Helper()
	// Named separators now sit between the column headings.
	items = slices.DeleteFunc(slices.Clone(items), func(s string) bool { return strings.HasSuffix(s, "の列幅") })
	start := slices.Index(items, want[0])
	if start < 0 || start+len(want) > len(items) || !slices.Equal(items[start:start+len(want)], want) {
		t.Fatalf("want consecutive %q in %q", want, items)
	}
}

func TestFileColumnOrder(t *testing.T) {
	a, v, _ := listedPlayer(t, "20240301｜sm12｜作者A｜空｜7.mp4")
	a.panel.width = 510
	v.Frame()
	v.Frame()
	checkColumnOrder(t, v.Texts(), "投稿者名", "動画名", "動画時間")
	checkColumnOrder(t, v.Texts(), "作者A", "空", "7")
	if err := v.RightClick("ファイル一覧の列"); err != nil {
		t.Fatal(err)
	}
	checkColumnOrder(t, v.Menu(), "投稿日", "動画ID", "投稿者名", "動画名", "動画時間")
	v.Key(0, ui.KeyEscape)
	toggleFileColumn(t, v, "動画ID", false)
	toggleFileColumn(t, v, "投稿日", false)
	checkColumnOrder(t, v.Texts(), "投稿日", "動画ID", "投稿者名", "動画名", "動画時間")
	checkColumnOrder(t, v.Texts(), "20240301", "sm12", "作者A", "空", "7")
	toggleFileColumn(t, v, "投稿者名", true)
	toggleFileColumn(t, v, "動画時間", true)
	checkColumnOrder(t, v.Texts(), "投稿日", "動画ID", "動画名")
	checkColumnOrder(t, v.Texts(), "20240301", "sm12", "空")
	if a.panel.columnToggles != 2|4|8|16 {
		t.Fatalf("saved column bits changed: %b", a.panel.columnToggles)
	}
}

func openColumnMenu(t *testing.T, v *ui.Tester) {
	t.Helper()
	header, ok := v.Find("ファイル一覧の列")
	if !ok {
		t.Fatal("missing file header")
	}
	// On narrow layouts the centre may belong to a divider. A physical
	// right click must open the header menu there as well.
	v.RightClickAt(header.X+header.W/2, header.Y+header.H/2)
	if len(v.Menu()) == 0 {
		t.Fatal("header right click did not open the column menu")
	}
}

func toggleFileColumn(t *testing.T, v *ui.Tester, name string, wasOn bool) {
	t.Helper()
	openColumnMenu(t, v)
	if item, ok := v.AccessByRole(ui.RoleMenuItemCheckBox, name); !ok || item.Checked != wasOn {
		t.Fatalf("column %s: %+v %v", name, item, v.Menu())
	}
	if err := v.ChooseMenuItem(name); err != nil {
		t.Fatal(err)
	}
	v.Frame()
}

func TestFilePanelColumns(t *testing.T) {
	bad := strings.Replace(columnSample, "空 Part", "空übPart", 1)
	a, v, updates := listedPlayer(t, columnSample, bad, "普通 [sm9].mp4")
	a.panel.width = 510
	click(t, v, "弾幕")
	label := "ファイル " + columnSample
	click(t, v, label)
	path := filepath.Join(a.panel.dir, columnSample)
	expect := func(text string, want bool) {
		t.Helper()
		if slices.Contains(v.Texts(), text) != want {
			t.Fatalf("%s: %v", text, v.Texts())
		}
	}
	expect("架空の空 Part 12", true)
	expect("星空制作部", true)
	expect("1：07：25", true)
	expect(bad, true)
	expect("20240229", false)
	expect("sm987654321", false)
	toggleFileColumn(t, v, "投稿日", false)
	toggleFileColumn(t, v, "動画ID", false)
	expect("20240229", true)
	expect("sm987654321", true)
	v.SetSize(620, 360)
	v.Frame()
	checkSelection(t, v, &a.panel, path)
	for _, name := range []string{"投稿日", "動画ID", "動画名", "投稿者名", "動画時間"} {
		toggleFileColumn(t, v, name, true)
	}
	expect(columnSample, true)
	checkSelection(t, v, &a.panel, path)
	if len(updates) > 0 {
		t.Fatal("column toggle started work")
	}
	v.Advance(time.Second)
	click(t, v, label)
	click(t, v, label)
	waitFor(t, updates)()
	v.Frame()
	if a.current.file != columnSample {
		t.Fatal(a.current.file)
	}
}

func dragFileColumn(t *testing.T, v *ui.Tester, name string, dx float32) {
	t.Helper()
	grip, ok := v.AccessByRole(ui.RoleSeparator, name+"の列幅")
	if !ok || grip.Bounds.W < 8 || grip.Bounds.H < 10 {
		t.Fatalf("missing resize target: %+v", grip)
	}
	x, y := grip.Bounds.X+grip.Bounds.W/2, grip.Bounds.Y+grip.Bounds.H/2
	v.Press(x, y)
	v.Move(x+dx, y)
	v.Release(x+dx, y)
	v.Frame()
}

func TestFileColumnDrag(t *testing.T) {
	for _, scale := range []float32{1, 1.5, 2} {
		a, v, updates := listedPlayer(t, "20240301｜sm12｜作者A｜空｜7.mp4")
		v.SetSize(1360, 690)
		v.SetScale(scale)
		b := &a.panel
		b.width = 760
		v.Frame()
		click(t, v, "ファイル "+b.rows[0].name)
		toggleFileColumn(t, v, "投稿日", false)
		toggleFileColumn(t, v, "動画ID", false)
		bounds := func(name string) ui.Rect {
			t.Helper()
			r, ok := v.Find(name)
			if !ok {
				t.Fatalf("missing %q at %gx, %q", name, scale, v.Texts())
			}
			return r
		}
		labels := orderedColumns(fieldHeaders)
		fields, _ := mediafile.Parse(b.rows[0].name)
		check := func() {
			t.Helper()
			for i, field := range orderedColumns(fields) {
				h, r := bounds(labels[i].text), bounds(field.text)
				if h.X-r.X > 1 || r.X-h.X > 1 || h.W-r.W > 1 || r.W-h.W > 1 {
					t.Fatalf("%gx: %s heading %+v row %+v", scale, field.text, h, r)
				}
			}
		}
		check()
		for i, col := range labels[:4] {
			before := bounds(col.text)
			next := bounds(labels[i+1].text)
			dragFileColumn(t, v, col.text, 21)
			after := bounds(col.text)
			if delta := after.W - before.W; delta < 19 || delta > 23 || bounds(labels[i+1].text).W > next.W-19 || !b.columnWidths.valid() {
				t.Fatalf("%gx %s: before %v after %v next %v widths %v", scale, col.text, before, after, next, b.columnWidths)
			}
			check()
		}
		dragFileColumn(t, v, "投稿者名", -900)
		if w := bounds("投稿者名").W; w < 23 || w > 25 {
			t.Fatalf("column clamp: %v", w)
		}
		before := b.columnWidths
		v.SetSize(630, 380)
		v.Frame()
		v.SetSize(1360, 690)
		v.Frame()
		check()
		toggleFileColumn(t, v, "投稿者名", true)
		if b.columnWidths != before {
			t.Fatal("narrowing or hiding altered preferences")
		}
		dragFileColumn(t, v, "動画ID", -18)
		if b.columnWidths[2] != before[2] || b.columnWidths[3] <= before[3] {
			t.Fatal("divider did not skip hidden column")
		}
		toggleFileColumn(t, v, "投稿者名", false)
		check()
		if err := v.RightClick("ファイル一覧の列"); err != nil {
			t.Fatal(err)
		}
		if err := v.ChooseMenuItem("列幅を初期値に戻す"); err != nil {
			t.Fatal(err)
		}
		v.Frame()
		if b.columnWidths != (columnWidths{}) || b.list.selected.Len() != 1 || b.order != (folderOrder{}) || len(updates) != 0 {
			t.Fatalf("reset or selection changed: %v", b.columnWidths)
		}
	}
}

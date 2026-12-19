package main

import (
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const columnSample = "20240229übsm987654321üb星空制作部üb架空の空 Part 12üb1：07：25.mp4"

func TestSplitFileName(t *testing.T) {
	want := fileFields{"架空の空 Part 12", "星空制作部", "1：07：25", "20240229", "sm987654321"}
	if f, ok := splitFileName(columnSample); !ok || f != want {
		t.Fatalf("fields %+v", f)
	}
	if f, ok := splitFileName("20241231übnm12üb架空の投稿者übA.Büb0:09.MOV"); !ok || f.title != "A.B" || f.duration != "0:09" {
		t.Fatalf("fields %+v", f)
	}
	for _, pair := range [][2]string{
		{"20240229", "20230229"}, {"20240229", "2024-02-29"}, {"sm987654321", ""}, {"sm987654321", "sm0"}, {"sm987654321", "prefixsm9"},
		{"星空制作部", "  "}, {"星空制作部", "作者üb別名"}, {"架空の空 Part 12", ""}, {"Part 12", "Partüb12"},
		{"1：07：25", "1：60：00"}, {"1：07：25", "3:6"}, {"1：07：25", "12:60"}, {"1：07：25", ""}, {"mp4", "txt"}, {"üb", "ub"},
	} {
		name := strings.Replace(columnSample, pair[0], pair[1], 1)
		if f, ok := splitFileName(name); ok {
			t.Errorf("split ambiguous %q: %+v", name, f)
		}
	}
}

func toggleFileColumn(t *testing.T, v *ui.Tester, name string, wasOn bool) {
	t.Helper()
	if err := v.RightClick("ファイル一覧の列"); err != nil {
		t.Fatal(err)
	}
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

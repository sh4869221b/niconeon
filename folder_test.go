package main

import (
	"context"
	"errors"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"
)

func folderFixture(t *testing.T) string {
	t.Helper()
	dir := t.TempDir()
	for i, name := range []string{"a 春.MP4", "B 夏.mov", "秋 #01.m4v"} {
		p := filepath.Join(dir, name)
		if err := os.WriteFile(p, make([]byte, []int{12, 300, 2}[i]), 0600); err != nil {
			t.Fatal(err)
		}
		stamp := time.Date(2026, 1, []int{3, 1, 2}[i], 14, 0, 0, 0, time.Local)
		if err := os.Chtimes(p, stamp, stamp); err != nil {
			t.Fatal(err)
		}
	}
	return dir
}

func checkFolderNames(t *testing.T, rows []folderEntry, want ...string) {
	t.Helper()
	var got []string
	for _, row := range rows {
		got = append(got, row.name)
	}
	if !slices.Equal(got, want) {
		t.Fatalf("got %q, want %q", got, want)
	}
}

func TestFolderOrdering(t *testing.T) {
	dir := folderFixture(t)
	if err := os.Mkdir(filepath.Join(dir, "映像"), 0700); err != nil {
		t.Fatal(err)
	}
	rows, err := readFolder(t.Context(), dir, os.Open)
	if err != nil {
		t.Fatal(err)
	}
	for column, names := range [][]string{
		byName:     {"a 春.MP4", "B 夏.mov", "秋 #01.m4v"},
		byModified: {"B 夏.mov", "秋 #01.m4v", "a 春.MP4"},
		bySize:     {"秋 #01.m4v", "a 春.MP4", "B 夏.mov"},
	} {
		for _, desc := range []bool{false, true} {
			folderOrder{column: column, descending: desc}.sort(rows)
			checkFolderNames(t, rows, "映像", names[0], names[1], names[2])
			slices.Reverse(names)
		}
	}
	for i := range rows {
		row := &rows[i]
		if row.path != filepath.Join(dir, row.name) || row.dir != (i == 0) || row.dir && row.size != 0 {
			t.Fatalf("incorrect path, type or folder size: %+v", row)
		}
		row.modified = time.Time{}
		row.size = 1 << 34
	}
	for _, column := range []int{byModified, bySize} {
		folderOrder{column: column}.sort(rows)
		checkFolderNames(t, rows, "映像", "a 春.MP4", "B 夏.mov", "秋 #01.m4v")
	}
}

func TestFolderErrorsAndCancellation(t *testing.T) {
	dir := folderFixture(t)
	for _, tc := range []struct{ path, reason string }{
		{filepath.Join(dir, "消えた"), "見つかりません"},
		{filepath.Join(dir, "a 春.MP4"), "フォルダーではありません"},
	} {
		rows, err := readFolder(t.Context(), tc.path, os.Open)
		if rows != nil || err == nil || !strings.Contains(folderError(err), tc.reason) {
			t.Errorf("reading %q: %v %v", tc.path, rows, err)
		}
	}
	ctx, cancel := context.WithCancel(t.Context())
	cancel()
	if rows, err := readFolder(ctx, dir, os.Open); rows != nil || !errors.Is(err, context.Canceled) {
		t.Fatalf("published a cancelled read: %v %v", rows, err)
	}
}

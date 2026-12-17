//go:build windows && amd64

package main

import (
	"context"
	"crypto/rand"
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"
	"testing"
)

func TestWindowsRecycleRejectsAmbiguousPaths(t *testing.T) {
	for _, path := range []string{
		"", ".", "..", "C:", `C:\`, `C:relative`, `\\server\share\file`, `\\?\C:\movie.mp4`,
		`\\.\C:\movie.mp4`, `C:\folder\..\movie.mp4`, `C:\folder\.\file`, `C:\a\\b`,
		`C:\a\CON.txt`, `C:\NUL`, `C:\file:stream`, `C:\folder.\file`, `C:\file `,
		`C:\ foo`, `C:\$recycle.bin\file`, `C:\RECYCLER\file`, `C:\A.{B}\movie`,
		`C:\a*\b`, `C:\folder/file`, "C:\\a\u202eb.mp4", "C:\\a\n.mp4",
		"C:\\" + strings.Repeat("💿", 130), "C:\\x\x00",
	} {
		if validBinPath(path) {
			t.Errorf("accepted %q", path)
		}
	}
	if !validBinPath(`D:\記録 01\録画 [1] #01.mp4`) {
		t.Fatal("rejected normal Japanese path")
	}
}

func TestWindowsRecycleHRESULT(t *testing.T) {
	for _, hr := range []uint32{
		0x00270001, 0x00270004, 0x0027000b, 0x00270010, // yes, retry, pending and pending delete
		0x80270035, 0x80270036, 0x80270037, 0x80270038, 0x8027003a, // including FORCE_NUKE
	} {
		if recycleHRESULT(hr) != errBinUnavailable {
			t.Errorf("did not refuse 0x%08x", hr)
		}
	}
	for _, hr := range []uint32{0x800704c7, 0x80004004, 0x80270000, 0x80270001, 0x00270005} {
		if !recycleFailure(recycleHRESULT(hr)).cancelled {
			t.Errorf("did not recognize cancellation 0x%08x", hr)
		}
	}
	for _, hr := range []uint32{0x80070005, 0x80270002, 0x80270021, 0x80270022} {
		if !errors.Is(recycleHRESULT(hr), syscall.ERROR_ACCESS_DENIED) {
			t.Errorf("did not refuse access denied 0x%08x", hr)
		}
	}
	private := &os.PathError{Path: `C:\private\file`, Err: errors.New("unknown")}
	if got := recycleFailure(private); got.moved || strings.Contains(got.label(), "private") {
		t.Fatal("unexpected result or path disclosure")
	}
}

func TestWindowsRecycleChangedAndLinkedItems(t *testing.T) {
	dir := recycleTestDir(t)
	unique := func() string { return filepath.Join(dir, "MyGo-"+rand.Text()) }
	file := func(path string) folderEntry {
		t.Helper()
		if err := os.WriteFile(path, []byte("synthetic"), 0600); err != nil {
			t.Fatal(err)
		}
		return listedFixture(t, path)
	}
	check := func(e folderEntry, player *recyclePlayer, want error) {
		t.Helper()
		if _, err := recycleOne(t.Context(), e, player); err != want {
			t.Fatalf("unexpected error %v, want %v", err, want)
		}
		if got, err := os.ReadFile(e.path); err != nil || string(got) != "synthetic" {
			t.Fatal("fixture changed on rejection")
		}
	}
	t.Run("same name size and mtime", func(t *testing.T) {
		row := file(unique())
		kept := unique()
		if err := os.Rename(row.path, kept); err != nil {
			t.Fatal(err)
		}
		file(row.path)
		if err := os.Chtimes(row.path, row.modified, row.modified); err != nil {
			t.Fatal(err)
		}
		check(row, nil, errBinChanged)
		if _, err := os.Stat(kept); err != nil {
			t.Fatal(err)
		}
	})
	t.Run("hard link", func(t *testing.T) {
		row := file(unique())
		if err := os.Link(row.path, unique()); err != nil {
			t.Fatal(err)
		}
		check(row, nil, errBinPath)
	})
	t.Run("ancestor junction", func(t *testing.T) {
		real, link := unique(), unique()
		if err := os.Mkdir(real, 0700); err != nil {
			t.Fatal(err)
		}
		row := file(filepath.Join(real, rand.Text()))
		if err := exec.CommandContext(t.Context(), "cmd.exe", "/d", "/c", "mklink", "/J", link, real).Run(); err != nil {
			t.Fatal(err)
		}
		row.path = filepath.Join(link, row.name)
		check(row, nil, errBinPath)
	})
	t.Run("junction inside the selected folder", func(t *testing.T) {
		target, real := unique(), unique()
		for _, d := range []string{target, real} {
			if err := os.Mkdir(d, 0700); err != nil {
				t.Fatal(err)
			}
		}
		kept := file(filepath.Join(real, rand.Text()))
		junction := filepath.Join(target, rand.Text())
		if err := exec.CommandContext(t.Context(), "cmd.exe", "/d", "/c", "mklink", "/J", junction, real).Run(); err != nil {
			t.Fatal(err)
		}
		if _, err := recycleOne(t.Context(), listedFixture(t, target), nil); err != errBinPath {
			t.Fatalf("unexpected result %v", err)
		}
		if _, err := os.Lstat(junction); err != nil {
			t.Fatal(err)
		}
		if _, err := os.Stat(kept.path); err != nil {
			t.Fatal(err)
		}
	})
	t.Run("unknown player", func(t *testing.T) {
		row := file(unique())
		check(row, &recyclePlayer{stop: func() bool { t.Fatal("unexpected stop"); return false }}, errBinUnknown)
	})
	t.Run("swap during decoder shutdown", func(t *testing.T) {
		row := file(unique())
		f, err := os.Open(row.path)
		if err != nil {
			t.Fatal(err)
		}
		defer f.Close()
		player := &recyclePlayer{source: f, stop: func() bool {
			if err := f.Close(); err != nil {
				t.Fatal(err)
			}
			if err := os.Rename(row.path, unique()); err != nil {
				t.Fatal(err)
			}
			file(row.path)
			return true
		}}
		check(row, player, errBinRelease)
	})
	t.Run("cancel before operation", func(t *testing.T) {
		row := file(unique())
		ctx, cancel := context.WithCancel(t.Context())
		cancel()
		if _, err := recycleOne(ctx, row, nil); err != context.Canceled {
			t.Fatalf("expected cancellation: %v", err)
		}
		if _, err := os.Stat(row.path); err != nil {
			t.Fatal(err)
		}
	})
}

func TestWindowsDeleteByHandle(t *testing.T) {
	dir := recycleTestDir(t)
	fixture := func() folderEntry {
		t.Helper()
		path := filepath.Join(dir, "MyGo-"+rand.Text()+".mp4")
		if err := os.WriteFile(path, []byte("synthetic"), 0600); err != nil {
			t.Fatal(err)
		}
		return listedFixture(t, path)
	}
	refuse := func(e folderEntry, player *recyclePlayer) {
		t.Helper()
		if got := deletePermanently(t.Context(), e, player); got.deleted || got.moved || got.reason == "" {
			t.Fatal(got)
		}
		if data, err := os.ReadFile(e.path); err != nil || string(data) != "synthetic" {
			t.Fatal("rejected file changed")
		}
	}
	t.Run("replacement", func(t *testing.T) {
		e := fixture()
		if err := os.Rename(e.path, e.path+".saved"); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(e.path, []byte("synthetic"), 0600); err != nil {
			t.Fatal(err)
		}
		if err := os.Chtimes(e.path, e.modified, e.modified); err != nil {
			t.Fatal(err)
		}
		refuse(e, nil)
	})
	t.Run("hardlink", func(t *testing.T) {
		e := fixture()
		if err := os.Link(e.path, e.path+".alias"); err != nil {
			t.Fatal(err)
		}
		refuse(e, nil)
	})
	t.Run("locked", func(t *testing.T) {
		e := fixture()
		lock, err := os.Open(e.path)
		if err != nil {
			t.Fatal(err)
		}
		defer lock.Close()
		refuse(e, nil)
	})
	t.Run("unknown", func(t *testing.T) {
		refuse(fixture(), &recyclePlayer{})
	})
	t.Run("active", func(t *testing.T) {
		e := fixture()
		source, err := os.Open(e.path)
		if err != nil {
			t.Fatal(err)
		}
		defer source.Close()
		stopped := false
		got := deletePermanently(t.Context(), e, &recyclePlayer{source: source, stop: func() bool {
			stopped = true
			return source.Close() == nil
		}})
		if _, err := os.Stat(e.path); !stopped || !got.deleted || !os.IsNotExist(err) {
			t.Fatalf("stop=%t result=%+v err=%v", stopped, got, err)
		}
	})
}

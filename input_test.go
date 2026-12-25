package main

import (
	"os"
	"path/filepath"
	"testing"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
)

func TestDetectID(t *testing.T) {
	for name, want := range map[string]string{
		"sm9.mp4": "sm9", "歌 [SM1234].mp4": "sm1234", "曲_nm121_1080p.M4V": "nm121", "作品so45（公式）.mov": "so45",
		"sm10 - sm10.mp4": "sm10", "C:\\sm999\\video.mp4": "", "/sm999/scene.mp4": "",
		"so11 (sm11).mp4": "", "movie_20261214.mp4": "", "prism123.mp4": "", "so5a.mov": "",
		"sm001.mp4": "", "sm0.mov": "", "nm123456789012345678901.mp4": "", "sm1sm2.mp4": "",
		"sm.9.mp4": "", "lv123.mp4": "", "ſm123.mp4": "", "sm９.mp4": "",
	} {
		if got, _ := mediafile.VideoID(name); got != want {
			t.Errorf("VideoID(%q) = %q, want %q", name, got, want)
		}
	}
}

func TestLocalVideo(t *testing.T) {
	dir := t.TempDir()
	for _, filename := range []string{"動画 #100% [sm9].MP4", "clip.m4v", "clip.mov"} {
		path := filepath.Join(dir, filename)
		if err := os.WriteFile(path, []byte{1}, 0600); err != nil {
			t.Fatal(err)
		}
		f, err := openLocalVideo(path)
		if err != nil {
			t.Fatal(err)
		}
		if err := f.Close(); err != nil || f.Name() != path {
			t.Fatalf("open %q: %q %v", path, f.Name(), err)
		}
	}
	for _, path := range []string{"", dir, "https://example.invalid/video.mp4", "file://test.mp4", "//example.invalid/video.mp4",
		`\\server\share\a.mp4`, `\\?\C:\a.mp4`, `C:\file:other.mp4`, "test.m3u8", "missing.mp4"} {
		if got, err := openLocalVideo(path); err == nil {
			got.Close()
			t.Errorf("accepted %q as %q", path, got.Name())
		}
	}
}

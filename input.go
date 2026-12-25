package main

import (
	"errors"
	"os"
	"path/filepath"
	"strings"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
)

var (
	errInvalidID   = errors.New("sm・nm・so で始まる動画IDを入力してください")
	errInvalidFile = errors.New("ローカルの MP4・M4V・MOV ファイルを選んでください")
	errUnreadable  = errors.New("動画ファイルを読み取れません")
)

// Keep the validated file open for the decoder's lifetime. Its handle
// identifies the playing file even if another path refers to it.
func openLocalVideo(path string) (*os.File, error) {
	// Never interpret a drop or command-line value as a network URL,
	// device, UNC share, playlist or alternate data stream.
	if path == "" || strings.HasPrefix(strings.ReplaceAll(path, "\\", "/"), "//") ||
		strings.Contains(path[len(filepath.VolumeName(path)):], ":") {
		return nil, errInvalidFile
	}
	abs, err := filepath.Abs(path)
	if err != nil || strings.HasPrefix(filepath.ToSlash(abs), "//") || !mediafile.Supported(abs) {
		return nil, errInvalidFile
	}
	// Stat can succeed even when a writer denies read sharing.
	f, err := os.Open(abs)
	if err != nil {
		return nil, errUnreadable
	}
	info, err := f.Stat()
	if err != nil || !info.Mode().IsRegular() || info.Size() == 0 {
		f.Close()
		return nil, errUnreadable
	}
	return f, nil
}

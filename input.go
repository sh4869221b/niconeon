package main

import (
	"errors"
	"os"
	"path/filepath"
	"regexp"
	"strings"
)

var (
	validID         = regexp.MustCompile(`^(sm|nm|so)[1-9][0-9]{0,19}$`)
	fileID          = regexp.MustCompile(`(?:[sS][mM]|[nN][mM]|[sS][oO])[0-9]+`)
	errInvalidID    = errors.New("sm・nm・so で始まる動画IDを入力してください")
	errInvalidFile  = errors.New("ローカルの MP4・M4V・MOV ファイルを選んでください")
	errUnreadable   = errors.New("動画ファイルを読み取れません")
	videoExtensions = []string{"mp4", "m4v", "mov"}
)

func asciiAlnum(b byte) bool {
	return ('a' <= b && b <= 'z') || ('A' <= b && b <= 'Z') || ('0' <= b && b <= '9')
}

// Only the basename participates. Japanese titles and separators such as
// '_' can border an ID, ASCII words and different IDs are ambiguous.
func detectID(path string) string {
	id, _ := fileVideoID(path)
	return id
}

// A manual import may lack an ID, but must not silently treat two
// contradictory IDs in a filename as a file with no ID.
func fileVideoID(path string) (id string, conflict bool) {
	name := path[strings.LastIndexAny(path, "/\\")+1:]
	for _, m := range fileID.FindAllStringIndex(name, -1) {
		i, j := m[0], m[1]
		if i > 0 && asciiAlnum(name[i-1]) || j < len(name) && asciiAlnum(name[j]) {
			continue
		}
		candidate := strings.ToLower(name[i:j])
		if !validID.MatchString(candidate) {
			continue
		}
		if id != "" && id != candidate {
			return "", true
		}
		id = candidate
	}
	return id, false
}

func videoExtension(path string) bool {
	for _, ext := range videoExtensions {
		if strings.EqualFold(filepath.Ext(path), "."+ext) {
			return true
		}
	}
	return false
}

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
	if err != nil || strings.HasPrefix(filepath.ToSlash(abs), "//") || !videoExtension(abs) {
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

package main

import (
	"cmp"
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"
)

type folderEntry struct {
	path, name, folded string
	// Readdir on NTFS includes the volume and file ID. Retain that
	// snapshot so a later operation can reject a same-name replacement.
	info, parent os.FileInfo
	dir          bool
	modified     time.Time
	size         int64
}

type folderOrder struct {
	column     int
	descending bool
}

const (
	byName = iota
	byModified
	bySize
)

func (o folderOrder) sort(rows []folderEntry) {
	slices.SortFunc(rows, o.compare)
}

func (o folderOrder) compare(a, b folderEntry) int {
	// Keep folders reachable at the top in either direction. Their
	// sizes are all zero: never walk a subtree to calculate a total.
	if a.dir != b.dir {
		if a.dir {
			return -1
		}
		return 1
	}
	var d int
	switch o.column {
	case byModified:
		d = a.modified.Compare(b.modified)
	case bySize:
		d = cmp.Compare(a.size, b.size)
	}
	if d == 0 {
		d = cmp.Or(cmp.Compare(a.folded, b.folded), cmp.Compare(a.name, b.name))
	}
	if o.descending {
		return -d
	}
	return d
}

var (
	errLocalFolder = errors.New("ローカルドライブのフォルダーを選んでください")
	errNotFolder   = errors.New("フォルダーではありません")
)

func folderError(err error) string {
	switch {
	case errors.Is(err, os.ErrNotExist):
		return "フォルダーが見つかりません"
	case errors.Is(err, os.ErrPermission):
		return "フォルダーへのアクセス権がありません"
	case err == errLocalFolder || err == errNotFolder:
		return err.Error()
	}
	// The path is already in the header. Keep the OS reason for other
	// failures, e.g. an unavailable device or a sharing violation.
	var pe *os.PathError
	if errors.As(err, &pe) {
		err = pe.Err
	}
	return fmt.Sprintf("フォルダーを読み込めません（%v）", err)
}

func readFolder(ctx context.Context, path string, open func(string) (*os.File, error)) ([]folderEntry, error) {
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	f, err := open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil {
		return nil, err
	}
	if !info.IsDir() {
		return nil, errNotFolder
	}
	// On Windows Readdir returns the metadata with each batch. No need to
	// open individual files, follow links or read any video data.
	var rows []folderEntry
	for ctx.Err() == nil {
		batch, err := f.Readdir(256)
		for _, item := range batch {
			if !item.IsDir() && !item.Mode().IsRegular() {
				continue
			}
			name := item.Name()
			row := folderEntry{
				path: filepath.Join(path, name), name: name, folded: strings.ToLower(name),
				info: item, parent: info,
				dir: item.IsDir(), modified: item.ModTime(),
			}
			if !row.dir {
				row.size = item.Size()
			}
			rows = append(rows, row)
		}
		if err == io.EOF {
			return rows, nil
		}
		if err != nil {
			return nil, err
		}
	}
	return nil, ctx.Err()
}

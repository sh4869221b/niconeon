//go:build windows && amd64

package main

import (
	"context"
	"errors"
	"io"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"time"
	"unicode"
	"unsafe"
)

var (
	kernel32             = syscall.NewLazyDLL("kernel32.dll")
	getDriveType         = kernel32.NewProc("GetDriveTypeW")
	getVolumeInformation = kernel32.NewProc("GetVolumeInformationW")
	getFinalPath         = kernel32.NewProc("GetFinalPathNameByHandleW")
	getFileInfoEx        = kernel32.NewProc("GetFileInformationByHandleEx")
	queryRecycleBin      = shell32.NewProc("SHQueryRecycleBinW")

	errBinPath        = errors.New("パスやリンクを安全に確認できません")
	errBinDrive       = errors.New("固定のローカル NTFS ドライブだけが対象です")
	errBinUnavailable = errors.New("このドライブのごみ箱は使用できません")
	errBinChanged     = errors.New("一覧の表示後に対象が変わりました")
	errBinUnknown     = errors.New("再生中の動画を特定できません")
	errBinRelease     = errors.New("動画を停止しましたがファイルの解放を確認できません。使用中のアプリを閉じてください")
	errBinVerify      = errors.New("移動を確認できません。ごみ箱と元の場所を確認してください")
)

func validBinPath(path string) bool {
	if !validProfilePath(path) || filepath.Clean(path) != path ||
		strings.IndexFunc(path, func(r rune) bool { return unicode.IsControl(r) || unicode.In(r, unicode.Cf, unicode.Zl, unicode.Zp) }) >= 0 {
		return false
	}
	wide, err := syscall.UTF16FromString(path)
	if err != nil || len(wide) > syscall.MAX_PATH {
		return false
	}
	for part := range strings.SplitSeq(path[3:], `\`) {
		if strings.EqualFold(part, "$Recycle.Bin") || strings.EqualFold(part, "RECYCLER") ||
			strings.Contains(part, ".{") || strings.TrimSpace(part) != part {
			return false
		}
	}
	return true
}

func checkBinDrive(root string, needBin bool) error {
	p, err := syscall.UTF16PtrFromString(root)
	if err != nil {
		return errBinPath
	}
	drive, _, _ := getDriveType.Call(uintptr(unsafe.Pointer(p)))
	const driveFixed = 3
	if drive != driveFixed {
		return errBinDrive
	}
	var fs [32]uint16
	var flags uint32
	ok, _, _ := getVolumeInformation.Call(uintptr(unsafe.Pointer(p)), 0, 0, 0, 0, uintptr(unsafe.Pointer(&flags)),
		uintptr(unsafe.Pointer(&fs[0])), uintptr(len(fs)))
	// Readdir must capture file IDs during enumeration, not open the
	// path lazily at the time of the first SameFile comparison.
	const required = 0x00010000 | 0x01000000 // FILE_SUPPORTS_OBJECT_IDS | FILE_SUPPORTS_OPEN_BY_FILE_ID
	if ok == 0 || syscall.UTF16ToString(fs[:]) != "NTFS" || flags&required != required {
		return errBinDrive
	}
	if !needBin {
		return nil
	}
	var info struct {
		size         uint32
		bytes, items int64
	}
	info.size = uint32(unsafe.Sizeof(info))
	hr, _, _ := queryRecycleBin.Call(uintptr(unsafe.Pointer(p)), uintptr(unsafe.Pointer(&info)))
	if uint32(hr) != 0 {
		return errBinUnavailable
	}
	return nil
}

func finalName(f *os.File) string {
	raw, err := f.SyscallConn()
	if err != nil {
		return ""
	}
	var buf [syscall.MAX_PATH + 4]uint16
	var n uintptr
	if raw.Control(func(fd uintptr) {
		n, _, _ = getFinalPath.Call(fd, uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)), 0)
	}) != nil || n == 0 || n >= uintptr(len(buf)) {
		return ""
	}
	return strings.TrimPrefix(syscall.UTF16ToString(buf[:n]), `\\?\`)
}

// Never open a link's target. Each parent is held without delete sharing
// until the operation returns, so a rename cannot redirect a later lookup.
func openBinPath(path string, access, share uint32) (*os.File, error) {
	p, err := syscall.UTF16PtrFromString(path)
	if err != nil {
		return nil, errBinPath
	}
	h, err := syscall.CreateFile(p, access, share, nil, syscall.OPEN_EXISTING,
		syscall.FILE_FLAG_BACKUP_SEMANTICS|syscall.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if err != nil {
		return nil, err
	}
	var data syscall.ByHandleFileInformation
	if syscall.GetFileInformationByHandle(h, &data) != nil || data.FileAttributes&syscall.FILE_ATTRIBUTE_REPARSE_POINT != 0 ||
		data.FileAttributes&syscall.FILE_ATTRIBUTE_DIRECTORY == 0 && data.NumberOfLinks != 1 {
		syscall.CloseHandle(h)
		return nil, errBinPath
	}
	if data.FileAttributes&syscall.FILE_ATTRIBUTE_DIRECTORY != 0 {
		// A directory with case-sensitive lookup may have two entries
		// the Shell considers equivalent. Never let it choose between them.
		const fileCaseSensitiveInfo = 23
		var flags uint32
		ok, _, _ := getFileInfoEx.Call(uintptr(h), fileCaseSensitiveInfo, uintptr(unsafe.Pointer(&flags)), unsafe.Sizeof(flags))
		if ok == 0 || flags != 0 {
			syscall.CloseHandle(h)
			return nil, errBinPath
		}
	}
	f := os.NewFile(uintptr(h), path)
	if finalName(f) != path {
		f.Close()
		return nil, errBinPath
	}
	return f, nil
}

func matchesEntry(f *os.File, e folderEntry) bool {
	info, err := f.Stat()
	return err == nil && os.SameFile(info, e.info) && info.IsDir() == e.dir && info.ModTime().Equal(e.modified) &&
		(e.dir || info.Mode().IsRegular() && info.Size() == e.size)
}

const shareRW = syscall.FILE_SHARE_READ | syscall.FILE_SHARE_WRITE

// A folder is one item. Reject it as a whole if the tree contains a
// reparse point (including ones the browser omits). Only inspect metadata
// after confirmation. Never follow a link or recursively delete children.
func checkRecycleFolder(ctx context.Context, path string, expected os.FileInfo) error {
	f, err := openBinPath(path, syscall.FILE_LIST_DIRECTORY|fileReadAttributes, shareRW)
	if err != nil {
		return err
	}
	defer f.Close()
	if info, err := f.Stat(); err != nil || !info.IsDir() || !os.SameFile(info, expected) {
		return errBinChanged
	}
	for {
		if ctx.Err() != nil {
			return ctx.Err()
		}
		entries, err := f.Readdir(256)
		for _, entry := range entries {
			data, ok := entry.Sys().(*syscall.Win32FileAttributeData)
			if !ok || data.FileAttributes&syscall.FILE_ATTRIBUTE_REPARSE_POINT != 0 {
				return errBinPath
			}
			child := filepath.Join(path, entry.Name())
			if !validBinPath(child) || filepath.Base(child) != entry.Name() {
				return errBinPath
			}
			if entry.IsDir() {
				if err := checkRecycleFolder(ctx, child, entry); err != nil {
					return err
				}
			}
		}
		if err == io.EOF {
			return nil
		}
		if err != nil {
			return err
		}
	}
}

// Only touch the active decoder if the item is the same file or a real
// ancestor. An alias or stale path must never select a different video.
func releaseForRecycle(ctx context.Context, e folderEntry, player *recyclePlayer) error {
	if player == nil {
		return nil
	}
	if player.source == nil {
		return errBinUnknown
	}
	playing, err := player.source.Stat()
	if err != nil {
		return errBinUnknown
	}
	if !e.dir && !os.SameFile(playing, e.info) {
		return nil
	}
	path := finalName(player.source)
	if !validBinPath(path) {
		return errBinUnknown
	}
	if e.dir {
		rel, err := filepath.Rel(e.path, path)
		if err != nil || !filepath.IsLocal(rel) {
			return nil
		}
		if !strings.HasPrefix(path, e.path+`\`) {
			return errBinUnknown
		}
	} else if path != e.path {
		return errBinUnknown
	}
	if !player.stop() {
		return errBinUnknown
	}
	// Close may return before Media Foundation has released its last
	// reader. Require a successful exclusive open of the same video.
	deadline := time.Now().Add(2 * time.Second)
	for {
		f, err := openBinPath(path, syscall.GENERIC_READ, 0)
		if err == nil {
			info, statErr := f.Stat()
			if f.Close() != nil || statErr != nil || !os.SameFile(info, playing) {
				return errBinRelease
			}
			return nil
		}
		if err != syscall.Errno(32) || time.Now().After(deadline) {
			return errBinRelease
		}
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-time.After(50 * time.Millisecond):
		}
	}
}

func recycleFailure(err error) recycleResult {
	switch {
	case errors.Is(err, context.Canceled):
		return recycleResult{cancelled: true}
	case errors.Is(err, os.ErrPermission):
		return recycleResult{reason: "アクセスが拒否されました"}
	case errors.Is(err, os.ErrNotExist):
		return recycleResult{reason: errBinChanged.Error()}
	case errors.Is(err, syscall.Errno(32)):
		return recycleResult{reason: "他のアプリが使用中です"}
	}
	switch err {
	case errBinDrive, errBinPath, errBinUnavailable, errBinChanged, errBinUnknown, errBinRelease, errBinVerify:
		return recycleResult{reason: err.Error()}
	}
	return recycleResult{reason: errBinUnavailable.Error()}
}

func moveToRecycleBin(ctx context.Context, e folderEntry, player *recyclePlayer) recycleResult {
	if _, err := recycleOne(ctx, e, player); err != nil {
		return recycleFailure(err)
	}
	return recycleResult{moved: true}
}

const fileReadAttributes = 0x80

// Hold every parent and the original identity throughout the operation.
// Only the recycle path needs a Shell bin and supports directories.
func withPinnedEntry(ctx context.Context, e folderEntry, needBin bool, apply func(*os.File) (string, error)) (string, error) {
	if ctx.Err() != nil {
		return "", ctx.Err()
	}
	if (!needBin && e.dir) || !validBinPath(e.path) || e.name != filepath.Base(e.path) || e.info == nil || e.parent == nil ||
		e.info.Name() != e.name || !e.parent.IsDir() {
		return "", errBinPath
	}
	if err := checkBinDrive(e.path[:3], needBin); err != nil {
		return "", err
	}
	// Pin each component from the root down. A reparse point at any
	// level, including a mount point, must fail before Shell parsing.
	parent := filepath.Dir(e.path)
	path := e.path[:3]
	for {
		if ctx.Err() != nil {
			return "", ctx.Err()
		}
		f, err := openBinPath(path, syscall.FILE_LIST_DIRECTORY|fileReadAttributes, shareRW)
		if err != nil {
			return "", err
		}
		defer f.Close()
		info, err := f.Stat()
		if err != nil || !info.IsDir() {
			return "", errBinPath
		}
		if path == parent {
			if !os.SameFile(info, e.parent) {
				return "", errBinChanged
			}
			break
		}
		part, _, _ := strings.Cut(strings.TrimPrefix(parent[len(path):], `\`), `\`)
		path = filepath.Join(path, part)
	}
	target, err := openBinPath(e.path, fileReadAttributes, shareRW|syscall.FILE_SHARE_DELETE)
	if err != nil {
		return "", err
	}
	defer target.Close()
	if e.dir {
		// Check the directory ID and tree before comparing timestamps.
		// A new junction can also change the directory's write time.
		if err := checkRecycleFolder(ctx, e.path, e.info); err != nil {
			return "", err
		}
	}
	if !matchesEntry(target, e) {
		return "", errBinChanged
	}
	return apply(target)
}

const deleteAccess = 0x10000

func recycleOne(ctx context.Context, e folderEntry, player *recyclePlayer) (string, error) {
	return withPinnedEntry(ctx, e, true, func(target *os.File) (string, error) {
		dst, err := recycleShell(e.path, func() error {
			if ctx.Err() != nil {
				return ctx.Err()
			}
			if finalName(target) != e.path || !matchesEntry(target, e) {
				return errBinChanged
			}
			if err := releaseForRecycle(ctx, e, player); err != nil {
				return err
			}
			// Recheck after decoder shutdown, immediately before RecycleItem.
			check, err := openBinPath(e.path, fileReadAttributes|deleteAccess, shareRW)
			if err != nil {
				return err
			}
			same := matchesEntry(check, e)
			if check.Close() != nil || !same {
				return errBinChanged
			}
			return ctx.Err()
		})
		if err != nil {
			return "", err
		}
		if !strings.HasPrefix(strings.ToUpper(dst), strings.ToUpper(e.path[:3])+`$RECYCLE.BIN\`) {
			return "", errBinVerify
		}
		now, err := profileIdentity(dst)
		_, originalErr := os.Lstat(e.path)
		if err != nil || !os.SameFile(now, e.info) || !os.IsNotExist(originalErr) {
			return "", errBinVerify
		}
		return dst, nil
	})
}

var setFileInformation = kernel32.NewProc("SetFileInformationByHandle")

// The only permanent operation. Never delete by path after checking a
// handle: request disposition on that very handle, with no sharing.
func deletePermanently(ctx context.Context, e folderEntry, player *recyclePlayer) recycleResult {
	_, err := withPinnedEntry(ctx, e, false, func(target *os.File) (string, error) {
		if ctx.Err() != nil {
			return "", ctx.Err()
		}
		if finalName(target) != e.path || !matchesEntry(target, e) {
			return "", errBinChanged
		}
		if err := releaseForRecycle(ctx, e, player); err != nil {
			return "", err
		}
		f, err := openBinPath(e.path, fileReadAttributes|deleteAccess, 0)
		if err != nil {
			return "", err
		}
		defer f.Close()
		if !matchesEntry(f, e) || finalName(target) != e.path {
			return "", errBinChanged
		}
		if ctx.Err() != nil {
			return "", ctx.Err()
		}
		const fileDispositionInfo = 4
		disposition := byte(1) // FILE_DISPOSITION_INFO.DeleteFile
		ok, _, callErr := setFileInformation.Call(f.Fd(), fileDispositionInfo,
			uintptr(unsafe.Pointer(&disposition)), unsafe.Sizeof(disposition))
		if ok == 0 {
			return "", callErr
		}
		return "", nil
	})
	if err != nil {
		failure := recycleFailure(err)
		if failure.reason == errBinUnavailable.Error() {
			failure.reason = "完全に削除できませんでした"
		}
		return failure
	}
	if _, err := os.Lstat(e.path); !os.IsNotExist(err) {
		return recycleResult{reason: "完全削除を確認できません。元の場所を確認してください"}
	}
	return recycleResult{deleted: true}
}

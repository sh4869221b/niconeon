//go:build windows && amd64

package main

import (
	"crypto/sha256"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"unicode/utf8"
	"unsafe"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconeon-mygo/internal/profilefs"
)

const profileOption = "--profile-dir"

var (
	errProfileArgs     = errors.New("起動引数の先頭で --profile-dir にローカルフォルダーの絶対パスを 1 つ指定してください。空白を含むパスは二重引用符で囲みます。")
	errProfileDir      = errors.New("既定の保存先とは別の、書き込み可能なローカルフォルダーを指定してください。リンクやネットワークドライブは使えません。")
	errProfileSettings = errors.New("試用先の settings.json を読み書きできません。ファイルの内容やアクセス権を確認してください。")
)

// Only command-line arguments reach this parser. A file picker or a drop
// can never switch a running player's profile.
func profileArgs(args []string) (dir string, rest []string, err error) {
	rest = args
	for i, arg := range args {
		name, value, joined := strings.Cut(arg, "=")
		if !strings.EqualFold(name, profileOption) {
			continue
		}
		if i != 0 {
			return "", nil, errProfileArgs
		}
		rest = args[1:]
		if !joined {
			if len(rest) == 0 {
				return "", nil, errProfileArgs
			}
			value, rest = rest[0], rest[1:]
		}
		dir = strings.TrimSuffix(filepath.FromSlash(value), `\`)
		if !validProfilePath(dir) {
			return "", nil, errProfileArgs
		}
	}
	if dir != "" {
		// Catch extra arguments (e.g. an unquoted path) before creating
		// anything. The player still handles video validation and errors.
		files := rest
		if len(files) > 0 && files[0] == "--demo" {
			files = files[1:]
		}
		if len(files) > 1 || len(files) == 1 && !mediafile.Supported(files[0]) {
			return "", nil, errProfileArgs
		}
	}
	return dir, rest, nil
}

// Check the original components before Clean can discard an ambiguous
// segment. IsAbs alone also accepts UNC, device and non-letter volumes.
func validProfilePath(dir string) bool {
	if len(dir) < 4 || !(dir[0] >= 'A' && dir[0] <= 'Z' || dir[0] >= 'a' && dir[0] <= 'z') ||
		dir[1:3] != `:\` || !utf8.ValidString(dir) || !filepath.IsLocal(dir[3:]) ||
		strings.ContainsAny(dir[3:], `<>:"|?*`) || strings.IndexFunc(dir, func(r rune) bool { return r < 32 }) >= 0 {
		return false
	}
	for part := range strings.SplitSeq(dir[3:], `\`) {
		base, _, _ := strings.Cut(part, ".")
		if part == "" || strings.HasSuffix(part, " ") || strings.HasSuffix(part, ".") ||
			base != "" && !filepath.IsLocal(strings.TrimRight(base, " ")) {
			return false
		}
	}
	return true
}

func localDrive(root string) bool {
	ptr, err := syscall.UTF16PtrFromString(root)
	if err != nil {
		return false
	}
	driveType, _, _ := syscall.NewLazyDLL("kernel32.dll").NewProc("GetDriveTypeW").Call(uintptr(unsafe.Pointer(ptr)))
	return driveType == 2 || driveType == 3 || driveType == 6 // removable, fixed or RAM disk
}

// Use the same application subdirectory and stores as a normal launch,
// but never point either store at a default base, even via an 8.3 name
// or a different drive letter mapped to the same local directory.
func prepareProfile(dir string) error {
	if !localDrive(dir[:3]) {
		return errProfileDir
	}
	config, _ := os.UserConfigDir()
	cache, _ := os.UserCacheDir()
	type defaultRoot struct{ base, app os.FileInfo }
	var defaults []defaultRoot
	for _, base := range []string{config, cache} {
		base = strings.TrimPrefix(filepath.FromSlash(base), `\\?\`)
		if len(base) < 3 || base[1:3] != `:\` || !localDrive(base[:3]) {
			continue
		}
		app := filepath.Join(base, appName)
		rel, err := filepath.Rel(app, dir)
		if strings.EqualFold(filepath.Clean(base), dir) || err == nil && filepath.IsLocal(rel) {
			return errProfileDir
		}
		// These directories need not exist on first use. Compare their
		// identities when available, without opening any default documents.
		baseInfo, _ := os.Stat(base)
		appInfo, _ := os.Stat(app)
		defaults = append(defaults, defaultRoot{baseInfo, appInfo})
	}
	// Never use MkdirAll through an unchecked ancestor. Lstat excludes
	// directory junctions as well as symbolic links on Windows.
	path := dir[:3]
	parts := strings.Split(dir[3:], `\`)
	for i, part := range parts {
		path = filepath.Join(path, part)
		info, err := os.Lstat(path)
		if errors.Is(err, os.ErrNotExist) {
			if os.Mkdir(path, 0700) != nil {
				return errProfileDir
			}
			continue
		}
		if err != nil || !info.IsDir() {
			return errProfileDir
		}
		for _, root := range defaults {
			if os.SameFile(info, root.app) || os.SameFile(info, root.base) &&
				(i == len(parts)-1 || strings.EqualFold(parts[i+1], appName)) {
				return errProfileDir
			}
		}
	}
	for _, sub := range []string{appName, "comments"} {
		path = filepath.Join(path, sub)
		if err := os.Mkdir(path, 0700); err != nil && !errors.Is(err, os.ErrExist) {
			return errProfileDir
		}
		if info, err := os.Lstat(path); err != nil || !info.IsDir() || probeProfileDir(path) != nil {
			return errProfileDir
		}
	}
	return nil
}

// Both stores first publish a synced temporary file with a hard link.
// Test those operations without creating or replacing any user document.
func probeProfileDir(dir string) error {
	root, err := profilefs.Open(dir, false)
	if err != nil {
		return err
	}
	defer root.Close()
	tmp, err := profilefs.Stage(root, []byte("1"))
	if err != nil {
		return err
	}
	defer root.Remove(tmp)
	link := tmp + ".link"
	if err := profilefs.Publish(root, tmp, link, true); err != nil {
		return err
	}
	return root.Remove(link)
}

// Lstat alone cannot distinguish a regular file from a hard link to
// settings or a saved comment from a different profile.
func singleProfileFile(f *os.File) bool {
	var info syscall.ByHandleFileInformation
	return syscall.GetFileInformationByHandle(syscall.Handle(f.Fd()), &info) == nil &&
		info.NumberOfLinks == 1 && info.FileAttributes&syscall.FILE_ATTRIBUTE_REPARSE_POINT == 0
}

// File.Stat captures the Windows file ID immediately. Reopening by name
// after an external move or drive remap must not select another profile.
func profileIdentity(dir string) (os.FileInfo, error) {
	f, err := os.OpenFile(dir, os.O_RDONLY|syscall.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	return f.Stat()
}

func (a *application) configureProfile(args []string) ([]string, error) {
	dir, rest, err := profileArgs(args)
	if err != nil {
		return nil, err
	}
	if dir == "" {
		a.loadSettings()
		dir, _ = os.UserCacheDir()
		a.configureProfileStores(dir, func() bool { return true })
		return rest, nil
	}
	if err := prepareProfile(dir); err != nil {
		return nil, err
	}
	selected, err := profileIdentity(dir)
	if err != nil || !selected.IsDir() {
		return nil, errProfileDir
	}
	current := func() bool {
		now, err := profileIdentity(dir)
		return err == nil && now.IsDir() && os.SameFile(selected, now)
	}
	// Check existing settings before reading them. A writable parent
	// alone does not guarantee that the document can be updated.
	path := filepath.Join(dir, appName, "settings.json")
	f, err := os.OpenFile(path, os.O_RDWR|syscall.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, errProfileSettings
	}
	if f != nil {
		defer f.Close()
		if !singleProfileFile(f) {
			return nil, errProfileSettings
		}
	}
	store, values, err := openSettings(dir)
	if err != nil {
		return nil, errProfileSettings
	}
	// An alternate profile never shares the standard WebView2 session.
	// Include directory identity so reusing a path (or a removable drive
	// letter) cannot sign a new profile into the previous one's account.
	folder, err := os.OpenFile(dir, os.O_RDONLY|syscall.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if err != nil {
		return nil, errProfileDir
	}
	defer folder.Close()
	var info syscall.ByHandleFileInformation
	if now, statErr := folder.Stat(); statErr != nil || !os.SameFile(now, selected) ||
		syscall.GetFileInformationByHandle(syscall.Handle(folder.Fd()), &info) != nil {
		return nil, errProfileDir
	}
	identity := fmt.Sprintf("%s:%08x:%08x%08x:%08x%08x", strings.ToLower(dir), info.VolumeSerialNumber,
		info.FileIndexHigh, info.FileIndexLow, info.CreationTime.HighDateTime, info.CreationTime.LowDateTime)
	a.past.sessionName = fmt.Sprintf("niconeon-official-account-v1-alt-%x", sha256.Sum256([]byte(identity)))
	a.applySettings(func(values playerSettings) error {
		if !current() {
			return errProfileDir
		}
		return store.save(values)
	}, values)
	a.configureProfileStores(dir, current)
	return rest, nil
}

func (a *application) configureProfileStores(dir string, current func() bool) {
	a.panel.loadState(dir)
	a.panel.thumbnails.source = thumbnailSource{base: dir, current: current, allowed: singleProfileFile}
	a.loadTextFilters(dir)
	a.configureComments(commentCache(dir), current)
}

func (a *application) configureComments(cache commentCache, current func() bool) {
	store, users, err := openPosterStore(string(cache))
	access := cacheAccess{allowed: singleProfileFile}
	if err != nil {
		a.posters.notice = posterLoadNotice
	} else {
		access.key, access.prepare = store.key, store.prepare
		a.posters.entries, a.posters.save = users, store.save
		a.cache.history = &historyStore{cache, access, current}
	}
	a.fetch = (commentSource{key: access.key}).fetch
	a.files = commentFileSource{open: openCommentFile, key: access.key}
	a.cache.load = func(id string) (commentSnapshot, error) {
		if !current() {
			return commentSnapshot{}, errProfileDir
		}
		s, err := cache.loadChecked(id, access)
		if err == nil && s.hasPosters() && (store == nil || store.prepare(false) != nil) {
			return commentSnapshot{}, errPosterData
		}
		return s, err
	}
	a.cache.save = func(s commentSnapshot, session *commentWrites) error {
		if !current() {
			return errProfileDir
		}
		if store == nil {
			return errPosterData
		}
		return cache.writeChecked(s, session, access)
	}
}

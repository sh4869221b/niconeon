//go:build windows && amd64

package main

import (
	"errors"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"unicode/utf8"
	"unsafe"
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
		if len(files) > 1 || len(files) == 1 && !videoExtension(files[0]) {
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
// but never point either store at a default base, even via an 8.3 alias.
func prepareProfile(dir string) error {
	if !localDrive(dir[:3]) {
		return errProfileDir
	}
	config, _ := os.UserConfigDir()
	cache, _ := os.UserCacheDir()
	for _, base := range []string{config, cache} {
		if base == "" {
			continue
		}
		rel, err := filepath.Rel(filepath.Join(base, appName), dir)
		if strings.EqualFold(filepath.Clean(base), dir) || err == nil && filepath.IsLocal(rel) {
			return errProfileDir
		}
	}
	// Never use MkdirAll through an unchecked ancestor. Lstat excludes
	// directory junctions as well as symbolic links on Windows.
	path := dir[:3]
	for part := range strings.SplitSeq(dir[3:], `\`) {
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
		for _, base := range []string{config, cache} {
			if !strings.EqualFold(filepath.VolumeName(base), dir[:2]) {
				continue
			}
			if path == dir && sameDirectory(info, base) || sameDirectory(info, filepath.Join(base, appName)) {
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

func sameDirectory(info os.FileInfo, path string) bool {
	other, err := os.Stat(path)
	return err == nil && os.SameFile(info, other)
}

// Both stores first publish a synced temporary file with a hard link.
// Test those operations without creating or replacing any user document.
func probeProfileDir(dir string) error {
	f, err := os.CreateTemp(dir, ".profile-*.tmp")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	if _, err = f.WriteString("1"); err == nil {
		err = f.Sync()
	}
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return err
	}
	link := f.Name() + ".link"
	if err := os.Link(f.Name(), link); err != nil {
		return err
	}
	return os.Remove(link)
}

// Lstat alone cannot distinguish a regular file from a hard link to
// settings or a saved comment from a different profile.
func singleProfileFile(f *os.File) bool {
	var info syscall.ByHandleFileInformation
	return syscall.GetFileInformationByHandle(syscall.Handle(f.Fd()), &info) == nil &&
		info.NumberOfLinks == 1 && info.FileAttributes&syscall.FILE_ATTRIBUTE_REPARSE_POINT == 0
}

func (a *application) configureProfile(args []string) ([]string, error) {
	dir, rest, err := profileArgs(args)
	if err != nil {
		return nil, err
	}
	if dir == "" {
		a.loadSettings()
		dir, _ = os.UserCacheDir()
		cache := commentCache(dir)
		a.cache.load, a.cache.save = cache.load, cache.write
		return rest, nil
	}
	if err := prepareProfile(dir); err != nil {
		return nil, err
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
	a.applySettings(store, values)
	cache := commentCache(dir)
	a.cache.load = func(id string) (commentSnapshot, error) {
		return cache.loadChecked(id, singleProfileFile)
	}
	a.cache.save = func(s commentSnapshot, session *commentWrites) error {
		return cache.writeChecked(s, session, singleProfileFile)
	}
	return rest, nil
}

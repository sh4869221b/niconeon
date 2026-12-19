//go:build windows && amd64

package main

import (
	"errors"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
)

func TestWindowsProfileArguments(t *testing.T) {
	const dir = `C:\試用 設定\A=1`
	for _, files := range [][]string{
		nil, {"--demo"}, {"--demo", "動画 A.mp4"},
		{`D:\動画 1\本編 [sm9].MOV`}, {`..\予告.m4v`}, {"--profile-dir.mp4"},
	} {
		for _, prefix := range [][]string{nil, {profileOption, dir}, {profileOption + "=" + filepath.ToSlash(dir) + "/"}} {
			args := slices.Concat(prefix, files)
			want := dir
			if prefix == nil {
				want = ""
			}
			got, rest, err := profileArgs(args)
			if err != nil || got != want || !slices.Equal(rest, files) {
				t.Fatalf("%q -> %q %q (%v)", args, got, rest, err)
			}
		}
	}
	for _, args := range [][]string{
		{profileOption}, {profileOption + "="}, {profileOption, "--demo"},
		{profileOption, dir, profileOption, dir}, {profileOption + "=" + dir, profileOption + "=" + dir},
		{"movie.mp4", profileOption, dir}, {"--demo", profileOption + "=" + dir},
		{profileOption, dir, "unquoted"}, {profileOption, dir, "1.mp4", "2.mp4"},
	} {
		if _, _, err := profileArgs(args); !errors.Is(err, errProfileArgs) {
			t.Errorf("accepted ambiguous invocation %q", args)
		}
	}
	for _, path := range []string{
		"", " ", ".", "..", "relative", `\rooted`, `C:drive-relative`, `C:\`, `1:\bad`,
		`\\host\share`, "//host/share", `\\?\C:\device`, `\\.\pipe\x`, `\??\C:\device`,
		"file:///C:/profile", "https://example.invalid", `C:\trial:stream`, `C:\un*safe`,
		`C:\bad"quote`, "C:\\bad\x00name", "C:\\bad\tname", `C:\bad.\trial`, `C:\trial `,
		`C:\a\.\b`, `C:\a\..\b`, `C:\a\\b`, `C:\NUL`, `C:\com1.txt\x`, `C:\CONOUT$`,
	} {
		if _, _, err := profileArgs([]string{profileOption, path, "movie.mp4"}); !errors.Is(err, errProfileArgs) {
			t.Errorf("accepted unsafe trial path %q", path)
		}
	}
}

func TestWindowsProfileInvalidStorage(t *testing.T) {
	config, cache := t.TempDir(), t.TempDir()
	t.Setenv("APPDATA", config)
	t.Setenv("LOCALAPPDATA", cache)
	original := filepath.Join(config, appName, "settings.json")
	const prefs = `{"version":1,"volumePercent":13,"offline":true}`
	writeSettingsFixture(t, original, prefs)
	reject := func(dir string) {
		t.Helper()
		a := newApplication()
		args, err := a.configureProfile([]string{profileOption, dir, "movie [sm9].mp4"})
		if err == nil || args != nil || a.settings.save != nil || a.cache.load != nil || a.cache.save != nil ||
			a.settings.values.Offline || a.volume != 0.5 {
			t.Fatalf("failed launch still usable or loaded defaults for %q (%v)", dir, err)
		}
		checkSettingsFile(t, original, prefs)
	}
	for _, dir := range []string{config, strings.ToUpper(cache), filepath.Join(config, appName, "extra"),
		filepath.Join(cache, appName, "comments")} {
		reject(dir)
	}
	for _, rel := range []string{appName, filepath.Join(appName, "comments"), filepath.Join(appName, "settings.json")} {
		dir := t.TempDir()
		path := filepath.Join(dir, rel)
		writeSettingsFixture(t, path, "invalid")
		reject(dir)
		if data, err := os.ReadFile(path); err != nil || string(data) != "invalid" {
			t.Fatalf("changed invalid file %s (%v)", rel, err)
		}
	}
	dir := t.TempDir()
	path := filepath.Join(dir, appName, "settings.json")
	writeSettingsFixture(t, path, prefs)
	if err := os.Chmod(path, 0400); err != nil {
		t.Fatal(err)
	}
	defer os.Chmod(path, 0600)
	reject(dir)
	if files, err := os.ReadDir(cache); err != nil || len(files) != 0 {
		t.Fatalf("default cache touched on failure: %v (%v)", files, err)
	}
}

func TestWindowsProfileRejectsRedirects(t *testing.T) {
	t.Setenv("APPDATA", t.TempDir())
	t.Setenv("LOCALAPPDATA", t.TempDir())
	for _, rel := range []string{"trial", filepath.Join("trial", appName), filepath.Join("trial", appName, "comments")} {
		t.Run(rel, func(t *testing.T) {
			parent, target := t.TempDir(), t.TempDir()
			link := filepath.Join(parent, rel)
			if err := os.MkdirAll(filepath.Dir(link), 0700); err != nil {
				t.Fatal(err)
			}
			if err := os.Symlink(target, link); err != nil {
				t.Skipf("cannot create a temporary symlink: %v", err)
			}
			dir := filepath.Join(parent, "trial")
			if rel == "trial" {
				dir = filepath.Join(dir, "child")
			}
			if _, err := newApplication().configureProfile([]string{profileOption, dir}); err == nil {
				t.Fatal("followed redirected trial directory")
			}
			if files, err := os.ReadDir(target); err != nil || len(files) != 0 {
				t.Fatalf("wrote outside trial: %v (%v)", files, err)
			}
		})
	}
}

func TestWindowsProfileRejectsSharedFiles(t *testing.T) {
	config, local := t.TempDir(), commentCache(t.TempDir())
	t.Setenv("APPDATA", config)
	t.Setenv("LOCALAPPDATA", string(local))
	original := filepath.Join(config, appName, "settings.json")
	const prefs = `{"version":1,"offline":true}`
	writeSettingsFixture(t, original, prefs)
	if err := local.save(fixtureSnapshot("sm9", 0, "default")); err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	if err := os.Mkdir(filepath.Join(dir, appName), 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.Link(original, filepath.Join(dir, appName, "settings.json")); err != nil {
		t.Fatal(err)
	}
	if _, err := newApplication().configureProfile([]string{profileOption, dir}); !errors.Is(err, errProfileSettings) {
		t.Fatalf("shared settings: %v", err)
	}
	checkSettingsFile(t, original, prefs)
	dir = t.TempDir()
	a := newApplication()
	if _, err := a.configureProfile([]string{profileOption, dir}); err != nil {
		t.Fatal(err)
	}
	if err := os.Link(cacheFile(local, "sm9"), cacheFile(commentCache(dir), "sm9")); err != nil {
		t.Fatal(err)
	}
	if _, err := a.cache.load("sm9"); !errors.Is(err, errInvalidCommentCache) {
		t.Fatalf("shared cache: %v", err)
	}
	if err := a.cache.save(fixtureSnapshot("sm9", 1, "trial"), &commentWrites{}); !errors.Is(err, errInvalidCommentCache) {
		t.Fatalf("updated shared cache: %v", err)
	}
	if got, err := local.load("sm9"); err != nil || len(got.rows) != 1 || got.rows[0].Body != "default" {
		t.Fatalf("changed default cache: %v", err)
	}
}

func TestWindowsProfileMovedWhileRunning(t *testing.T) {
	t.Setenv("APPDATA", t.TempDir())
	t.Setenv("LOCALAPPDATA", t.TempDir())
	parent := t.TempDir()
	dir := filepath.Join(parent, "試用 A")
	a := newApplication()
	if _, err := a.configureProfile([]string{profileOption, dir}); err != nil {
		t.Fatal(err)
	}
	if err := os.Rename(dir, filepath.Join(parent, "保管")); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(dir, 0700); err != nil {
		t.Fatal(err)
	}
	if err := a.settings.save(defaultSettings()); !errors.Is(err, errProfileDir) {
		t.Fatalf("saved settings after profile replacement: %v", err)
	}
	if _, err := a.cache.load("sm9"); !errors.Is(err, errProfileDir) {
		t.Fatalf("read a replacement profile: %v", err)
	}
	if err := a.cache.save(fixtureSnapshot("sm9", 1, "trial"), &commentWrites{}); !errors.Is(err, errProfileDir) {
		t.Fatalf("saved comments to replacement profile: %v", err)
	}
	if files, err := os.ReadDir(dir); err != nil || len(files) != 0 {
		t.Fatalf("wrote to a replacement profile: %v (%v)", files, err)
	}
}

func TestWindowsAlternateLoginProfileIdentity(t *testing.T) {
	t.Setenv("APPDATA", t.TempDir())
	t.Setenv("LOCALAPPDATA", t.TempDir())
	open := func(dir string) string {
		t.Helper()
		a := newApplication()
		if _, err := a.configureProfile([]string{profileOption, dir}); err != nil {
			t.Fatal(err)
		}
		return a.pastSession().Name()
	}
	dir := filepath.Join(t.TempDir(), "trial")
	first := open(dir)
	if first != open(dir) || first == newApplication().pastSession().Name() || first == open(t.TempDir()) {
		t.Fatal("alternate login must be stable and separate from other profiles")
	}
	if err := os.Rename(dir, dir+"-previous"); err != nil {
		t.Fatal(err)
	}
	if first == open(dir) {
		t.Fatal("new directory at the same path inherited the previous login")
	}
}

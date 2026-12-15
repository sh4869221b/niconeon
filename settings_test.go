package main

import (
	"errors"
	"io"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
	"testing/iotest"
)

func writeSettingsFixture(t *testing.T, path, body string) {
	t.Helper()
	if err := os.MkdirAll(filepath.Dir(path), 0700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, []byte(body), 0600); err != nil {
		t.Fatal(err)
	}
}

func checkSettingsFile(t *testing.T, path, want string) {
	t.Helper()
	got, err := os.ReadFile(path)
	if err != nil || string(got) != want {
		t.Fatalf("settings changed: got %d bytes, expected %d (%v)", len(got), len(want), err)
	}
	entries, err := os.ReadDir(filepath.Dir(path))
	if err != nil || len(entries) != 1 || entries[0].Name() != "settings.json" {
		t.Fatalf("unexpected settings files: %v (%v)", entries, err)
	}
}

func TestSettingsFirstRunAndReload(t *testing.T) {
	root := t.TempDir()
	path := filepath.Join(root, "NiconeonMyGo", "settings.json")
	for _, name := range []string{"Niconeon", "NiconicoDesktopMyGo"} {
		writeSettingsFixture(t, filepath.Join(root, name, "settings.json"), `{"version":1,"volumePercent":13}`)
	}
	store, values, err := openSettings(root)
	if err != nil || store.path != path || values.Version != 1 || values.VolumePercent != 50 || values.rate() != 1 || values.DanmakuHidden {
		t.Fatalf("first run: %+v, %+v, %v", store, values, err)
	}
	if _, err := os.Stat(filepath.Dir(path)); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("reading defaults created a directory")
	}
	for _, volume := range []int{0, 37, 100} {
		values.VolumePercent = volume
		if err := store.save(values); err != nil {
			t.Fatal(err)
		}
		_, reloaded, err := openSettings(root)
		if err != nil || !reflect.DeepEqual(reloaded, values) {
			t.Fatalf("reload: %+v, want %+v (%v)", reloaded, values, err)
		}
	}
	for _, name := range []string{"Niconeon", "NiconicoDesktopMyGo"} {
		checkSettingsFile(t, filepath.Join(root, name, "settings.json"), `{"version":1,"volumePercent":13}`)
	}
	const minimal = " { \"version\" : 1 }\r\n"
	writeSettingsFixture(t, path, minimal)
	_, values, err = openSettings(root)
	if err != nil || !reflect.DeepEqual(values, defaultSettings()) {
		t.Fatalf("missing optional settings: %+v, %v", values, err)
	}
	checkSettingsFile(t, path, minimal)
}

func TestSettingsRateRoundTrip(t *testing.T) {
	root := t.TempDir()
	path := filepath.Join(root, appName, "settings.json")
	writeSettingsFixture(t, path, `{"version":1,"volumePercent":37}`)
	store, values, err := openSettings(root)
	if err != nil || values.rate() != 1 || values.VolumePercent != 37 {
		t.Fatalf("preference missing: %+v, %v", values, err)
	}
	for _, rate := range []float64{0.5, 0.75, 1, 1.25, 1.5, 1.75, 2} {
		values.PlaybackRatePercent = int(rate * 100)
		if err := store.save(values); err != nil {
			t.Fatal(err)
		}
		_, got, err := openSettings(root)
		if err != nil || got.rate() != rate || got.VolumePercent != 37 {
			t.Fatalf("reload %g×: %+v, %v", rate, got, err)
		}
	}
	values.PlaybackRatePercent = 199
	if err := store.save(values); !errors.Is(err, errInvalidSettings) {
		t.Fatalf("invalid rate accepted: %v", err)
	}
}

func TestSettingsRefuseOverwriteAfterRecovery(t *testing.T) {
	for name, body := range map[string]string{
		"empty": "", "truncated": `{"version":1,`, "null": "null", "array": "[]",
		"missing version": `{"volumePercent":23}`, "old": `{"version":0}`,
		"future": `{"volumePercent":99,"version":2}`, "string": `{"version":"1"}`,
		"unknown field": `{"version":1,"other":2}`, "case": `{"Version":1}`,
		"duplicate": `{"version":3,"version":1}`, "trailing": `{"version":1}{}`,
		"null volume":     `{"version":1,"volumePercent":null}`,
		"negative":        `{"version":1,"volumePercent":-1}`,
		"excessive":       `{"version":1,"volumePercent":101}`,
		"oversized":       `{"version":1}` + strings.Repeat(" ", maxSettingsSize),
		"null rate":       `{"version":1,"playbackRatePercent":null}`,
		"zero rate":       `{"version":1,"playbackRatePercent":0}`,
		"negative rate":   `{"version":1,"playbackRatePercent":-100}`,
		"unknown rate":    `{"version":1,"playbackRatePercent":155}`,
		"excessive rate":  `{"version":1,"playbackRatePercent":250}`,
		"fractional rate": `{"version":1,"playbackRatePercent":150.1}`,
		"string rate":     `{"version":1,"playbackRatePercent":"150"}`,
		"duplicate rate":  `{"version":1,"playbackRatePercent":100,"playbackRatePercent":200}`,

		"null visibility":      `{"version":1,"danmakuHidden":null}`,
		"numeric visibility":   `{"version":1,"danmakuHidden":1}`,
		"string visibility":    `{"version":1,"danmakuHidden":"true"}`,
		"visibility case":      `{"version":1,"DanmakuHidden":true}`,
		"duplicate visibility": `{"version":1,"danmakuHidden":false,"danmakuHidden":true}`,

		"null density":      `{"version":1,"commentDensityHidden":null}`,
		"numeric density":   `{"version":1,"commentDensityHidden":1}`,
		"string density":    `{"version":1,"commentDensityHidden":"true"}`,
		"density case":      `{"version":1,"CommentDensityHidden":true}`,
		"duplicate density": `{"version":1,"commentDensityHidden":false,"commentDensityHidden":true}`,

		"null offline":      `{"version":1,"offline":null}`,
		"numeric offline":   `{"version":1,"offline":1}`,
		"string offline":    `{"version":1,"offline":"false"}`,
		"offline case":      `{"version":1,"Offline":true}`,
		"duplicate offline": `{"version":1,"offline":false,"offline":true}`,

		"null size":       `{"version":1,"danmakuFontSize":null}`,
		"zero size":       `{"version":1,"danmakuFontSize":0}`,
		"below range":     `{"version":1,"danmakuFontSize":11}`,
		"above range":     `{"version":1,"danmakuFontSize":73}`,
		"fractional size": `{"version":1,"danmakuFontSize":26.5}`,
		"string size":     `{"version":1,"danmakuFontSize":"26"}`,
		"size case":       `{"version":1,"DanmakuFontSize":26}`,
		"duplicate size":  `{"version":1,"danmakuFontSize":26,"danmakuFontSize":42}`,
	} {
		t.Run(name, func(t *testing.T) {
			root := t.TempDir()
			path := filepath.Join(root, appName, "settings.json")
			writeSettingsFixture(t, path, body)
			store, values, err := openSettings(root)
			if !errors.Is(err, errInvalidSettings) || !reflect.DeepEqual(values, defaultSettings()) {
				t.Fatalf("expected safe defaults and error, got %+v, %v", values, err)
			}
			if err := store.save(values); !errors.Is(err, os.ErrPermission) {
				t.Fatalf("save after recovery: %v", err)
			}
			checkSettingsFile(t, path, body)
		})
	}
}

func TestSettingsOffline(t *testing.T) {
	root := t.TempDir()
	path := filepath.Join(root, appName, "settings.json")
	const previous = `{"version":1,"volumePercent":37,"playbackRatePercent":115,"playbackRatePresetsPercent":[75,115,200],"danmakuHidden":true,"danmakuFontSize":39}`
	for _, body := range []string{previous, `{"offline":false,` + previous[1:]} {
		writeSettingsFixture(t, path, body)
		store, values, err := openSettings(root)
		if err != nil || values.Offline {
			t.Fatalf("expected previous settings to be online: %+v, %v", values, err)
		}
		checkSettingsFile(t, path, body)
		for _, offline := range []bool{true, false} {
			values.Offline = offline
			if err := store.save(values); err != nil {
				t.Fatal(err)
			}
			var got playerSettings
			store, got, err = openSettings(root)
			if err != nil || !reflect.DeepEqual(got, values) {
				t.Fatalf("reload: %+v, want %+v (%v)", got, values, err)
			}
		}
		checkSettingsFile(t, path, previous)
	}
}

func TestSettingsFontSize(t *testing.T) {
	root := t.TempDir()
	path := filepath.Join(root, appName, "settings.json")
	const legacy = `{"version":1,"volumePercent":37,"playbackRatePercent":115,"playbackRatePresetsPercent":[75,115,200],"danmakuHidden":true}`
	writeSettingsFixture(t, path, legacy)
	store, values, err := openSettings(root)
	if err != nil || values.DanmakuFontSize != 26 {
		t.Fatalf("legacy settings: %+v, %v", values, err)
	}
	for _, size := range []danmakuFontSize{12, 39, 72, 26} {
		values.DanmakuFontSize = size
		if err := store.save(values); err != nil {
			t.Fatal(err)
		}
		_, got, err := openSettings(root)
		if err != nil || !reflect.DeepEqual(got, values) {
			t.Fatalf("reload: %+v, want %+v (%v)", got, values, err)
		}
	}
	for _, size := range []danmakuFontSize{-1, 0, 11, 73} {
		values.DanmakuFontSize = size
		if err := store.save(values); !errors.Is(err, errInvalidSettings) {
			t.Fatalf("saved invalid font size %d: %v", size, err)
		}
	}
	checkSettingsFile(t, path, legacy)
}

func TestSettingsDanmakuVisibility(t *testing.T) {
	root := t.TempDir()
	path := filepath.Join(root, appName, "settings.json")
	const legacy = `{"version":1,"volumePercent":37,"playbackRatePercent":115,"playbackRatePresetsPercent":[75,115,200]}`
	for _, body := range []string{legacy, `{"danmakuHidden":false,` + legacy[1:]} {
		writeSettingsFixture(t, path, body)
		store, values, err := openSettings(root)
		if err != nil || values.DanmakuHidden || values.rate() != 1.15 || values.VolumePercent != 37 {
			t.Fatalf("visible by default: %+v, %v", values, err)
		}
		checkSettingsFile(t, path, body)
		for _, hidden := range []bool{true, false} {
			values.DanmakuHidden = hidden
			if err := store.save(values); err != nil {
				t.Fatal(err)
			}
			var got playerSettings
			store, got, err = openSettings(root)
			if err != nil || !reflect.DeepEqual(got, values) {
				t.Fatalf("reload: %+v, want %+v (%v)", got, values, err)
			}
		}
		checkSettingsFile(t, path, legacy)
	}
}

func TestSettingsCommentDensity(t *testing.T) {
	root := t.TempDir()
	path := filepath.Join(root, appName, "settings.json")
	const previous = `{"version":1,"volumePercent":37,"playbackRatePercent":200,"danmakuHidden":true,"offline":true}`
	for _, body := range []string{previous, `{"commentDensityHidden":false,` + previous[1:]} {
		writeSettingsFixture(t, path, body)
		store, values, err := openSettings(root)
		if err != nil || values.CommentDensityHidden || !values.DanmakuHidden || !values.Offline {
			t.Fatalf("expected density independent of hidden overlay: %+v (%v)", values, err)
		}
		for _, hidden := range []bool{true, false} {
			values.CommentDensityHidden = hidden
			if err := store.save(values); err != nil {
				t.Fatal(err)
			}
			_, got, err := openSettings(root)
			if err != nil || !reflect.DeepEqual(got, values) {
				t.Fatalf("reload: %+v, want %+v (%v)", got, values, err)
			}
		}
		checkSettingsFile(t, path, previous)
	}
}

func TestSettingsInterruptedOrStaleWrite(t *testing.T) {
	root := t.TempDir()
	first, values, err := openSettings(root)
	if err != nil {
		t.Fatal(err)
	}
	const original = `{"volumePercent":15, "version":1}`
	writeSettingsFixture(t, first.path, original)
	if err := first.save(values); err == nil {
		t.Fatal("a new file appeared after startup")
	}
	store, _, err := openSettings(root)
	if err != nil {
		t.Fatal(err)
	}
	partial := io.MultiReader(strings.NewReader(`{"version":`), iotest.ErrReader(io.ErrUnexpectedEOF))
	if err := store.replace(partial); !errors.Is(err, io.ErrUnexpectedEOF) {
		t.Fatalf("interrupted write: %v", err)
	}
	checkSettingsFile(t, store.path, original)
	invalid := defaultSettings()
	invalid.VolumePercent = 120
	if err := store.save(invalid); !errors.Is(err, errInvalidSettings) {
		t.Fatalf("invalid update: %v", err)
	}
	checkSettingsFile(t, store.path, original)
	const future = `{"version":42,"other":"keep me"}`
	writeSettingsFixture(t, store.path, future)
	if err := store.save(values); !errors.Is(err, errSettingsChanged) {
		t.Fatalf("stale update: %v", err)
	}
	checkSettingsFile(t, store.path, future)
}

func TestSettingsInvalidDirectory(t *testing.T) {
	root := t.TempDir()
	writeSettingsFixture(t, filepath.Join(root, appName), "blocked")
	for _, dir := range []string{"", "relative", root} {
		store, values, err := openSettings(dir)
		if err == nil || !reflect.DeepEqual(values, defaultSettings()) || store.save(values) == nil {
			t.Fatalf("invalid directory accepted: %q", dir)
		}
	}
}

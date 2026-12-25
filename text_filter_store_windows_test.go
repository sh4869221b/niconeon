//go:build windows && amd64

package main

import (
	"bytes"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func filterPath(base commentCache) string {
	return filepath.Join(string(base), appName, textFilterFile)
}

func TestWindowsTextFilterProfiles(t *testing.T) {
	config, local := t.TempDir(), commentCache(t.TempDir())
	trial := commentCache(filepath.Join(t.TempDir(), "試用 A"))
	t.Setenv("APPDATA", config)
	t.Setenv("LOCALAPPDATA", string(local))
	open := func(args ...string) *application {
		t.Helper()
		a := newApplication()
		if _, err := a.configureProfile(args); err != nil || a.filters.save == nil || a.filters.notice != "" {
			t.Fatalf("profile configuration failed: %v, %s", err, a.filters.notice)
		}
		return a
	}
	def, stale := open(), open()
	if _, err := os.Stat(filterPath(local)); !os.IsNotExist(err) {
		t.Fatal("first launch wrote a document")
	}
	if err := def.filters.save(testFilters(t, " 前後 ", "^字幕[0-9]+$")); err != nil {
		t.Fatal(err)
	}
	before := readPosterFixture(t, filterPath(local))
	if stale.filters.save(nil) == nil {
		t.Fatal("stale first run replaced a newly created document")
	}
	again := open()
	if len(again.filters.rules) != 2 || again.filters.rules[0].String() != " 前後 " ||
		!again.filters.rules[1].MatchString("字幕23") {
		t.Fatal("restart lost expressions, order or significant whitespace")
	}
	separate := open(profileOption, string(trial))
	if len(separate.filters.rules) != 0 || separate.filters.save(testFilters(t, "別の式")) != nil ||
		!bytes.Equal(readPosterFixture(t, filterPath(local)), before) {
		t.Fatal("trial shared default filters")
	}
	if err := again.filters.save(nil); err != nil || len(open().filters.rules) != 0 || def.filters.save(nil) == nil {
		t.Fatal("removal did not persist or stale writer succeeded")
	}
	if err := os.Link(filterPath(local), filepath.Join(t.TempDir(), "alias")); err != nil {
		t.Fatal(err)
	}
	shared := newApplication()
	shared.loadTextFilters(string(local))
	if shared.filters.save != nil || shared.filters.notice == "" || again.filters.save(testFilters(t, "更新")) == nil {
		t.Fatal("accepted a shared settings file")
	}
	if err := os.Rename(string(trial), string(trial)+"-moved"); err != nil {
		t.Fatal(err)
	}
	if err := os.Mkdir(string(trial), 0700); err != nil {
		t.Fatal(err)
	}
	if separate.filters.save(nil) == nil {
		t.Fatal("a moved profile redirected a write")
	}
}

func TestWindowsTextFilterInvalidDocument(t *testing.T) {
	base := commentCache(t.TempDir())
	path := filterPath(base)
	for _, raw := range []string{
		"", "{", `{"version":2,"patterns":[]}`, `{"version":1,"patterns":null}`,
		`{"version":1,"patterns":["abc","["]}`, `{"version":1,"patterns":["x","x"]}`,
		`{"version":1,"patterns":[],"unknown":true}`, `{"version":1,"patterns":[],"patterns":[]}`,
		`{"version":1,"patterns":["` + strings.Repeat("長", maxPatternRunes+1) + `"]}`,
		`{"version":1,"patterns":[` + strings.Repeat(`"a",`, maxTextFilters) + `"b"]}`,
		strings.Repeat("x", maxFilterFileSize+1),
	} {
		writeSettingsFixture(t, path, raw)
		a := newApplication()
		a.configureProfileStores(string(base), func() bool { return true })
		if a.filters.save != nil || len(a.filters.rules) != 0 || !strings.HasPrefix(a.filters.notice, filterLoadNotice) ||
			a.posters.save == nil || a.cache.load == nil || string(readPosterFixture(t, path)) != raw {
			t.Fatal("invalid document was partially applied, overwritten, or disabled another store")
		}
	}
}

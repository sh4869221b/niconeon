//go:build windows && amd64 && mygo_danmaku_render

package main

import (
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"reflect"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
)

func TestWindowsSettingsWriteFailure(t *testing.T) {
	path := isolatedSettingsPath(t)
	const original = `{"version":1, "volumePercent":37}`
	writeSettingsFixture(t, path, original)
	a := newApplication()
	mygo.RunOnMain(func() {
		a.loadSettings()
		a.start([]string{"--demo", filepath.Join("testdata", "silent.mp4")})
	})
	defer a.win.Close()

	// Wait for actual Media Foundation progress, including after the
	// asynchronous save result has been delivered on the window thread.
	var player *playback
	wait := func(after time.Duration, notice string) time.Duration {
		t.Helper()
		for until := time.Now().Add(10 * time.Second); time.Now().Before(until); {
			var pos time.Duration
			var ok bool
			mygo.RunOnMain(func() {
				p := a.current
				if p == nil || p.stream == nil || a.settings.writing != nil || a.settings.notice != notice {
					return
				}
				if player == nil {
					player = p
				}
				pos, ok = p.stream.ConfirmedPosition()
				ok = ok && p == player && p.stream.Playing() && p.stream.Volume() == 0.37 &&
					len(p.danmaku.Active) > 0 && p.danmaku.Last > after.Milliseconds()
			})
			if ok && pos > after+150*time.Millisecond {
				return pos
			}
			time.Sleep(10 * time.Millisecond)
		}
		t.Fatalf("no playback progress after %v with notice %q", after, notice)
		return 0
	}
	before := wait(0, "")
	fail := func(stage string) {
		t.Helper()
		mygo.RunOnMain(func() { a.saveSettings(defaultSettings()) })
		after := wait(before, settingsSaveNotice)
		checkSettingsFile(t, path, original)
		t.Logf("%s: %v -> %v, original retained, %s", stage, before, after, settingsSaveNotice)
		before = after
	}
	// Deny CreateFiles on this disposable directory only. No inheritance
	// flags: the existing file remains readable and can be checked verbatim.
	dir := filepath.Dir(path)
	if err := exec.Command("icacls.exe", dir, "/deny", "*S-1-1-0:(WD)").Run(); err != nil {
		t.Fatal(err)
	}
	func() {
		defer func() {
			if err := exec.Command("icacls.exe", dir, "/remove:d", "*S-1-1-0").Run(); err != nil {
				t.Error(err)
			}
		}()
		if f, err := os.CreateTemp(dir, "probe"); err == nil {
			f.Close()
			t.Fatal("expected creation to be denied")
		} else if !errors.Is(err, os.ErrPermission) {
			t.Fatal(err)
		}
		fail("write denied")
	}()
	// Go's Windows reader permits another reader, but not replacement.
	lock, err := os.Open(path)
	if err != nil {
		t.Fatal(err)
	}
	func() {
		defer lock.Close()
		fail("replacement denied")
	}()
	mygo.RunOnMain(func() { a.saveSettings(defaultSettings()) })
	after := wait(before, "")
	_, reloaded, err := openSettings(filepath.Dir(dir))
	if err != nil || !reflect.DeepEqual(reloaded, defaultSettings()) {
		t.Fatalf("retry after unlocking: %+v, %v", reloaded, err)
	}
	t.Logf("saved after unlocking: %v -> %v, active volume unchanged", before, after)
}

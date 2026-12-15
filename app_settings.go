package main

import (
	"errors"
	"os"
	"time"
)

const (
	settingsLoadNotice = "設定を読み込めません。既定値を使い、設定ファイルは上書きしません。"
	settingsSaveNotice = "設定を保存できませんでした。元の設定は変更していません。"
)

var errSettingsTimeout = errors.New("settings save still pending")

type appSettings struct {
	values  playerSettings // Session volume and mute changes stay on the player.
	notice  string
	writing *playerSettings
	save    func(playerSettings) error
	queue   chan *playerSettings
	done    chan error
}

func (s playerSettings) volume() float64 {
	return float64(s.VolumePercent) / 100
}

// Only the executable resolves a user directory. Constructing a player
// for a test or opening a different video has no settings I/O.
func (a *application) loadSettings() {
	dir, err := os.UserConfigDir()
	if err != nil {
		a.settings.notice = settingsLoadNotice
		return
	}
	store, values, err := openSettings(dir)
	if err != nil {
		a.settings.notice = settingsLoadNotice
		return
	}
	a.applySettings(store.save, values)
}

func (a *application) applySettings(save func(playerSettings) error, values playerSettings) {
	a.settings.save = save
	a.settings.values = values
	a.volume = values.volume()
}

// The UI thread is the only sender. Replace any waiting write with the
// latest snapshot, without blocking on file I/O or an earlier UI update.
func (a *application) saveSettings(values playerSettings) {
	s := &a.settings
	// A change can come from either window, also during recovery when
	// preferences apply only to this session. Redraw even a paused movie.
	if a.win != nil && !a.closed {
		a.win.Invalidate()
		a.invalidateSettingsWindow()
	}
	if a.closed || s.save == nil {
		return
	}
	if s.queue == nil {
		s.queue = make(chan *playerSettings, 1)
		s.done = make(chan error, 1)
		go a.writeSettings(a.post)
	}
	s.writing = &values
	select {
	case <-s.queue:
	default:
	}
	s.queue <- &values
}

// Closing the queue drains the last selection even if Window.Update no
// longer runs. Only the newest result may change the visible notice.
func (a *application) writeSettings(post func(func())) {
	s := &a.settings
	var lastErr error
	for values := range s.queue {
		err := s.save(*values)
		lastErr = err
		post(func() {
			if a.closed || s.writing != values {
				return
			}
			s.writing = nil
			s.notice = ""
			if err != nil {
				s.notice = settingsSaveNotice
			}
			a.invalidateSettingsWindow()
		})
	}
	s.done <- lastErr
}

// Called once after the window and the event loop have closed. An I/O
// timeout leaves the outcome unknown, unlike a reported write failure.
func (s *appSettings) waitForSave(timeout time.Duration) error {
	return waitForSave(s.done, timeout)
}

func waitForSave(done <-chan error, timeout time.Duration) error {
	if done == nil {
		return nil
	}
	select {
	case err := <-done:
		return err
	case <-time.After(timeout):
		return errSettingsTimeout
	}
}

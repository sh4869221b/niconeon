package main

import "os"

const (
	settingsLoadNotice = "設定を読み込めません。既定値を使い、設定ファイルは上書きしません。"
	settingsSaveNotice = "設定を保存できませんでした。元の設定は変更していません。"
)

type appSettings struct {
	store   settingsStore
	notice  string
	writing bool
	pending *playerSettings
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
	a.settings.store = store
	a.volume = values.volume()
}

// Explicit changes only. Do not save on load, video switch or shutdown.
// Serialize writes off the UI thread and keep only the latest pending value.
func (a *application) saveSettings(values playerSettings) {
	s := &a.settings
	if a.closed || s.store.path == "" {
		return
	}
	if s.writing {
		s.pending = &values
		return
	}
	s.writing = true
	post := a.post
	go func() {
		err := s.store.save(values)
		post(func() {
			if a.closed {
				return
			}
			s.writing = false
			s.notice = ""
			if err != nil {
				s.notice = settingsSaveNotice
			}
			if next := s.pending; next != nil {
				s.pending = nil
				a.saveSettings(*next)
			}
		})
	}()
}

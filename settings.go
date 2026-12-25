package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"io"
	"os"
	"path/filepath"
	"slices"

	"github.com/sh4869221b/niconeon-mygo/internal/profilefs"
	"github.com/sh4869221b/niconico-mygo-shared/bounded"
)

const (
	settingsVersion = 1
	maxSettingsSize = 64 << 10
)

type playerSettings struct {
	Version              int             `json:"version"`
	VolumePercent        int             `json:"volumePercent"`
	PlaybackRatePercent  int             `json:"playbackRatePercent"`
	RatePresets          []int           `json:"playbackRatePresetsPercent,omitempty"`
	DanmakuHidden        bool            `json:"danmakuHidden,omitempty"`
	CommentDensityHidden bool            `json:"commentDensityHidden,omitempty"`
	DanmakuFPS           int             `json:"danmakuFPS,omitempty"`
	DanmakuFontSize      danmakuFontSize `json:"danmakuFontSize,omitempty"`
	ClosePanelOnStart    bool            `json:"closePanelOnStart,omitempty"`
	OpenPanelOnEnd       bool            `json:"openPanelOnEnd,omitempty"`
	AutoFullScreen       bool            `json:"autoFullScreen,omitempty"`
	PastCommentGoal      int             `json:"pastCommentGoal,omitempty"`
	RestorePastLogin     bool            `json:"restorePastLogin,omitempty"`
	ClearPastLogin       bool            `json:"clearPastLogin,omitempty"`
	Offline              bool            `json:"offline,omitempty"`
}

func defaultSettings() playerSettings {
	return playerSettings{
		Version: settingsVersion, VolumePercent: 50, PlaybackRatePercent: 100,
		RatePresets: defaultRatePresets(), DanmakuFontSize: defaultDanmakuFontSize,
	}
}

func (s playerSettings) rate() float64 {
	return float64(s.PlaybackRatePercent) / 100
}

func (s playerSettings) valid() bool {
	for i, percent := range s.RatePresets {
		if !validRate(percent) || i > 0 && percent <= s.RatePresets[i-1] {
			return false
		}
	}
	return validPastGoal(s.PastCommentGoal) && !(s.AutoFullScreen && (s.ClosePanelOnStart || s.OpenPanelOnEnd)) &&
		s.Version == settingsVersion && s.VolumePercent >= 0 && s.VolumePercent <= 100 &&
		slices.Contains(s.RatePresets, s.PlaybackRatePercent) && s.DanmakuFontSize.valid() && slices.Contains(danmakuRates, s.DanmakuFPS)
}

var (
	errInvalidSettings = errors.New("invalid or unsupported settings")
	errSettingsChanged = errors.New("settings changed since load")
)

// The zero store cannot save. Only a missing file or a fully understood
// document grants permission to write, never recovery with defaults.
type settingsStore struct {
	path     string
	original []byte
}

func openSettings(configDir string) (settingsStore, playerSettings, error) {
	if !filepath.IsAbs(configDir) {
		return settingsStore{}, defaultSettings(), os.ErrInvalid
	}
	path := filepath.Join(configDir, appName, "settings.json")
	data, err := readSettingsFile(path)
	if err != nil {
		return settingsStore{}, defaultSettings(), err
	}
	values := defaultSettings()
	if data != nil {
		values, err = decodeSettings(data)
		if err != nil {
			return settingsStore{}, defaultSettings(), err
		}
	}
	return settingsStore{path: path, original: data}, values, nil
}

// A nil slice denotes absence only. An empty, unreadable or redirected
// file must not be treated as a first run.
func readSettingsFile(path string) ([]byte, error) {
	dir, err := os.Lstat(filepath.Dir(path))
	if errors.Is(err, os.ErrNotExist) {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	if !dir.IsDir() {
		return nil, os.ErrInvalid
	}
	root, err := os.OpenRoot(filepath.Dir(path))
	if err != nil {
		return nil, err
	}
	defer root.Close()
	return readSettingsAt(root, filepath.Base(path))
}

func readSettingsAt(root *os.Root, name string) ([]byte, error) {
	info, err := root.Lstat(name)
	if errors.Is(err, os.ErrNotExist) {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	if !info.Mode().IsRegular() || info.Size() > maxSettingsSize {
		return nil, errInvalidSettings
	}
	f, err := root.Open(name)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	data, err := bounded.Read(f, info.Size(), maxSettingsSize)
	if err != nil {
		return nil, err
	}
	if len(data) == 0 || len(data) > maxSettingsSize {
		return nil, errInvalidSettings
	}
	return data, nil
}

// Reject duplicate and unknown keys, including case variants. A permissive
// decode followed by a save could silently discard a newer app's data.
func decodeSettings(data []byte) (playerSettings, error) {
	var s playerSettings
	if !json.Valid(data) {
		return s, errInvalidSettings
	}
	d := json.NewDecoder(bytes.NewReader(data))
	if first, _ := d.Token(); first != json.Delim('{') {
		return s, errInvalidSettings
	}
	s = defaultSettings()
	var haveVersion, haveVolume, haveRate, haveFontSize, haveGoal, haveFPS bool
	var presets []int
	flags := map[string]*bool{
		"restorePastLogin": &s.RestorePastLogin, "clearPastLogin": &s.ClearPastLogin,
		"offline": &s.Offline, "danmakuHidden": &s.DanmakuHidden, "commentDensityHidden": &s.CommentDensityHidden,
		"closePanelOnStart": &s.ClosePanelOnStart, "openPanelOnEnd": &s.OpenPanelOnEnd, "autoFullScreen": &s.AutoFullScreen,
	}
	for d.More() {
		key, _ := d.Token()
		if dst := flags[key.(string)]; dst != nil {
			var value *bool
			if d.Decode(&value) != nil || value == nil {
				return s, errInvalidSettings
			}
			*dst = *value
			delete(flags, key.(string))
			continue
		}
		if key == "playbackRatePresetsPercent" {
			if presets != nil || d.Decode(&presets) != nil || len(presets) == 0 {
				return s, errInvalidSettings
			}
			slices.Sort(presets)
			continue
		}
		var n *int // JSON null is not a valid setting.
		if d.Decode(&n) != nil || n == nil {
			return s, errInvalidSettings
		}
		switch {
		case key == "version" && !haveVersion:
			s.Version, haveVersion = *n, true
		case key == "volumePercent" && !haveVolume:
			s.VolumePercent, haveVolume = *n, true
		case key == "playbackRatePercent" && !haveRate:
			s.PlaybackRatePercent, haveRate = *n, true
		case key == "pastCommentGoal" && !haveGoal:
			s.PastCommentGoal, haveGoal = *n, true
		case key == "danmakuFPS" && !haveFPS:
			s.DanmakuFPS, haveFPS = *n, true
		case key == "danmakuFontSize" && !haveFontSize:
			s.DanmakuFontSize, haveFontSize = danmakuFontSize(*n), true
		default:
			return s, errInvalidSettings
		}
	}
	if presets != nil {
		if haveRate {
			s.RatePresets = presets // An explicit preference must be in the list.
		} else {
			s = s.withPresets(presets)
		}
	}
	if !haveVersion || !s.valid() {
		return s, errInvalidSettings
	}
	return s, nil
}

func (s *settingsStore) save(values playerSettings) error {
	if s.path == "" {
		return os.ErrPermission
	}
	if !values.valid() {
		return errInvalidSettings
	}
	// Keep the previous v1 document shape for default preferences.
	if slices.Equal(values.RatePresets, defaultRatePresets()) {
		values.RatePresets = nil
	}
	if values.DanmakuFontSize == defaultDanmakuFontSize {
		values.DanmakuFontSize = 0
	}
	data, err := json.Marshal(values)
	if err != nil {
		return err
	}
	dir := filepath.Dir(s.path)
	if err := os.MkdirAll(dir, 0700); err != nil {
		return err
	}
	if info, err := os.Lstat(dir); err != nil || !info.IsDir() {
		return os.ErrInvalid
	}
	if err := s.replace(bytes.NewReader(data)); err != nil {
		return err
	}
	s.original = data
	return nil
}

func (s *settingsStore) replace(src io.Reader) error {
	// Settings may use the system config directory, which is separate
	// from the cache base. Compare and publish through the same handle.
	root, err := os.OpenRoot(filepath.Dir(s.path))
	if err != nil {
		return err
	}
	defer root.Close()
	tmp, err := profilefs.StageReader(root, src)
	if err != nil {
		return err
	}
	defer root.Remove(tmp)
	name := filepath.Base(s.path)
	if s.original != nil {
		current, err := readSettingsAt(root, name)
		if err != nil {
			return err
		}
		if !bytes.Equal(current, s.original) {
			return errSettingsChanged
		}
	}
	return profilefs.Publish(root, tmp, name, s.original == nil)
}

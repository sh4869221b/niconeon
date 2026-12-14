package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"io"
	"os"
	"path/filepath"
	"slices"
)

const (
	settingsVersion = 1
	maxSettingsSize = 64 << 10
)

type playerSettings struct {
	Version             int `json:"version"`
	VolumePercent       int `json:"volumePercent"`
	PlaybackRatePercent int `json:"playbackRatePercent"`
}

func defaultSettings() playerSettings {
	return playerSettings{Version: settingsVersion, VolumePercent: 50, PlaybackRatePercent: 100}
}

func (s playerSettings) rate() float64 {
	return float64(s.PlaybackRatePercent) / 100
}

func (s playerSettings) valid() bool {
	return s.Version == settingsVersion && s.VolumePercent >= 0 && s.VolumePercent <= 100 &&
		slices.Contains(rates, s.rate())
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
	info, err := os.Lstat(path)
	if errors.Is(err, os.ErrNotExist) {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	if !info.Mode().IsRegular() || info.Size() > maxSettingsSize {
		return nil, errInvalidSettings
	}
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	data, err := readBounded(f, info.Size(), maxSettingsSize)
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
	var haveVersion, haveVolume, haveRate bool
	for d.More() {
		key, _ := d.Token()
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
		default:
			return s, errInvalidSettings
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
	temp, err := os.CreateTemp(filepath.Dir(s.path), ".settings-*.tmp")
	if err != nil {
		return err
	}
	defer os.Remove(temp.Name())
	_, err = io.Copy(temp, src)
	if err == nil {
		err = temp.Sync()
	}
	if closeErr := temp.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return err
	}
	if s.original == nil {
		// Creating a link will fail rather than replace a file that
		// appeared after the first run began.
		return os.Link(temp.Name(), s.path)
	}
	current, err := readSettingsFile(s.path)
	if err != nil {
		return err
	}
	if !bytes.Equal(current, s.original) {
		return errSettingsChanged
	}
	// Same-directory rename. Never remove or truncate the original on error.
	return os.Rename(temp.Name(), s.path)
}

package main

import (
	"errors"
	"os"
	"path/filepath"
	"reflect"
	"slices"
	"testing"
)

func TestAddRate(t *testing.T) {
	start := defaultSettings()
	factory := []int{50, 75, 100, 125, 150, 175, 200}
	for _, raw := range []string{"", " ", ".", "-1", "+1.4", "1x", "1.3×", "1,3", "1.234", "1.999", "1e0", "NaN", "Inf", "0", "0.49", "2.01", "1000"} {
		if got, err := start.addRate(raw); err != errInvalidRate || !reflect.DeepEqual(got, start) {
			t.Errorf("%q: got %+v, %v", raw, got, err)
		}
	}
	for _, raw := range []string{" .5 ", "0.50", "1", "1.00", "1.5", "2.0"} {
		if got, err := start.addRate(raw); err != errDuplicateRate || !reflect.DeepEqual(got, start) {
			t.Errorf("%q: got %+v, %v", raw, got, err)
		}
	}
	for raw, percent := range map[string]int{
		"0.51": 51, " .57 ": 57, "0.99": 99, "1.01": 101, "1.15": 115, "1.16": 116, "1.99": 199,
	} {
		got, err := start.addRate(raw)
		if err != nil || got.PlaybackRatePercent != percent || len(got.RatePresets) != len(factory)+1 || !got.valid() {
			t.Errorf("%d%%: got %+v, %v", percent, got, err)
		}
	}
	if !slices.Equal(start.RatePresets, factory) {
		t.Fatal("add changed the original list")
	}
}

func TestRemoveRateFallback(t *testing.T) {
	for _, tc := range []struct {
		rates        []int
		remove, want int
	}{
		{[]int{50, 100, 150, 200}, 200, 100},
		{[]int{75, 125, 200}, 200, 75},
		{[]int{50, 115, 200}, 200, 115},
		{[]int{130, 200}, 130, 200},
		{[]int{50, 200}, 200, 50},
	} {
		start := defaultSettings()
		start.RatePresets, start.PlaybackRatePercent = slices.Clone(tc.rates), tc.remove
		got, err := start.removeRate(tc.remove)
		if err != nil || !got.valid() || got.PlaybackRatePercent != tc.want || slices.Contains(got.RatePresets, tc.remove) ||
			len(got.RatePresets) != len(tc.rates)-1 || !slices.Equal(start.RatePresets, tc.rates) {
			t.Errorf("delete %d from %v: got %+v, %v", tc.remove, tc.rates, got, err)
		}
	}
	only := defaultSettings().withPresets([]int{115})
	if got, err := only.removeRate(115); err != errLastRate || !reflect.DeepEqual(got, only) {
		t.Fatalf("last entry removed: %+v, %v", got, err)
	}
	if got := only.withPresets(defaultRatePresets()); !reflect.DeepEqual(got, defaultSettings()) {
		t.Fatalf("reset custom speed: %+v", got)
	}
	two := defaultSettings().withPresets([]int{200})
	if got := two.withPresets(defaultRatePresets()); got.rate() != 2 {
		t.Fatalf("lost 2× on reset: %+v", got)
	}
}

func TestRatePresetSettings(t *testing.T) {
	root := t.TempDir()
	path := filepath.Join(root, appName, "settings.json")
	const unsorted = `{"version":1,"volumePercent":37,"playbackRatePresetsPercent":[200,115,75]}`
	writeSettingsFixture(t, path, unsorted)
	store, s, err := openSettings(root)
	if err != nil || s.rate() != 1.15 || !slices.Equal(s.RatePresets, []int{75, 115, 200}) {
		t.Fatalf("missing selection: %+v, %v", s, err)
	}
	checkSettingsFile(t, path, unsorted)
	reload := func(want playerSettings, err error) {
		t.Helper()
		if err != nil {
			t.Fatal(err)
		}
		if err := store.save(want); err != nil {
			t.Fatal(err)
		}
		var got playerSettings
		store, got, err = openSettings(root)
		if err != nil || !reflect.DeepEqual(got, want) || got.VolumePercent != 37 {
			t.Fatalf("reload: got %+v, want %+v (%v)", got, want, err)
		}
		s = got
	}
	reload(s.addRate("1.16"))
	reload(s.removeRate(115))
	reload(s.removeRate(116))
	reload(s.withPresets(defaultRatePresets()), nil)
	checkSettingsFile(t, path, `{"version":1,"volumePercent":37,"playbackRatePercent":75}`)
}

func TestInvalidRatePresetsProtectSettings(t *testing.T) {
	for _, raw := range []string{
		"null", "[]", "[null,100]", "[100,null,200]", "[100,75,100]", "[0,100]", "[-100,100]",
		"[49,100]", "[100,201]", "[100,150.5]", "[100,1e2]", `[100,"150"]`, "100",
		`[100],"playbackRatePresetsPercent":[100]`, `[100],"playbackRatePercent":115`,
	} {
		root := t.TempDir()
		path := filepath.Join(root, appName, "settings.json")
		body := `{"version":1,"playbackRatePresetsPercent":` + raw + "}"
		writeSettingsFixture(t, path, body)
		store, s, err := openSettings(root)
		if !errors.Is(err, errInvalidSettings) || !reflect.DeepEqual(s, defaultSettings()) || !errors.Is(store.save(s), os.ErrPermission) {
			t.Errorf("accepted %s: %+v, %v", raw, s, err)
		}
		checkSettingsFile(t, path, body)
	}
}

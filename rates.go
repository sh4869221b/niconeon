package main

import (
	"errors"
	"math"
	"regexp"
	"slices"
	"strconv"
	"strings"
)

// Keep the player's 0.5×–2× range. Use integer percentages for identity,
// so e.g. 1.15× never becomes 114% on the way back from a float.
func defaultRatePresets() []int {
	return []int{50, 75, 100, 125, 150, 175, 200}
}

func validRate(percent int) bool { return percent >= 50 && percent <= 200 }

var (
	rateInput        = regexp.MustCompile(`^([0-2]|[0-2]?\.[0-9]{1,2})$`)
	errInvalidRate   = errors.New("0.5～2 の数値を小数第2位までで入力してください。")
	errDuplicateRate = errors.New("この速度はすでにあります。")
	errLastRate      = errors.New("最後の1件は削除できません。")
)

// Edits never mutate the backing array. An earlier snapshot may still be
// in the settings writer, or the player may refuse the new selection.
func (s playerSettings) addRate(raw string) (playerSettings, error) {
	raw = strings.TrimSpace(raw)
	if !rateInput.MatchString(raw) {
		return s, errInvalidRate
	}
	rate, _ := strconv.ParseFloat(raw, 64)
	percent := int(math.Round(rate * 100))
	if !validRate(percent) {
		return s, errInvalidRate
	}
	i, found := slices.BinarySearch(s.RatePresets, percent)
	if found {
		return s, errDuplicateRate
	}
	s.RatePresets = slices.Insert(slices.Clone(s.RatePresets), i, percent)
	s.PlaybackRatePercent = percent
	return s, nil
}

func (s playerSettings) removeRate(percent int) (playerSettings, error) {
	i, found := slices.BinarySearch(s.RatePresets, percent)
	if !found {
		return s, errInvalidRate
	}
	if len(s.RatePresets) == 1 {
		return s, errLastRate
	}
	return s.withPresets(slices.Delete(slices.Clone(s.RatePresets), i, i+1)), nil
}

// Given a sorted, nonempty set, keep the preference when possible.
// Otherwise choose the speed closest to normal, preferring slower ties.
func (s playerSettings) withPresets(presets []int) playerSettings {
	s.RatePresets = presets
	if !slices.Contains(presets, s.PlaybackRatePercent) {
		best := presets[0]
		for _, percent := range presets[1:] {
			if math.Abs(float64(percent-100)) < math.Abs(float64(best-100)) {
				best = percent
			}
		}
		s.PlaybackRatePercent = best
	}
	return s
}

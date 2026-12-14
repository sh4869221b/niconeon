package main

import (
	"context"
	"fmt"
	"slices"
	"strings"
	"testing"
)

func testFilters(t testing.TB, patterns ...string) textFilters {
	t.Helper()
	var rules textFilters
	for _, pattern := range patterns {
		next, reason := rules.change(0, pattern, false)
		if reason != "" {
			t.Fatalf("%q: %s", pattern, reason)
		}
		rules = next
	}
	return rules
}

func TestTextFilterValidationAndReuse(t *testing.T) {
	original := testFilters(t, "^予告[0-9]+$", " 前後 ", "(?i)spoiler")
	for _, s := range []string{"", "　", "[", "(", ")", "(?=a)", "a**", "[z-a]", "\\1", "x\n", "x\x00", "\xff",
		" 前後 ", strings.Repeat("あ", maxPatternRunes+1)} {
		if rules, reason := original.change(1, s, false); reason == "" || rules != nil {
			t.Fatalf("accepted %q", s)
		}
	}
	next, reason := original.change(1, strings.Repeat("あ", maxPatternRunes), false)
	if reason != "" || original[0].String() != "^予告[0-9]+$" || next[0] == original[0] ||
		next[1] != original[1] || next[1].String() != " 前後 " || next[2] != original[2] {
		t.Fatal("editing mutated the active rules, trimmed whitespace or recompiled unchanged expressions")
	}
	removed, reason := next.change(2, "", true)
	if reason != "" || !slices.Equal(removed, textFilters{next[0], next[2]}) || next[1] != original[1] {
		t.Fatal("removal changed other expressions")
	}
	for len(next) < maxTextFilters {
		next, reason = next.change(0, fmt.Sprint(len(next)), false)
		if reason != "" {
			t.Fatal(reason)
		}
	}
	if _, reason := next.change(0, "overflow", false); reason == "" {
		t.Fatal("exceeded rule limit")
	}
	if _, reason := next.change(maxTextFilters, "編集", false); reason != "" {
		t.Fatal("cannot edit at limit")
	}
}

func TestTextFilterUsesFullBodyAndOriginalRow(t *testing.T) {
	rows := []timedComment{
		{Body: strings.Repeat("あ", 300) + "末尾", Commands: []string{"ue"}},
		{Body: "残す", VposMs: 100, Commands: []string{"yellow"}},
		{Body: "行1\n行2", VposMs: 200},
		{Body: "残す", VposMs: 300},
	}
	bodies := []string{rows[0].Body, rows[1].Body, rows[2].Body, rows[3].Body}
	cues := makeDanmakuCues(rows)
	if cues[3].row != 0 || strings.Contains(cues[3].body, "末尾") {
		t.Fatal("fixture must have reordered cues with a truncated fixed caption")
	}
	rules := testFilters(t, "末尾$", "(?m)^行2$", "yellow")
	got := rules.filter(t.Context(), cues, bodies)
	if !slices.Equal(got, []danmakuCue{cues[0], cues[2]}) || !slices.Equal(cues, makeDanmakuCues(rows)) {
		t.Fatal("matched style metadata, lost duplicates or ignored text outside the first line or overlay")
	}
	ctx, cancel := context.WithCancel(t.Context())
	cancel()
	if rules.filter(ctx, cues, bodies) != nil {
		t.Fatal("canceled match returned a partial result")
	}
}

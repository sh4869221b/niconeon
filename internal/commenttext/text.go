// Package commenttext formats video comments for the reading list and danmaku overlay.
package commenttext

import (
	"strings"
	"unicode"
	"unicode/utf8"
)

// List marks truncated comments so the reading list can distinguish them from complete text.
func List(body string) string { return format(body, 4096, 64, true) }

const overlayRunes, overlayLines = 240, 12

// Overlay preserves comment-art spacing within the smaller drawing limits.
func Overlay(body string) string { return format(body, overlayRunes, overlayLines, false) }

// OverlayForList applies the drawing limits to text already returned by List.
// List handled controls and blank rows. For short strings the byte length is
// also an upper bound on the rune count.
func OverlayForList(body string) string {
	if len(body) <= overlayRunes && strings.Count(body, "\n") < overlayLines {
		return body
	}
	return Overlay(body)
}

func format(body string, maxRunes, maxLines int, markTruncated bool) string {
	// Keep the common case allocation-free, including long Japanese text
	// that exceeds the byte limit but fits within the rune limit.
	lines, runes := 1, 0
	for i, r := range body {
		if r == '\n' {
			lines++
		} else if r == utf8.RuneError || r <= 0x9f && unicode.IsControl(r) {
			return rewrite(body, maxRunes, maxLines, markTruncated)
		}
		if runes == maxRunes || lines > maxLines {
			if markTruncated {
				return strings.TrimRight(body[:i], "\n") + "…"
			}
			if strings.TrimSpace(body[:i]) == "" {
				return ""
			}
			// Do not pin the discarded tail.
			return strings.Clone(body[:i])
		}
		runes++
	}
	if strings.TrimSpace(body) == "" {
		return ""
	}
	return body
}

func rewrite(body string, maxRunes, maxLines int, markTruncated bool) string {
	body = strings.ReplaceAll(strings.ReplaceAll(body, "\r\n", "\n"), "\r", "\n")
	var text strings.Builder
	lines, runes := 1, 0
	for _, r := range body {
		if r == '\t' {
			r = '　'
		}
		if runes == maxRunes || r == '\n' && lines == maxLines {
			if !markTruncated {
				break
			}
			// Discarded controls alone do not truncate the reading list.
			if r == '\n' || !unicode.IsControl(r) {
				return strings.TrimRight(text.String(), "\n") + "…"
			}
			continue
		}
		if r == '\n' {
			lines++
		} else if unicode.IsControl(r) {
			continue
		}
		if runes == 0 {
			text.Grow(min(len(body), maxRunes))
		}
		text.WriteRune(r)
		runes++
	}
	if strings.TrimSpace(text.String()) == "" {
		return ""
	}
	return text.String()
}

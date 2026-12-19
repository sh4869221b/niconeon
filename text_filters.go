package main

import (
	"context"
	"fmt"
	"regexp"
	"regexp/syntax"
	"slices"
	"strings"
	"unicode"
	"unicode/utf8"
)

const (
	maxTextFilters  = 32
	maxPatternRunes = 128
)

// Published lists and their expressions are immutable. The original spelling
// is available via Regexp.String, including significant spaces and escapes.
type textFilters []*regexp.Regexp

// Number zero adds a rule. The other numbers are the 1-based list positions.
// Compile only the changed pattern, never a second time on save or on a frame.
func (rules textFilters) change(number int, pattern string, remove bool) (textFilters, string) {
	if number < 0 || number > len(rules) || remove && number == 0 {
		return nil, "変更する式を選んでください。"
	}
	if remove {
		return slices.Delete(slices.Clone(rules), number-1, number), ""
	}
	if number == 0 && len(rules) >= maxTextFilters {
		return nil, fmt.Sprintf("登録できる式は %d 件までです。", maxTextFilters)
	}
	if !utf8.ValidString(pattern) || strings.IndexFunc(pattern, unicode.IsControl) >= 0 {
		return nil, "制御文字を含まない 1 行の式を入力してください。"
	}
	if strings.TrimSpace(pattern) == "" {
		return nil, "正規表現を入力してください。"
	}
	if utf8.RuneCountInString(pattern) > maxPatternRunes {
		return nil, fmt.Sprintf("正規表現は %d 文字以内で入力してください。", maxPatternRunes)
	}
	for _, rule := range rules {
		if rule.String() == pattern {
			return nil, "同じ式がすでに登録されています。"
		}
	}
	rule, err := regexp.Compile(pattern)
	if err != nil {
		return nil, patternError(err)
	}
	next := slices.Clone(rules)
	if number == 0 {
		return append(next, rule), ""
	}
	next[number-1] = rule
	return next, ""
}

func patternError(err error) string {
	if e, ok := err.(*syntax.Error); ok {
		switch e.Code {
		case syntax.ErrMissingBracket:
			return "正規表現に閉じ角括弧 ] がありません。"
		case syntax.ErrMissingParen:
			return "正規表現に閉じ括弧 ) がありません。"
		case syntax.ErrUnexpectedParen:
			return "正規表現の閉じ括弧 ) が多すぎます。"
		case syntax.ErrInvalidEscape, syntax.ErrTrailingBackslash:
			return "正規表現のエスケープが正しくありません。"
		case syntax.ErrInvalidRepeatOp, syntax.ErrInvalidRepeatSize, syntax.ErrMissingRepeatArgument:
			return "正規表現の繰り返し記号や回数を確認してください。"
		case syntax.ErrInvalidCharClass, syntax.ErrInvalidCharRange:
			return "正規表現の文字クラスや範囲を確認してください。"
		case syntax.ErrInvalidPerlOp:
			return "先読み・後読みなど、Go が対応していない構文です。"
		default:
			return "正規表現のエラー（" + e.Code.String() + "）"
		}
	}
	return "正規表現の構文を確認してください。"
}

// Match the normalized, saved body, not the shorter text drawn on screen.
// A cue's row survives sorting by entrance time and skipping blank overlays.
func (rules textFilters) filter(ctx context.Context, cues []danmakuCue, bodies []string) []danmakuCue {
	out := make([]danmakuCue, 0, len(cues))
nextCue:
	for _, cue := range cues {
		for _, rule := range rules {
			if ctx.Err() != nil {
				return nil
			}
			if rule.MatchString(bodies[cue.Row]) {
				continue nextCue
			}
		}
		out = append(out, cue)
	}
	return out
}

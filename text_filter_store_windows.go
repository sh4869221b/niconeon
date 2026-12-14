//go:build windows && amd64

package main

import (
	json "encoding/json/v2"
	"fmt"
)

const (
	textFilterFile    = "comment-filters.json"
	maxFilterFileSize = 32 << 10
)

type textFilterDocument struct {
	Version  int      `json:"version"`
	Patterns []string `json:"patterns"`
}

// Filter settings have their own commit boundary. A queued volume, speed or
// mode preference can neither publish an uncommitted edit nor undo one.
func (a *application) loadTextFilters(base commentCache) {
	file, err := openProfileList(base, textFilterFile, maxFilterFileSize)
	if err != nil {
		a.filters.notice = filterLoadNotice
		return
	}
	var rules textFilters
	if file.original != nil {
		var doc textFilterDocument
		if json.Unmarshal(file.original, &doc, json.RejectUnknownMembers(true)) != nil ||
			doc.Version != 1 || doc.Patterns == nil || len(doc.Patterns) > maxTextFilters {
			a.filters.notice = filterLoadNotice
			return
		}
		for i, pattern := range doc.Patterns {
			next, reason := rules.change(0, pattern, false)
			if reason != "" {
				a.filters.notice = fmt.Sprintf("%s（%d 件目）%s", filterLoadNotice, i+1, reason)
				return
			}
			rules = next
		}
	}
	a.filters.rules = rules
	a.filters.save = func(next textFilters) error {
		doc := textFilterDocument{Version: 1, Patterns: make([]string, len(next))}
		for i, rule := range next {
			doc.Patterns[i] = rule.String()
		}
		data, err := json.Marshal(doc)
		if err != nil {
			return err
		}
		return file.commit(true, data)
	}
}

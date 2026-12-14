package main

import (
	"bytes"
	"encoding/json/jsontext"
	jsonv2 "encoding/json/v2"
	"io"
	"strconv"
	"strings"
)

// Leave the envelope and thread metadata to encoding/json. Their two arrays
// share a retention budget, even when a thread has many filtered rows.
func (parts commentBlocks) decode(expected map[threadTarget]bool) ([]timedComment, error) {
	var envelope streamEnvelope[struct{ Threads commentThreads }]
	threads := &envelope.Data.Threads
	threads.expected = expected
	// A brace count is only a capacity hint. Bound it for deeply nested
	// metadata and strings containing braces. The decoder enforces the cap.
	var n, braces int
	for _, data := range parts {
		n += len(data)
		braces += bytes.Count(data, []byte("}"))
	}
	hint := min(nativeCommentLimit, n/32, braces)
	threads.rows = make([]timedComment, 0, hint)
	var err error
	if len(parts) == 1 {
		err = jsonv2.Unmarshal(parts[0], &envelope, guestJSON)
	} else {
		readers := make([]io.Reader, len(parts))
		for i, part := range parts {
			readers[i] = bytes.NewReader(part)
		}
		err = jsonv2.UnmarshalRead(io.MultiReader(readers...), &envelope, guestJSON)
	}
	if err != nil || !threads.seen || !threads.hasThread || len(expected) != 0 {
		return nil, errInvalidStreamJSON
	}
	if _, err := envelope.result(); err != nil {
		return nil, err
	}
	// An explicit empty result is authoritative only when no thread
	// reports comments and no received rows were lost to filtering.
	if threads.nonempty && len(threads.rows) == 0 {
		return nil, nil
	}
	return threads.rows, nil
}

type commentThreads struct {
	commands            []string
	rows                []timedComment
	expected            map[threadTarget]bool
	seen                bool
	hasThread, nonempty bool
}

type boundedThreadRows struct {
	parent *commentThreads
	seen   bool
}

// Accept a single array, never merge multiple copies of the response.
func commentArray(d *jsontext.Decoder, seen *bool, read func() error) error {
	if *seen || d.PeekKind() != '[' {
		return errInvalidStreamJSON
	}
	*seen = true
	return commentContainer(d, '[', ']', read)
}

// null is accepted for all the destination structs and slices in the v1 schema.
func commentContainer(d *jsontext.Decoder, open, close jsontext.Kind, read func() error) error {
	switch d.PeekKind() {
	case 'n':
		return d.SkipValue()
	case open:
		if _, err := d.ReadToken(); err != nil {
			return err
		}
	default:
		return errInvalidStreamJSON
	}
	for d.PeekKind() != close {
		if err := read(); err != nil {
			return err
		}
	}
	_, err := d.ReadToken()
	return err
}

func (threads *commentThreads) UnmarshalJSONFrom(d *jsontext.Decoder) error {
	return commentArray(d, &threads.seen, func() error {
		var thread struct {
			ID, Fork     string
			CommentCount int64
			Comments     boundedThreadRows
		}
		thread.Comments = boundedThreadRows{parent: threads}
		if err := jsonv2.UnmarshalDecode(d, &thread); err != nil || !thread.Comments.seen {
			return errInvalidStreamJSON
		}
		if threads.expected != nil {
			target := threadTarget{thread.ID, thread.Fork}
			if !threads.expected[target] {
				return errInvalidStreamJSON
			}
			delete(threads.expected, target)
		}
		threads.hasThread = true
		threads.nonempty = threads.nonempty || thread.CommentCount != 0
		return nil
	})
}

func (comments *boundedThreadRows) UnmarshalJSONFrom(d *jsontext.Decoder) error {
	parent := comments.parent
	var row timedComment
	return commentArray(d, &comments.seen, func() error {
		parent.nonempty = true
		keep := len(parent.rows) < nativeCommentLimit
		row = timedComment{}
		if err := parent.readCommentRow(d, &row, keep); err != nil {
			return err
		}
		if keep {
			parent.rows = appendNativeComment(parent.rows, row)
		}
		return nil
	})
}

func (threads *commentThreads) readCommentRow(d *jsontext.Decoder, row *timedComment, keep bool) error {
	// A missing or null timestamp is not a comment at the start of the video.
	first, err := d.ReadToken()
	if err != nil {
		return err
	}
	if first.Kind() != '{' {
		return errInvalidStreamJSON
	}
	var body, vpos, commands bool
	for {
		t, err := d.ReadToken()
		if err != nil {
			return err
		}
		if t.Kind() == '}' {
			break
		}
		if t.Kind() != '"' {
			return errInvalidStreamJSON
		}
		switch commentField(t.String()) {
		case "body":
			if body || d.PeekKind() != '"' {
				return errInvalidStreamJSON
			}
			body = true
			if keep {
				err = jsonv2.UnmarshalDecode(d, &row.Body)
			} else {
				err = d.SkipValue()
			}
		case "vposMs":
			if vpos {
				return errInvalidStreamJSON
			}
			vpos = true
			v, e := d.ReadValue()
			if e != nil {
				return e
			}
			row.VposMs, err = strconv.ParseInt(string(v), 10, 64)
		case "commands":
			if commands {
				return errInvalidStreamJSON
			}
			commands = true
			if keep {
				err = threads.readCommands(d, &row.Commands)
			} else {
				err = skipCommentCommands(d)
			}
		default:
			err = d.SkipValue()
		}
		if err != nil {
			return err
		}
	}
	if !body || !vpos {
		return errInvalidStreamJSON
	}
	return nil
}

func skipCommentCommands(d *jsontext.Decoder) error {
	return commentContainer(d, '[', ']', func() error {
		if k := d.PeekKind(); k != '"' && k != 'n' {
			return errInvalidStreamJSON
		}
		return d.SkipValue()
	})
}

// Match the ordinary decoder's case-insensitive field names; unknown fields are skipped.
func commentField(key string) string {
	if key == "" {
		return ""
	}
	// The three initials have only ASCII case equivalents. Select one
	// candidate before comparing the whole key, including Unicode folds.
	var name string
	switch key[0] {
	case 'b', 'B':
		name = "body"
	case 'c', 'C':
		name = "commands"
	case 'v', 'V':
		name = "vposMs"
	default:
		return ""
	}
	if key == name || strings.EqualFold(key, name) {
		return name
	}
	return ""
}

// Decode the first array directly into a small shared block. Clip each
// result to its length so appending to one row can never affect another.
func (threads *commentThreads) readCommands(d *jsontext.Decoder, dst *[]string) error {
	const common = 4
	if len(threads.commands) < common {
		threads.commands = make([]string, 128)
	}
	*dst = threads.commands[:0:common]
	if err := jsonv2.UnmarshalDecode(d, dst); err != nil {
		return err
	}
	if n := len(*dst); n <= common {
		threads.commands = threads.commands[n:]
		*dst = (*dst)[:n:n]
	} else {
		// The decoder grew a separate slice for a longer array.
		clear(threads.commands[:common])
	}
	return nil
}

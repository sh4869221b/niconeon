package main

import (
	"bytes"
	"encoding/json"
	"encoding/json/jsontext"
	jsonv2 "encoding/json/v2"
	"io"
	"strconv"
	"strings"
)

// Leave the envelope and thread metadata to encoding/json. Their two arrays
// share a retention budget, even when a thread has many filtered rows.
func (parts commentBlocks) decode() ([]timedComment, error) {
	var envelope streamEnvelope[struct{ Threads commentThreads }]
	threads := &envelope.Data.Threads
	// A brace count is only a capacity hint. Bound it for deeply nested
	// metadata and strings containing braces. The decoder enforces the cap.
	var n, braces int
	for _, data := range parts {
		n += len(data)
		braces += bytes.Count(data, []byte("}"))
	}
	hint := min(nativeCommentLimit, n/32, braces)
	threads.rows = make([]timedComment, 0, hint)
	// We discard the entire result on error. Validate as we consume it
	// instead of pre-scanning the document and each nested array solely
	// to report a v1 syntax error before any type error.
	var err error
	if len(parts) == 1 {
		err = jsonv2.Unmarshal(parts[0], &envelope, json.DefaultOptionsV1(), json.ReportErrorsWithLegacySemantics(false))
	} else {
		readers := make([]io.Reader, len(parts))
		for i, part := range parts {
			readers[i] = bytes.NewReader(part)
		}
		err = jsonv2.UnmarshalRead(io.MultiReader(readers...), &envelope, json.DefaultOptionsV1(), json.ReportErrorsWithLegacySemantics(false))
	}
	if err != nil || !threads.seen {
		return nil, errInvalidStreamJSON
	}
	if _, err := envelope.result(); err != nil {
		return nil, err
	}
	return threads.rows, nil
}

type commentThreads struct {
	commands []string
	rows     []timedComment
	seen     bool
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
	var thread struct{ Comments boundedThreadRows }
	return commentArray(d, &threads.seen, func() error {
		thread.Comments = boundedThreadRows{parent: threads}
		return jsonv2.UnmarshalDecode(d, &thread)
	})
}

func (comments *boundedThreadRows) UnmarshalJSONFrom(d *jsontext.Decoder) error {
	parent := comments.parent
	var row timedComment
	return commentArray(d, &comments.seen, func() error {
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
	// Read the closing brace in the same pass as the field names. A
	// null array element leaves the zero-valued row for normal filtering.
	first, err := d.ReadToken()
	if err != nil {
		return err
	}
	if first.Kind() == 'n' {
		return nil
	}
	if first.Kind() != '{' {
		return errInvalidStreamJSON
	}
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
			// Decode kept strings directly with the envelope's v1 options.
			// Discarded rows still have to pass the same type checks.
			if keep {
				err = jsonv2.UnmarshalDecode(d, &row.Body)
			} else {
				if k := d.PeekKind(); k != '"' && k != 'n' {
					return errInvalidStreamJSON
				}
				err = d.SkipValue()
			}
		case "vposMs":
			// ReadValue checks the JSON syntax. ParseInt also rejects any
			// non-integer type. In v1 a repeated null leaves the value alone.
			v, e := d.ReadValue()
			if e != nil {
				return e
			}
			if v[0] != 'n' {
				row.VposMs, err = strconv.ParseInt(string(v), 10, 64)
			}
		case "commands":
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
// A repeated commands field must merge into the row under the usual v1
// rules, including null elements that leave earlier values in place.
func (threads *commentThreads) readCommands(d *jsontext.Decoder, dst *[]string) error {
	if *dst != nil {
		return jsonv2.UnmarshalDecode(d, dst)
	}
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

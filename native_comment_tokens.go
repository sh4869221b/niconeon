package main

import (
	"bytes"
	"encoding/json/jsontext"
	jsonv2 "encoding/json/v2"
	"io"
	"strconv"
	"strings"
	"time"
)

// Leave the envelope and thread metadata to encoding/json. Their two arrays
// share a retention budget, even when a thread has many filtered rows.
func (parts commentBlocks) decode(expected map[threadTarget]bool, video string, key posterKey) (fetchedComments, error) {
	var envelope streamEnvelope[struct{ Threads commentThreads }]
	threads := &envelope.Data.Threads
	threads.expected = expected
	threads.video, threads.key = video, key
	threads.incomplete = len(expected) == 0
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
	if threads.keyError {
		return fetchedComments{}, errPosterData
	}
	if err != nil || !threads.seen {
		return fetchedComments{}, errInvalidStreamJSON
	}
	if _, err := envelope.result(); err != nil {
		return fetchedComments{}, err
	}
	// Missing forks and unusable rows must not suppress usable live cues.
	complete := !threads.incomplete && len(expected) == 0
	return fetchedComments{rows: threads.rows, cacheable: complete}, nil
}

type commentThreads struct {
	video      string
	key        posterKey
	keyError   bool
	commands   []string
	rows       []timedComment
	expected   map[threadTarget]bool
	seen       bool
	incomplete bool
}

type boundedThreadRows struct {
	parent  *commentThreads
	seen    bool
	hasRows bool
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
		first := len(threads.rows)
		thread.Comments = boundedThreadRows{parent: threads}
		if err := jsonv2.UnmarshalDecode(d, &thread); err != nil {
			return errInvalidStreamJSON
		}
		// A missing or fully filtered list is not an authoritative zero.
		if !thread.Comments.seen || len(threads.rows) == first && (thread.Comments.hasRows || thread.CommentCount != 0) {
			threads.incomplete = true
		}
		if thread.ID == "" || thread.Fork == "" {
			// Legacy replies with no thread metadata were displayable.
			// Discard an ambiguous partial identity, retaining other forks.
			threads.incomplete = true
			if thread.ID != "" || thread.Fork != "" {
				threads.rows = threads.rows[:first]
			}
		} else if threads.expected != nil {
			target := threadTarget{thread.ID, thread.Fork}
			if !threads.expected[target] {
				return errInvalidStreamJSON
			}
			delete(threads.expected, target)
			// The comments array may precede both thread fields. Bind an
			// identity only after validating the entire thread against watch.
			for _, row := range threads.rows[first:] {
				if row.origin != nil {
					row.origin.bind(threads.key, threads.video, target)
				}
			}
		}
		return nil
	})
}

func (comments *boundedThreadRows) UnmarshalJSONFrom(d *jsontext.Decoder) error {
	parent := comments.parent
	var row timedComment
	return commentArray(d, &comments.seen, func() error {
		comments.hasRows = true
		keep := len(parent.rows) < nativeCommentLimit
		row = timedComment{}
		if err := parent.readCommentRow(d, &row, keep); err != nil {
			return err
		}
		if keep {
			parent.rows = appendNativeComment(parent.rows, row)
		} else {
			parent.incomplete = true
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
	if first.Kind() == 'n' {
		threads.incomplete = true
		return nil
	}
	if first.Kind() != '{' {
		return errInvalidStreamJSON
	}
	var body, vpos, commands, user bool
	var userID, id string
	var posted time.Time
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
		field := t.String()
		switch commentField(field) {
		case "id", "postedAt":
			// Optional history metadata must never reject an ordinary cue.
			if !keep || d.PeekKind() != '"' {
				err = d.SkipValue()
				break
			}
			var value jsontext.Token
			value, err = d.ReadToken()
			if err == nil {
				if field == "id" {
					id = value.String()
				} else {
					posted, _ = time.Parse(time.RFC3339Nano, value.String())
				}
			}
		case "userId":
			// A missing, non-string, noncanonical or ambiguous identity
			// cannot identify an author. Keep the comment itself.
			userID = ""
			if keep && !user && field == "userId" && d.PeekKind() == '"' {
				var value jsontext.Token
				value, err = d.ReadToken()
				if err == nil {
					userID = value.String()
				}
			} else {
				err = d.SkipValue()
			}
			user = true
		case "body":
			kind := d.PeekKind()
			if body || kind != '"' && kind != 'n' {
				return errInvalidStreamJSON
			}
			body = true
			if kind == 'n' {
				threads.incomplete = true
			}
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
			if v[0] == 'n' {
				threads.incomplete = true
				row.VposMs = -1
			} else {
				row.VposMs, err = strconv.ParseInt(string(v), 10, 64)
			}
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
	if threads.key != (posterKey{}) && validHistoryID.MatchString(id) && posted.Unix() > 0 {
		row.origin = &commentOrigin{Key: id, PostedAt: posted.UTC()}
	}
	if !body || !vpos {
		threads.incomplete = true
		row.Body = ""
	} else if keep && userID != "" {
		// Commands can follow userId in the response.
		row.poster, err = threads.key.identify(threads.video, userID, row.Commands)
		if err != nil {
			threads.keyError = true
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
	if key == "id" || key == "postedAt" {
		return key
	}
	if key == "" {
		return ""
	}
	// The recognized initials have only ASCII case equivalents. Select one
	// candidate before comparing the whole key, including Unicode folds.
	var name string
	switch key[0] {
	case 'b', 'B':
		name = "body"
	case 'c', 'C':
		name = "commands"
	case 'u', 'U':
		name = "userId"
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

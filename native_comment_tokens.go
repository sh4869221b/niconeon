package main

import (
	"encoding/json/jsontext"
	jsonv2 "encoding/json/v2"
	"errors"

	"github.com/sh4869221b/niconico-mygo-shared/comment"
)

// Leave the envelope and thread metadata to encoding/json. Their two arrays
// share a retention budget, even when a thread has many filtered rows.
func (parts commentBlocks) decode(expected map[threadTarget]bool, video string, key posterKey) (fetchedComments, error) {
	var envelope streamEnvelope[struct{ Threads commentThreads }]
	threads := &envelope.Data.Threads
	threads.expected = expected
	threads.video, threads.key = video, key
	threads.incomplete = len(expected) == 0
	threads.decoder.Mode = comment.Strict
	threads.rows = make([]timedComment, 0, comment.Hint(parts))
	err := comment.Unmarshal(parts, &envelope, guestJSON)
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
	decoder    comment.Decoder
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

// Preserve Niconeon's local file errors and callback errors.
func commentArray(d *jsontext.Decoder, seen *bool, read func() error) error {
	err := comment.ReadArray(d, seen, comment.Strict, read)
	if errors.Is(err, comment.ErrInvalid) || errors.Is(err, comment.ErrRepeatedArray) {
		return errInvalidStreamJSON
	}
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
	return commentArray(d, &comments.seen, func() error {
		comments.hasRows = true
		keep := len(parent.rows) < nativeCommentLimit
		src, err := parent.decoder.ReadRow(d, keep)
		if err != nil {
			return err
		}
		if src.Incomplete || !keep {
			parent.incomplete = true
		}
		if !keep {
			return nil
		}

		// Only the per-profile token and validated history metadata may
		// outlive this row. Bind the history key after checking the fork.
		row := timedComment{Body: src.Body, VposMs: src.VposMs, Commands: src.Commands}
		if parent.key != (posterKey{}) && validHistoryID.MatchString(src.ID) && src.PostedAt.Unix() > 0 {
			row.origin = &commentOrigin{Key: src.ID, PostedAt: src.PostedAt.UTC()}
		}
		if src.UserID != "" {
			row.poster, err = parent.key.identify(parent.video, src.UserID, row.Commands)
			if err != nil {
				parent.keyError = true
				return err
			}
		}
		parent.rows = appendNativeComment(parent.rows, row)
		return nil
	})
}

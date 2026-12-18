package main

import (
	"io"

	"github.com/sh4869221b/niconico-mygo-shared/comment"
)

const nativeCommentLimit = comment.Limit

type timedComment struct {
	Body     string
	VposMs   int64
	Commands []string
	poster   posterToken
	origin   *commentOrigin
}

// All bytes of one bounded response, kept until decoding succeeds.
type commentBlocks [][]byte

func readCommentBlocks(r io.Reader, length int64) (commentBlocks, error) {
	parts, err := comment.ReadBlocks(r, length)
	if err != nil {
		return nil, errStreamRead
	}
	return parts, nil
}

func appendNativeComment(rows []timedComment, row timedComment) []timedComment {
	row.Body = comment.Normalize(row.Body, row.VposMs)
	if row.Body == "" {
		return rows
	}
	return append(rows, row)
}

func sortCommentRows(rows []timedComment) {
	comment.Sort(rows, func(r *timedComment) int64 { return r.VposMs })
}

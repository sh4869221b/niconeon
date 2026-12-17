package main

import (
	"bytes"
	"io"
	"slices"
	"strings"

	"github.com/sh4869221b/niconeon-mygo/internal/commenttext"
)

const nativeCommentLimit = 15000

type timedComment struct {
	Body     string
	VposMs   int64
	Commands []string
	poster   posterToken
	origin   *commentOrigin
}

// All bytes of one bounded response, kept until decoding succeeds.
type commentBlocks [][]byte

// Use a known length only as an allocation hint. For a chunked or
// compressed response the decoder can consume the original blocks.
func readCommentBlocks(r io.Reader, length int64) (commentBlocks, error) {
	if length > 0 && length <= streamResponseLimit {
		data, err := readBounded(r, length, streamResponseLimit)
		if err != nil || len(data) > streamResponseLimit {
			return nil, errStreamRead
		}
		return commentBlocks{data}, nil
	}
	const blockSize = 64 << 10
	var blocks commentBlocks
	total, size := 0, 1<<10
	join := false
	for {
		block := make([]byte, min(size, streamResponseLimit+1-total))
		n := 0
		var err error
		// ReadFull cannot distinguish an ordinary short final block
		// from an unexpected EOF reported by the transport.
		for n < len(block) && err == nil {
			var count int
			count, err = r.Read(block[n:])
			n += count
		}
		total += n
		if total > streamResponseLimit || err != nil && err != io.EOF {
			return nil, errStreamRead
		}
		// A streaming decoder can grow to hold a whole token, including
		// whitespace. When a sample has no clear string boundary, use
		// contiguous input to avoid buffering a huge field twice.
		if !join && n == len(block) && !hasJSONQuote(block[:min(n, 1024)]) {
			join = true
		}
		if n > 0 || len(blocks) == 0 {
			blocks = append(blocks, block[:n])
		}
		if err == io.EOF {
			break
		}
		if join {
			// Larger blocks reduce the number of copies for huge fields.
			size = min(size*4, 256<<10)
		} else {
			size = min(size*4, blockSize)
		}
	}
	if join && len(blocks) > 1 {
		return commentBlocks{bytes.Join(blocks, nil)}, nil
	}
	return blocks, nil
}

// A hint for choosing storage only. JSON validation stays in the decoder.
func hasJSONQuote(block []byte) bool {
	for i := 1; i < len(block); i++ {
		if block[i] == '"' && block[i-1] != '\\' {
			return true
		}
	}
	return false
}

func appendNativeComment(rows []timedComment, row timedComment) []timedComment {
	if row.VposMs < 0 || row.VposMs > 86_400_000 || strings.TrimSpace(row.Body) == "" {
		return rows
	}
	row.Body = commenttext.List(row.Body)
	if row.Body == "" {
		return rows
	}
	return append(rows, row)
}

// Most responses consist of a few time-ordered threads. Merge them
// stably, and sort compact keys if the input is more disordered.
func sortCommentRows(rows []timedComment) {
	const _ = uint16(nativeCommentLimit) // every source index fits in 16 bits
	type run struct{ lo, hi int }
	var runs [4]run
	used, start := 0, 0
	for i := 1; i < len(rows); i++ {
		if rows[i-1].VposMs <= rows[i].VposMs {
			continue
		}
		if used == len(runs)-1 {
			// More runs or arbitrary order: include the original index in
			// each key to break ties without moving rows during the sort.
			keys := make([]uint64, len(rows))
			for j := range rows {
				keys[j] = uint64(rows[j].VposMs)<<16 | uint64(j)
			}
			slices.Sort(keys)
			permuteCommentRows(rows, keys)
			return
		}
		runs[used] = run{start, i}
		used++
		start = i
	}
	if used == 0 {
		return
	}
	runs[used] = run{start, len(rows)}
	used++
	order := make([]uint16, len(rows))
	for i := range rows {
		// On a tie the earlier run wins, preserving response order.
		best := 0
		for j := 1; j < used; j++ {
			if rows[runs[j].lo].VposMs < rows[runs[best].lo].VposMs {
				best = j
			}
		}
		r := &runs[best]
		order[i] = uint16(r.lo)
		r.lo++
		if r.lo == r.hi {
			copy(runs[best:], runs[best+1:used])
			used--
		}
	}
	permuteCommentRows(rows, order)
}

// The low 16 bits of each key hold the source index. Apply the
// permutation in cycles, moving each pointer-rich row at most once.
func permuteCommentRows[K uint64 | uint16](rows []timedComment, order []K) {
	for start, key := range order {
		src := int(uint16(key))
		if src == start {
			continue
		}
		saved := rows[start]
		dst := start
		for src != start {
			rows[dst] = rows[src]
			order[dst] = K(dst) // mark the destination as filled
			dst = src
			src = int(uint16(order[dst]))
		}
		rows[dst] = saved
		order[dst] = K(dst)
	}
}

package main

import (
	"bytes"
	"io"
)

// readBounded uses a known length only to size the first allocation. Always
// read to EOF or limit+1 so callers can reject oversized and incomplete input.
func readBounded(r io.Reader, length, limit int64) ([]byte, error) {
	limited := io.LimitReader(r, limit+1)
	if length <= 0 || length > limit {
		return io.ReadAll(limited)
	}
	// ReadFrom needs an extra MinRead bytes to probe for EOF without growing.
	buf := bytes.NewBuffer(make([]byte, 0, length+bytes.MinRead))
	_, err := buf.ReadFrom(limited)
	return buf.Bytes(), err
}

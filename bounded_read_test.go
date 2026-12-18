package main

import (
	"errors"
	"io"
	"strings"
	"testing"
	"testing/iotest"

	"github.com/sh4869221b/niconico-mygo-shared/bounded"
)

func TestReadBoundedUsesLengthOnlyAsHint(t *testing.T) {
	const limit = 4096
	for _, length := range []int64{-1, 0, 1, limit - 1, limit, limit + 1} {
		for _, size := range []int{0, 1, limit - 1, limit, limit + 1, 2 * limit} {
			input := strings.Repeat("x", size)
			r := strings.NewReader(input)
			got, err := bounded.Read(r, length, limit)
			if err != nil || string(got) != input[:min(size, limit+1)] || r.Len() != max(0, size-limit-1) {
				t.Fatalf("hint %d, size %d: read %d, remaining %d, err %v", length, size, len(got), r.Len(), err)
			}
		}
		r := io.MultiReader(strings.NewReader("x"), iotest.ErrReader(io.ErrUnexpectedEOF))
		if _, err := bounded.Read(r, length, limit); !errors.Is(err, io.ErrUnexpectedEOF) {
			t.Fatalf("hint %d: lost read error: %v", length, err)
		}
	}
}

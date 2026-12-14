package main

import (
	"os"
	"testing"
)

// Opt in locally only. Do not store or log the response, keys, or comments.
func TestGuestLive(t *testing.T) {
	if os.Getenv("NICONEON_CHECK_PUBLIC") != "1" {
		t.Skip("set NICONEON_CHECK_PUBLIC=1 to check a public video once")
	}
	result, err := (commentSource{key: newPosterKey()}).fetch(t.Context(), "sm9")
	if err != nil {
		t.Fatal(err)
	}
	cues := makeDanmakuCues(result.rows)
	if len(cues) == 0 {
		t.Fatal("no visible public comments")
	}
	t.Logf("guest watch + threads: %d cues", len(cues))
}

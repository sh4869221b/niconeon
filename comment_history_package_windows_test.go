//go:build windows && amd64 && niconeon_package_test

package main

import (
	"fmt"
	"os/exec"
	"testing"
	"time"
)

// Seed 14,999 synthetic comments spanning 25 minutes. The EXE adds one
// ordinary guest row, then reloads the complete separate history from disk.
func testPackagedCommentHistory(t *testing.T) {
	base := commentCache(t.TempDir())
	store, _, err := openPosterStore(string(base))
	if err != nil {
		t.Fatal(err)
	}
	rows := make([]timedComment, nativeCommentLimit-1)
	for i := range rows {
		// Keep the fixed captions above the fixture's cyan and gold frame
		// markers throughout the measurement. After the first 12 seconds,
		// the rest of the stored rows are spaced 100 ms apart.
		at := min(i, 40)*300 + max(0, i-40)*100
		rows[i] = timedComment{Body: fmt.Sprintf("TEST %05d", i), VposMs: int64(at), Commands: []string{"ue", "small"},
			origin: &commentOrigin{Key: fmt.Sprintf("%064x", i), PostedAt: time.Unix(1700000000+int64(i), 0).UTC()}}
	}
	access := cacheAccess{history: true, key: store.key, allowed: singleProfileFile, prepare: store.prepare}
	if err := base.writeChecked(commentSnapshot{"sm9", time.Now().UTC(), rows}, &commentWrites{}, access); err != nil {
		t.Fatal(err)
	}
	fixture := guestFixture{hold: 4} // hold the explicit refresh, not the initial pair
	cmd := exec.CommandContext(t.Context(), "pwsh", "-NoProfile", "-File", "tools/comment-history-smoke.ps1")
	cmd.Env = fixture.start(t, base, t.TempDir(), "sm9", historyReply(historyFirst, ""))
	log, err := cmd.CombinedOutput()
	t.Logf("history: %s", log)
	if err != nil {
		t.Fatal(err)
	}
	fixture.check(t, 4)
	saved, err := base.loadChecked("sm9", access)
	if err != nil || len(saved.rows) != nativeCommentLimit {
		t.Fatalf("history after exit: %d %v", len(saved.rows), err)
	}
	ordinary, err := base.load("sm9")
	if err != nil || len(ordinary.rows) != 1 || ordinary.rows[0].Body != "SAME" {
		t.Fatal("ordinary snapshot was changed by history")
	}
}

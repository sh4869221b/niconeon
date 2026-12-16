//go:build windows && amd64 && mygo_measure58 && niconeon_probe

package main

import (
	"fmt"
	"os"
	"path/filepath"
	"time"

	"github.com/egoist/mygo/ui/video"
)

var trace41 struct {
	f         *os.File
	last      time.Time
	id        uint64
	pts       time.Duration
	tick      uint32
	transfers int
	polls     int
}

func init() {
	if os.Getenv("GITHUB_ACTIONS") != "true" || os.Getenv("RUNNER_ENVIRONMENT") != "github-hosted" {
		return
	}
	log, err := os.Create(filepath.Join(os.Getenv("LOCALAPPDATA"), "clock.log"))
	if err != nil {
		panic(err)
	}
	trace41.f = log
	video.SetMeasure58Trace(func(row map[string]any) {
		if row["event"] != "mf-frame" {
			return
		}
		tr := &trace41
		tr.id = row["engine_id"].(uint64)
		tr.tick = row["tick_hresult"].(uint32)
		tr.polls++
		if row["transferred"] == true {
			tr.transfers++
			if pts, ok := row["pts_100ns"].(int64); ok {
				tr.pts = time.Duration(pts) * 100 * time.Nanosecond
			}
		}
	})
}

func track41(clock time.Duration) {
	tr := &trace41
	if tr.f == nil {
		return
	}
	now := time.Now()
	if tr.polls == 0 || now.Sub(tr.last) < 130*time.Millisecond {
		return
	}
	fmt.Fprintf(tr.f, "Probe %d id=%d media=%d pts=%d gap=%d ms tick=%x polls=%d transfers=%d\n",
		now.UnixMilli(), tr.id, clock.Milliseconds(), tr.pts.Milliseconds(), (clock - tr.pts).Milliseconds(),
		tr.tick, tr.polls, tr.transfers)
	tr.last = now
	tr.polls, tr.transfers = 0, 0
}

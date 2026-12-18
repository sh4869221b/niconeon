package main

import (
	"bytes"
	"context"
	"errors"
	"strings"
	"sync/atomic"
	"testing"
	"testing/synctest"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func pastSeries(first, count int) []timedComment {
	rows := make([]timedComment, count)
	for i := range rows {
		rows[i] = pastRow(first - i)
	}
	return rows
}

func TestPastThreePages(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		s := testHistoryStore(t)
		start := time.Now()
		var calls int
		r := pastRequest{goal: 1200, guard: &pastGuard{}}
		r.fetch = func(ctx context.Context, id string, before int64) (fetchedComments, error) {
			if calls >= 3 || id != "sm9" || before != int64(1700001501-calls*500) {
				t.Fatalf("wrong exclusive time on page %d: %d", calls+1, before)
			}
			if elapsed := time.Since(start); elapsed != time.Duration(calls)*time.Minute {
				t.Fatal("page spacing", elapsed)
			}
			deadline, ok := ctx.Deadline()
			if !ok || time.Until(deadline) != 25*time.Second {
				t.Fatal("page deadline")
			}
			if r.staged != calls*500 {
				t.Fatal("batch did not advance", r.staged)
			}
			if _, err := s.read(id); err == nil {
				t.Fatal("intermediate page reached disk")
			}
			page := pastSeries(1499-calls*500, 500)
			calls++
			return fetchedComments{rows: page, cacheable: true}, nil
		}
		seed := []timedComment{pastRow(1500)}
		rows, err := r.collect(t.Context(), s, "sm9", seed, &commentWrites{})
		if err != nil || calls != 3 || r.added != 1200 || len(rows) != 1201 || r.reason != nil {
			t.Fatalf("500 + 500 + 200: %s, %d calls, %v", r.message(err), calls, err)
		}
		saved, err := s.read("sm9")
		if err != nil || len(saved.rows) != 1201 {
			t.Fatal("missing committed history")
		}
		for _, row := range saved.rows {
			if row.origin.PostedAt.Unix() < 1700000300 {
				t.Fatal("selected the wrong end of the last page")
			}
		}
		again := pastRequest{goal: 1200, guard: &pastGuard{}, fetch: r.fetch}
		if _, err = again.collect(t.Context(), s, "sm9", seed, &commentWrites{}); err != nil || again.cached != 1200 || calls != 3 {
			t.Fatal("refetched a satisfied goal")
		}
		if r.guard.reserve("sm10") != errPastWait || r.guard.reserve("sm9") != errPastRepeat {
			t.Fatal("lost guard after page 3")
		}
	})
}

func TestPastOverlappingSecondsAndShortPage(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		s := testHistoryStore(t)
		first := pastRow(20)
		same := pastRow(100)
		same.origin.PostedAt = first.origin.PostedAt
		other := pastRow(101)
		other.origin.PostedAt = pastRow(18).origin.PostedAt
		calls := 0
		r := pastRequest{goal: 5, guard: &pastGuard{}, fetch: func(ctx context.Context, id string, before int64) (fetchedComments, error) {
			calls++
			switch calls {
			case 1:
				if before != 1700000021 {
					t.Fatal("did not overlap ordinary second")
				}
				return fetchedComments{rows: []timedComment{first, same, pastRow(18), pastRow(19)}, cacheable: true}, nil
			case 2:
				if before != 1700000019 {
					t.Fatal("skipped earliest second")
				}
				return fetchedComments{rows: []timedComment{pastRow(18), other, other, pastRow(17), pastRow(16)}, cacheable: true}, nil
			default:
				t.Fatal("unexpected continuation")
				return fetchedComments{}, nil
			}
		}}
		rows, err := r.collect(t.Context(), s, "sm9", []timedComment{first}, &commentWrites{})
		if err != nil || len(rows) != 6 || r.added != 5 || calls != 2 {
			t.Fatal("overlap", err, r.message(err))
		}
		data := historyBytes(t, s)
		for _, want := range []string{"row100", "row101", "row18", "row19", "row17", "row20"} {
			if bytes.Count(data, []byte(want)) != 1 {
				t.Fatal("missing or duplicated", want)
			}
		}
	})
}

func TestPastStopsAtBoundary(t *testing.T) {
	for _, tc := range []struct {
		name         string
		want         error
		count, added int
	}{
		{"same second", errPastBoundary, 1, 500},
		{"repeated", errPastEmpty, 2, 500},
		{"empty", errPastEmpty, 2, 500},
		{"stalled", errPastBoundary, 2, 501},
		{"pages", errPastBudget, 3, 3},
		{"per page", errPastPageSize, 1, 500},
	} {
		t.Run(tc.name, func(t *testing.T) {
			synctest.Test(t, func(t *testing.T) {
				s := testHistoryStore(t)
				calls := 0
				r := pastRequest{goal: 1200, guard: &pastGuard{}, fetch: func(context.Context, string, int64) (fetchedComments, error) {
					calls++
					if calls > tc.count {
						t.Fatal("unsafe continuation")
					}
					page := pastSeries(1499, 500)
					switch tc.name {
					case "same second":
						for _, row := range page {
							row.origin.PostedAt = pastRow(1400).origin.PostedAt
						}
					case "empty":
						if calls == 2 {
							page = nil
						}
					case "stalled":
						if calls == 2 {
							page = []timedComment{pastRow(2000)}
							page[0].origin.PostedAt = pastRow(1000).origin.PostedAt
						}
					case "pages":
						page = []timedComment{pastRow(1500 - calls)}
					case "per page":
						page = pastSeries(1499, 501)
					}
					return fetchedComments{rows: page, cacheable: true}, nil
				}}
				rows, err := r.collect(t.Context(), s, "sm9", []timedComment{pastRow(1500)}, &commentWrites{})
				if err != nil || calls != tc.count || r.reason != tc.want || r.added != tc.added || len(rows) != tc.added+1 || !strings.Contains(r.message(err), tc.want.Error()) {
					t.Fatalf("unexpected stop %d calls: %s, %v", calls, r.message(err), err)
				}
			})
		})
	}
}

func TestPastLaterFailureKeepsHistory(t *testing.T) {
	for _, failure := range []error{errPastLimit, errPastRefused, errHistoryIncomplete, context.DeadlineExceeded, context.Canceled} {
		t.Run(failure.Error(), func(t *testing.T) {
			synctest.Test(t, func(t *testing.T) {
				s := testHistoryStore(t)
				if _, _, err := s.lookup(t.Context(), "sm9", []timedComment{pastRow(50)}, nil, &commentWrites{}); err != nil {
					t.Fatal(err)
				}
				old := historyBytes(t, s)
				ctx, cancel := context.WithCancel(t.Context())
				defer cancel()
				calls := 0
				r := pastRequest{goal: 1200, guard: &pastGuard{}, fetch: func(ctx context.Context, _ string, _ int64) (fetchedComments, error) {
					calls++
					if calls == 1 {
						return fetchedComments{rows: pastSeries(1499, 500), cacheable: true}, nil
					}
					if calls > 2 {
						t.Fatal("continued after failure")
					}
					if failure == context.DeadlineExceeded {
						<-ctx.Done()
					}
					if failure == context.Canceled {
						cancel()
						return fetchedComments{rows: pastSeries(999, 500), cacheable: true}, nil
					}
					if failure == errHistoryIncomplete {
						return fetchedComments{}, nil
					}
					return fetchedComments{}, failure
				}}
				_, err := r.collect(ctx, s, "sm9", []timedComment{pastRow(1500)}, &commentWrites{})
				if !errors.Is(err, failure) || r.cached != 1 || r.staged != 500 || r.added != 0 || calls != 2 || !bytes.Equal(old, historyBytes(t, s)) || !strings.Contains(r.message(err), "500 件は未保存") {
					t.Fatal(r.message(err), err)
				}
				if failure != context.Canceled && !r.guard.isStopped() {
					t.Fatal("failure did not stop subsequent communications")
				}
			})
		})
	}
}

func TestPastGoalEditorAndWaitingCancel(t *testing.T) {
	for _, mode := range []string{"switch", "offline", "cancel", "change"} {
		t.Run(mode, func(t *testing.T) {
			a, updates, s := pastPlayer(t)
			player := ui.NewTester(a.draw, 800, 500)
			chooseMenu(t, player, "設定")
			editor := settingsView(t, a, player)
			tabToControl(t, editor, "過去コメントの目標件数")
			for _, draft := range []string{"-2", "1201", "500.1", "50000", "1200"} {
				click(t, editor, "過去コメントの目標件数")
				editor.Key(ui.Ctrl, ui.KeyA)
				editor.Type(draft)
				click(t, editor, "件数を適用")
				if draft != "1200" && (a.settings.values.PastCommentGoal != 0 || !a.preferences.past.invalid) {
					t.Fatal("accepted", draft)
				}
			}
			if a.settings.values.PastCommentGoal != 1200 || a.past.login != nil {
				t.Fatal("did not commit custom goal independently of login")
			}
			dismissSettings(t, a, player, editor)
			var calls atomic.Int32
			a.past.login = &pastLogin{fetch: func(ctx context.Context, id string, before int64) (fetchedComments, error) {
				calls.Add(1)
				rows := pastSeries(500, 500)
				for _, row := range rows {
					row.origin.PostedAt = row.origin.PostedAt.Add(-2 * 365 * 24 * time.Hour)
				}
				return fetchedComments{rows: rows, cacheable: true}, nil
			}}
			p := a.replace(testStream(t), "sm9.mp4", false)
			player.Frame()
			waitFor(t, updates)()
			waitFor(t, updates)()
			if !strings.Contains(p.history.message, "500 / 目標 1200") || !strings.Contains(p.history.message, "通信待ち") || !p.stream.Playing() || len(p.cues) != 1 {
				t.Fatal("waiting status or playback", p.history.message)
			}
			switch mode {
			case "switch":
				a.replace(testStream(t), "next.mp4", false)
			case "offline":
				a.setOffline(true)
			case "cancel":
				chooseMenu(t, player, commentMenu)
				click(t, commentView(t, a, player), "更新をキャンセル")
			case "change":
				a.setPastGoal(300)
			}
			if p.pending != nil || calls.Load() != 1 {
				t.Fatal("failed to cancel wait")
			}
			if _, err := s.read("sm9"); err == nil {
				t.Fatal("canceled batch persisted")
			}
		})
	}
}

func TestPastCapacityBeforeNextPage(t *testing.T) {
	s := testHistoryStore(t)
	seed := pastSeries(16000, nativeCommentLimit-2)
	r := pastRequest{goal: 1200, guard: &pastGuard{}, fetch: func(context.Context, string, int64) (fetchedComments, error) {
		return fetchedComments{rows: pastSeries(900, 500), cacheable: true}, nil
	}}
	rows, err := r.collect(t.Context(), s, "sm9", seed, &commentWrites{})
	if err != nil || len(rows) != nativeCommentLimit || r.reason != errPastCapacity || r.added != 2 {
		t.Fatalf("row limit: %s", r.message(err))
	}
	if !strings.Contains(r.message(nil), "15,000") {
		t.Fatal("no capacity notice")
	}
}

func TestPastDeadlineDuringWait(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		s := testHistoryStore(t)
		ctx, stop := context.WithTimeout(t.Context(), 30*time.Second)
		defer stop()
		r := pastRequest{goal: 1200, guard: &pastGuard{}, fetch: func(context.Context, string, int64) (fetchedComments, error) {
			return fetchedComments{rows: pastSeries(500, 500), cacheable: true}, nil
		}}
		_, err := r.collect(ctx, s, "sm9", []timedComment{pastRow(501)}, &commentWrites{})
		if !errors.Is(err, context.DeadlineExceeded) || r.added != 0 || r.staged != 500 {
			t.Fatalf("wait timeout %v %s", err, r.message(err))
		}
	})
}

func TestPastByteLimitKeepsOldHistory(t *testing.T) {
	s := testHistoryStore(t)
	large := func(first, n int) []timedComment {
		rows := pastSeries(first, n)
		body := strings.Repeat("🌸", 4096)
		for i := range rows {
			rows[i].Body = body
		}
		return rows
	}
	// This older file and each response fit individually, not together.
	if _, _, err := s.lookup(t.Context(), "sm9", large(3000, 600), nil, &commentWrites{}); err != nil {
		t.Fatal(err)
	}
	old := historyBytes(t, s)
	calls := 0
	r := pastRequest{goal: 1200, guard: &pastGuard{}, fetch: func(context.Context, string, int64) (fetchedComments, error) {
		calls++
		return fetchedComments{rows: large(999, 500), cacheable: true}, nil
	}}
	_, err := r.collect(t.Context(), s, "sm9", []timedComment{pastRow(1000)}, &commentWrites{})
	if !errors.Is(err, errHistoryBytes) || calls != 1 || r.added != 0 || !strings.Contains(r.message(err), "16 MiB") || !bytes.Equal(old, historyBytes(t, s)) {
		t.Fatal("continued beyond the byte budget or lost earlier data", r.message(err))
	}
}

func TestPastGuardAfterCancellation(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		g := &pastGuard{}
		if g.reserve("sm9") != nil {
			t.Fatal("first reservation")
		}
		ctx, cancel := context.WithCancel(t.Context())
		done := make(chan error, 1)
		go func() { done <- g.advance(ctx) }()
		synctest.Wait()
		cancel()
		if !errors.Is(<-done, context.Canceled) || g.reserve("sm10") != errPastWait {
			t.Fatal("cancel lost the guard")
		}
		time.Sleep(time.Minute)
		if g.reserve("sm10") != nil || g.reserve("sm9") != errPastRepeat {
			t.Fatal("canceled continuation spent another page or retried")
		}
	})
}

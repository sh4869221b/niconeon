package main

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestPastSettings(t *testing.T) {
	dir := t.TempDir()
	store, settings, err := openSettings(dir)
	if err != nil || settings.PastCommentGoal != 0 {
		t.Fatal("must start off")
	}
	for _, n := range []int{0, 1, 100, 300, 500, 501, 999, 1200} {
		settings.PastCommentGoal = n
		if err := store.save(settings); err != nil {
			t.Fatal(err)
		}
		_, values, err := openSettings(dir)
		if err != nil || values.PastCommentGoal != n {
			t.Fatal("lost goal")
		}
	}
	for _, invalid := range []string{"null", "1.5", "1201", "-1", "3000", "15000", "50000", `100,"pastCommentGoal":500`} {
		if _, err := decodeSettings([]byte(`{"version":1,"pastCommentGoal":` + invalid + "}")); err == nil {
			t.Fatal("unsupported preference", invalid)
		}
	}
}

func pastPlayer(t *testing.T) (*application, <-chan func(), historyStore) {
	t.Helper()
	s := testHistoryStore(t)
	a, updates := fallbackPlayer(t, s.base)
	t.Cleanup(func() { a.close(); a.cache.wait(time.Second) })
	a.cache.history = &s
	a.fetch = syntheticGuestWithKey(testWatch, historyReply(historyNext, ""), s.access.key)
	return a, updates, s
}

func TestPastSettingsToPlayback(t *testing.T) {
	a, updates, s := pastPlayer(t)
	player := ui.NewTester(a.draw, 800, 500)
	chooseMenu(t, player, "設定")
	editor := settingsView(t, a, player)
	tabToControl(t, editor, pastGoalLabel)
	if item, ok := editor.Access(pastGoalLabel); !ok || item.Value != "オフ" || a.past.login != nil {
		t.Fatalf("default selection: %+v", item)
	}
	click(t, editor, pastGoalLabel)
	click(t, editor, "500 件")
	if a.settings.values.PastCommentGoal != 500 || !editor.HasText("ニコニコ公式ログイン") || a.past.login != nil {
		t.Fatalf("opt-in launched a session or hid login: %q", editor.Texts())
	}
	click(t, editor, "過去コメントの目標件数")
	editor.Key(ui.Ctrl, ui.KeyA)
	editor.Type("2")
	editor.Key(0, ui.KeyEnter)
	if a.settings.values.PastCommentGoal != 2 {
		t.Fatal("direct entry not applied")
	}
	dismissSettings(t, a, player, editor)
	entered, release := make(chan struct{}), make(chan struct{})
	a.past.login = &pastLogin{fetch: func(ctx context.Context, id string, before int64) (fetchedComments, error) {
		if id != "sm9" || before != time.Date(2023, 3, 4, 0, 0, 0, 0, time.UTC).Unix()+1 {
			t.Error("cutoff is not the ordinary post time")
		}
		close(entered)
		select {
		case <-release:
		case <-ctx.Done():
			return fetchedComments{}, ctx.Err()
		}
		// The old response overlaps the current post, repeats a row, and
		// includes a distinct fork with the same ID, text and playback time.
		eval := pastEval(func(context.Context, string) (any, error) {
			return map[string]any{"targets": `[{"id":"1","fork":"main"},{"id":"1","fork":"owner"}]`,
				"page": historyReply(historyNext+","+historyFirst+","+historyFirst, historyFirst)}, nil
		})
		return eval.request(ctx, id, before, s.access.key)
	}}
	p := a.replace(testStream(t), "movie [sm9].mp4", false)
	player.Frame()
	waitFor(t, updates)()
	waitFor(t, entered)
	player.Advance(time.Second)
	player.Frame()
	checkDensityHint(t, player, "0:01～0:02　コメント 1 件")
	if p.density.Peak != 1 {
		t.Fatal("seek slider did not plot the ordinary comment while history was pending")
	}
	chooseMenu(t, player, commentMenu)
	list := commentView(t, a, player)
	if !p.stream.Playing() || p.stream.Position() != time.Second || len(p.cues) != 1 || !list.HasText("SECOND") || !list.HasText("更新をキャンセル") {
		t.Fatalf("past request blocked the ordinary player: %q", list.Texts())
	}
	close(release)
	waitFor(t, updates)()
	list.Frame()
	if p.pending != nil || len(p.cues) != 3 || !p.stream.Playing() || !list.HasText("コメント履歴 3 件") ||
		!strings.Contains(p.history.message, "過去分 2 / 目標 2 件") {
		t.Fatalf("merge or target display: %q", list.Texts())
	}
	p.seek(2 * time.Second)
	checkDensityHint(t, player, "0:02～0:03　コメント 2 件")
	if p.density.Peak != 2 {
		t.Fatal("seek slider did not refresh the histogram after the merge")
	}
	data := historyBytes(t, s)
	if bytes.Contains(data, []byte("private-")) || bytes.Contains(data, []byte("threadKey")) {
		t.Fatal("unnecessary metadata")
	}
}

func TestPastDensityRetainsOrdinaryCommentsAfterFailure(t *testing.T) {
	a, updates, _ := pastPlayer(t)
	a.setPastGoal(1)
	entered, release := make(chan struct{}), make(chan struct{})
	a.past.login = &pastLogin{fetch: func(ctx context.Context, _ string, _ int64) (fetchedComments, error) {
		close(entered)
		select {
		case <-release:
			return fetchedComments{}, errPastRefused
		case <-ctx.Done():
			return fetchedComments{}, ctx.Err()
		}
	}}
	p := a.replace(testStream(t), "sm9.mp4", false)
	player := ui.NewTester(a.draw, 800, 500)
	checkDensityHint(t, player, "コメント取得中")
	waitFor(t, updates)()
	waitFor(t, entered)
	p.seek(time.Second)
	checkDensityHint(t, player, "0:01～0:02　コメント 1 件")
	close(release)
	waitFor(t, updates)()
	checkDensityHint(t, player, "0:01～0:02　コメント 1 件")
	if p.pending != nil || p.density.Peak != 1 {
		t.Fatal("failed history request suppressed density for the loaded source")
	}
	a.replace(testStream(t), "next.mp4", false)
	checkDensityHint(t, player, "コメント未取得")
}

func TestPastNoAutomaticRequest(t *testing.T) {
	for _, mode := range []string{"default", "logged out", "unconfirmed", "offline", "manual", "incomplete", "guest failure"} {
		t.Run(mode, func(t *testing.T) {
			a, updates, s := pastPlayer(t)
			a.past.login = &pastLogin{fetch: func(context.Context, string, int64) (fetchedComments, error) {
				t.Error("unexpected fetch")
				return fetchedComments{}, errPastRefused
			}}
			if mode != "default" {
				a.setPastGoal(100)
			}
			switch mode {
			case "logged out":
				a.past.login = nil
			case "unconfirmed":
				a.past.login.fetch = nil
			case "offline":
				a.setOffline(true)
				a.fetch = unexpectedGuest(t)
			case "guest failure":
				a.fetch = func(context.Context, string) (fetchedComments, error) { return fetchedComments{}, errStreamRead }
			case "incomplete":
				a.fetch = syntheticGuestWithKey(testWatch, guestThreads(mainThread), s.access.key)
			}
			p := a.replace(testStream(t), "sm9.mp4", false)
			if mode == "manual" {
				p.autoFetch = false
				p.lookupID(a, false)
			}
			player := ui.NewTester(a.draw, 800, 500)
			waitFor(t, updates)()
			player.Frame()
			if p.pending != nil {
				waitFor(t, updates)()
			}
			if p.pending != nil || !p.stream.Playing() || len(a.past.guard.tried) != 0 {
				t.Fatal("unexpected automatic job")
			}
		})
	}
}

func TestPastCancel(t *testing.T) {
	for _, mode := range []string{"button", "offline", "switch", "goal", "off", "logout", "close"} {
		t.Run(mode, func(t *testing.T) {
			a, updates, s := pastPlayer(t)
			a.setPastGoal(300)
			entered, stopped := make(chan struct{}), make(chan struct{})
			a.past.login = &pastLogin{fetch: func(ctx context.Context, id string, before int64) (fetchedComments, error) {
				close(entered)
				<-ctx.Done()
				close(stopped)
				return fetchedComments{cacheable: true, rows: []timedComment{pastRow(1)}}, nil
			}}
			p := a.replace(testStream(t), "sm9.mp4", false)
			player := ui.NewTester(a.draw, 800, 500)
			waitFor(t, updates)()
			waitFor(t, entered)
			switch mode {
			case "button":
				chooseMenu(t, player, commentMenu)
				click(t, commentView(t, a, player), "更新をキャンセル")
			case "offline":
				a.setOffline(true)
			case "switch":
				a.replace(testStream(t), "next.mp4", false)
			case "goal":
				a.setPastGoal(100)
			case "off":
				a.setPastGoal(0)
			case "logout":
				a.endPastLogin(nil)
			case "close":
				a.close()
			}
			waitFor(t, stopped)
			if p.pending != nil {
				t.Fatal("job remains")
			}
			if mode == "button" && (len(p.cues) != 1 || !p.stream.Playing()) {
				t.Fatal("cleared live cues")
			}
			if (mode == "off" || mode == "offline" || mode == "logout" || mode == "close") && a.past.login != nil {
				t.Fatal("login retained")
			}
			if _, err := s.read("sm9"); err == nil {
				t.Fatal("wrote canceled data")
			}
		})
	}
}

func pastRow(i int) timedComment {
	return timedComment{Body: fmt.Sprintf("row%d", i), VposMs: 1000, origin: &commentOrigin{
		Key: fmt.Sprintf("%064x", i), PostedAt: time.Unix(1700000000+int64(i), 0).UTC(), main: true}}
}

func TestPastBoundAndOverlap(t *testing.T) {
	s := testHistoryStore(t)
	seed := []timedComment{pastRow(600), pastRow(0)}
	seed[1].origin.main = false // earlier owner post must not move the cutoff
	var page []timedComment
	for i := 1; i <= 500; i++ {
		page = append(page, pastRow(i))
	}
	if _, _, err := s.lookup(t.Context(), "sm9", page[:50], nil, &commentWrites{}); err != nil {
		t.Fatal(err)
	}
	calls := 0
	request := func() pastRequest {
		return pastRequest{goal: 100, guard: &pastGuard{}, fetch: func(ctx context.Context, id string, before int64) (fetchedComments, error) {
			calls++
			if before != 1700000601 {
				t.Fatal("owner post moved cutoff")
			}
			if deadline, ok := ctx.Deadline(); !ok || time.Until(deadline) > 25*time.Second {
				t.Fatal("unbounded")
			}
			return fetchedComments{rows: append(page, pastRow(601), pastRow(500)), cacheable: true}, nil
		}}
	}
	r := request()
	rows, err := r.collect(t.Context(), s, "sm9", seed, &commentWrites{})
	if err != nil || len(rows) != 102 || r.added != 50 || r.cached != 50 || calls != 1 {
		t.Fatalf("bounded goal %+v %d %v", r, len(rows), err)
	}
	raw := historyBytes(t, s)
	if !bytes.Contains(raw, []byte("row500")) || bytes.Contains(raw, []byte("row450")) || bytes.Contains(raw, []byte("row601")) {
		t.Fatal("wrong date selection")
	}
	r = request()
	if _, err = r.collect(t.Context(), s, "sm9", seed, &commentWrites{}); err != nil || calls != 1 || r.cached != 100 || !bytes.Equal(raw, historyBytes(t, s)) {
		t.Fatal("refetched complete history")
	}
}

func TestPastFailuresAndBudget(t *testing.T) {
	s := testHistoryStore(t)
	seed := []timedComment{pastRow(3)}
	if _, _, err := s.lookup(t.Context(), "sm9", []timedComment{pastRow(1)}, nil, &commentWrites{}); err != nil {
		t.Fatal(err)
	}
	raw := historyBytes(t, s)
	for _, tc := range []struct {
		name          string
		page          fetchedComments
		failure, want error
	}{
		{"denied", fetchedComments{}, errPastRefused, errPastRefused},
		{"login", fetchedComments{}, errPastLogin, errPastLogin},
		{"timeout", fetchedComments{}, context.DeadlineExceeded, context.DeadlineExceeded},
		{"rate", fetchedComments{}, errPastLimit, errPastLimit},
		{"partial", fetchedComments{rows: []timedComment{pastRow(2)}}, nil, errHistoryIncomplete},
		{"missing time", fetchedComments{rows: []timedComment{pastRow(2), {}}, cacheable: true}, nil, errHistoryIncomplete},
		{"empty", fetchedComments{cacheable: true}, nil, errPastEmpty},
		{"duplicate", fetchedComments{rows: []timedComment{pastRow(1), pastRow(3)}, cacheable: true}, nil, errPastEmpty},
	} {
		t.Run(tc.name, func(t *testing.T) {
			calls := 0
			r := pastRequest{goal: 100, guard: &pastGuard{}, fetch: func(context.Context, string, int64) (fetchedComments, error) { calls++; return tc.page, tc.failure }}
			_, err := r.collect(t.Context(), s, "sm9", seed, &commentWrites{})
			if !errors.Is(err, tc.want) || r.added != 0 || !bytes.Equal(raw, historyBytes(t, s)) {
				t.Fatalf("failure: %v", err)
			}
			if tc.want != errPastEmpty && r.guard.reserve("sm10") != errPastStopped {
				t.Fatal("continued after failure")
			}
			if r.guard.reserve("sm9") == nil || calls != 1 {
				t.Fatal("retry")
			}
		})
	}
	g := &pastGuard{}
	if g.reserve("sm9") != nil || g.reserve("sm9") != errPastRepeat || g.reserve("sm10") != errPastWait {
		t.Fatal("budget")
	}
}

func TestPastStorageLimitAndConflict(t *testing.T) {
	s := testHistoryStore(t)
	seed := []timedComment{pastRow(1)}
	full := make([]timedComment, nativeCommentLimit)
	for i := range full {
		full[i] = pastRow(i + 1)
	}
	if _, _, err := s.lookup(t.Context(), "sm9", full, nil, &commentWrites{}); err != nil {
		t.Fatal(err)
	}
	raw := historyBytes(t, s)
	r := pastRequest{goal: 100, guard: &pastGuard{}, fetch: func(context.Context, string, int64) (fetchedComments, error) {
		t.Fatal("network request at storage limit")
		return fetchedComments{}, nil
	}}
	if _, err := r.collect(t.Context(), s, "sm9", seed, &commentWrites{}); !errors.Is(err, errHistoryLimit) || !bytes.Equal(raw, historyBytes(t, s)) {
		t.Fatal("rewrote full history")
	}
	s = testHistoryStore(t)
	r.goal = 1
	r.fetch = func(ctx context.Context, id string, before int64) (fetchedComments, error) {
		if _, _, err := s.lookup(ctx, id, []timedComment{pastRow(4)}, nil, &commentWrites{}); err != nil {
			t.Fatal(err)
		}
		return fetchedComments{rows: []timedComment{pastRow(0)}, cacheable: true}, nil
	}
	if _, err := r.collect(t.Context(), s, "sm9", seed, &commentWrites{}); !errors.Is(err, errHistoryChanged) || r.added != 0 {
		t.Fatalf("missed race: %v", err)
	}
	old, err := s.read("sm9")
	if err != nil || len(old.rows) != 1 || old.rows[0].Body != "row4" {
		t.Fatal("lost other player's update")
	}
}

func TestPastBrowserBoundary(t *testing.T) {
	for _, url := range []string{"https://account.nicovideo.jp/login", watchHome} {
		if pastLoginHost(url) == "" {
			t.Fatal("blocked official login")
		}
	}
	for _, url := range []string{"http://www.nicovideo.jp/", "https://www.nicovideo.jp/watch/sm9", "https://www.nicovideo.jp:444/", "https://other@example.org/", "https://name@account.nicovideo.jp/login", "https://www.nicovideo.jp.example.org/"} {
		if pastLoginHost(url) != "" {
			t.Fatal("allowed external or non-login navigation")
		}
	}
	for status, want := range map[string]error{"login": errPastLogin, "refused": errPastRefused, "limit": errPastLimit, "timeout": context.DeadlineExceeded, "ready": errInvalidStreamJSON, "other": errInvalidStreamJSON} {
		eval := pastEval(func(context.Context, string) (any, error) { return status, nil })
		if _, err := eval.request(t.Context(), "sm9", 100, posterKey{}); !errors.Is(err, want) {
			t.Fatal(status, err)
		}
	}
	ctx, cancel := context.WithCancel(t.Context())
	defer cancel()
	calls := 0
	eval := pastEval(func(ctx context.Context, code string) (any, error) {
		calls++
		if calls == 1 {
			cancel()
		} else if ctx.Err() != nil || !strings.HasSuffix(code, "]?.abort()") {
			t.Error("browser fetch not aborted")
		}
		return nil, nil
	})
	if _, err := eval.request(ctx, "sm9", 100, posterKey{}); !errors.Is(err, context.Canceled) || calls != 2 {
		t.Fatal("cancel")
	}
}

func TestPastLoginEventsNoPolling(t *testing.T) {
	a, updates, _ := pastPlayer(t)
	a.setPastGoal(300) // saved setting alone cannot prove login
	p := a.replace(testStream(t), "sm9.mp4", false)
	player := ui.NewTester(a.draw, 800, 500)
	waitFor(t, updates)()
	assertLabel := func(label string) {
		t.Helper()
		player.Frame()
		id, ok := player.Access("sm9")
		status, found := player.AccessByRole(ui.RoleStatus, label)
		if !ok || !found || status.Focusable || status.Bounds.X <= id.Bounds.X || status.Bounds.Y >= id.Bounds.Y+id.Bounds.H ||
			player.HasText("ニコニコ公式ログイン") || player.HasText("ログイン状態を再確認") {
			t.Fatalf("missing passive status next to ID: %q / %+v", player.Texts(), status)
		}
	}
	assertLabel("未ログイン")
	calls := 0
	next := "ready"
	s := &pastLogin{eval: func(_ context.Context, code string) (any, error) {
		calls++
		if !strings.Contains(code, `("",0,"niconeon_`) {
			t.Error("unexpected media request")
		}
		return next, nil
	}}
	a.past.login = s
	assertLabel("ログイン操作中")
	a.checkPastLogin(s)
	assertLabel("ログイン確認中…")
	waitFor(t, updates)()
	assertLabel("ログイン済み")
	chooseMenu(t, player, "設定")
	editor := ui.NewTester(a.drawSettingsWindow, 640, 1000)
	for range 8 {
		player.Advance(10 * time.Minute)
		player.Frame()
		editor.Frame()
	}
	if calls != 1 || p.pending != nil {
		t.Fatal("redraw or elapsed time polled login")
	}
	next = "network"
	click(t, editor, "ログイン状態を再確認")
	assertLabel("ログイン確認中…")
	waitFor(t, updates)()
	assertLabel("ログイン状態不明")
	if a.past.login != nil || calls != 2 {
		t.Fatal("automatically reopened or polled login")
	}
	a.endPastLogin(nil)
	assertLabel("ログイン未確認")
	a.setPastGoal(0)
	assertLabel("未ログイン")
}

func TestPastStaleLoginAndExpiredWatch(t *testing.T) {
	a, updates, _ := pastPlayer(t)
	s := &pastLogin{eval: func(context.Context, string) (any, error) { return "ready", nil }}
	a.past.login = s
	a.checkPastLogin(s)
	stale := waitFor(t, updates)
	a.endPastLogin(nil)
	stale()
	if a.past.login != nil || a.loginLabel() != "未ログイン" {
		t.Fatal("late login restored a closed session")
	}
	a.setPastGoal(100)
	a.past.login = &pastLogin{fetch: func(context.Context, string, int64) (fetchedComments, error) {
		return fetchedComments{}, errPastLogin
	}}
	p := a.replace(testStream(t), "sm9.mp4", false)
	player := ui.NewTester(a.draw, 800, 500)
	waitFor(t, updates)()
	waitFor(t, updates)()
	player.Frame()
	if !player.HasText("未ログイン") || a.past.login != nil || !a.past.guard.isStopped() || len(p.cues) != 1 || !p.stream.Playing() {
		t.Fatal("expired signed watch retained login, reopened the prompt or interrupted playback")
	}
}

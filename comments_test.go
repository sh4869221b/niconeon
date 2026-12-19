package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"strings"
	"testing"
	"testing/iotest"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

type transportFunc func(*http.Request) (*http.Response, error)

func (f transportFunc) RoundTrip(r *http.Request) (*http.Response, error) { return f(r) }

type observedBody struct {
	io.Reader
	closed bool
}

func (b *observedBody) Close() error { b.closed = true; return nil }

func response(code int, data string) *http.Response {
	return &http.Response{StatusCode: code, Header: make(http.Header), ContentLength: int64(len(data)),
		Body: &observedBody{Reader: strings.NewReader(data)}}
}

const (
	testWatch   = `{"meta":{"status":200},"data":{"video":{"id":"sm9"},"comment":{"nvComment":{"server":"https://public.nvcomment.nicovideo.jp/","threadKey":"synthetic","params":{"targets":[{"id":"1","fork":"main"},{"id":"1","fork":"owner"}],"language":"en-us"}}}}}`
	testThreads = `{"meta":{"status":200},"data":{"threads":[{"id":"1","fork":"main","comments":[{"vposMs":2000,"body":"遅い","commands":["ue","red"]},{"vposMs":500,"body":"早い","userId":"ignored"},{"vposMs":-1,"body":"除外"}]},{"id":"1","fork":"owner","comments":[{"vposMs":500,"body":"同時","commands":["cyan"]},{"vposMs":3000,"body":"  "},{"vposMs":86400001,"body":"除外"}]}]}}`
)

func TestPublicComments(t *testing.T) {
	var requests int
	watch, threads := response(200, testWatch), response(200, testThreads)
	watch.Header.Set("Set-Cookie", "test=ignore; Domain=nicovideo.jp; Path=/")
	threads.ContentLength = -1
	source := commentSource{transport: transportFunc(func(r *http.Request) (*http.Response, error) {
		requests++
		if r.Header.Get("Cookie") != "" || r.Header.Get("Authorization") != "" ||
			r.Header.Get("X-Frontend-ID") != "6" || r.Header.Get("X-Niconico-Language") != "ja-jp" ||
			r.Header.Get("Origin") != "https://www.nicovideo.jp" {
			t.Fatal("unexpected guest headers")
		}
		switch requests {
		case 1:
			if r.Method != "GET" || r.URL.Scheme != "https" || r.URL.Host != "www.nicovideo.jp" ||
				r.URL.Path != "/api/watch/v3_guest/sm9" || len(r.URL.Query()) != 1 || r.URL.Query().Get("actionTrackId") == "" {
				t.Fatal("wrong guest watch request")
			}
			res := *watch
			return &res, nil
		case 2:
			if r.Method != "POST" || r.URL.String() != "https://public.nvcomment.nicovideo.jp/v1/threads" ||
				r.Header.Get("Content-Type") != "text/plain;charset=UTF-8" || r.Header.Get("X-Client-Os-Type") != "others" {
				t.Fatal("wrong comment endpoint")
			}
			var body struct {
				ThreadKey string
				Params    struct {
					Language string
					Targets  []struct{ ID, Fork string }
				}
			}
			if err := json.NewDecoder(r.Body).Decode(&body); err != nil || body.ThreadKey != "synthetic" ||
				body.Params.Language != "ja-jp" || len(body.Params.Targets) != 2 || body.Params.Targets[0].ID != "1" {
				t.Fatal("invalid guest comment payload")
			}
			res := *threads
			return &res, nil
		default:
			t.Fatal("unexpected extra request")
			return nil, nil
		}
	})}
	result, err := source.fetch(t.Context(), "sm9")
	cues := makeDanmakuCues(result.rows)
	if err != nil || !result.cacheable || requests != 2 || !watch.Body.(*observedBody).closed || !threads.Body.(*observedBody).closed {
		t.Fatalf("got %d requests, %v", requests, err)
	}
	if len(cues) != 3 || cues[0].Body != "早い" || cues[0].Start != -500 || cues[1].Body != "同時" ||
		cues[1].Style.RGB != 0xffff || cues[2].Body != "遅い" || cues[2].Style.Position != topComment || cues[2].Start != 2000 {
		t.Fatal("wrong order, timestamps or retained styles")
	}
}

// Exercise the entire guest path through the player without contacting a
// server. Delay UI delivery until the user has sought and paused the file.
func TestGuestOverlayUsesCurrentPlaybackTime(t *testing.T) {
	app := newApplication()
	defer app.close()
	updates := make(chan func(), 1)
	app.post = func(f func()) { updates <- f }
	app.fetch = (commentSource{transport: transportFunc(func(r *http.Request) (*http.Response, error) {
		switch r.URL.Path {
		case "/api/watch/v3_guest/sm9":
			return response(200, testWatch), nil
		case "/v1/threads":
			return response(200, testThreads), nil
		default:
			return response(404, ""), nil
		}
	})}).fetch
	app.replace(testStream(t), "試験 [sm9].mp4", false)
	p := app.current
	view := ui.NewTesterWith(app.draw, 800, 500, ui.TesterOptions{Now: time.Unix(1, 0)})
	deliver := waitFor(t, updates)
	p.toggle()
	p.seek(4200 * time.Millisecond)
	view.Frame()
	deliver()
	view.Frame()
	if !p.stream.Paused() || p.danmaku.Last != 4200 || len(p.danmaku.Active) != 1 ||
		p.danmaku.Active[0].Body != "遅い" || !view.HasText("コメント 3 件") {
		t.Fatalf("late result at pause: %v %d %+v", p.notice, p.danmaku.Last, p.danmaku.Active)
	}
	p.seek(750 * time.Millisecond)
	p.setRate(2)
	p.toggle()
	view.Frame()
	view.Advance(750 * time.Millisecond)
	view.Frame()
	if p.danmaku.Last != 2250 || len(p.danmaku.Active) != 3 || p.danmaku.Active[1].Body != "同時" {
		t.Fatalf("2× after backward seek: %d %+v", p.danmaku.Last, p.danmaku.Active)
	}
}

func TestCommentsFailClosed(t *testing.T) {
	for _, tc := range []struct {
		name          string
		first, second *http.Response
		want          error
	}{
		{"bad video", response(200, strings.Replace(testWatch, "sm9", "sm10", 1)), nil, errInvalidStreamJSON},
		{"duplicate video", response(200, strings.Replace(testWatch, `"id":"sm9"`, `"id":"sm10","ID":"sm9"`, 1)), nil, errInvalidStreamJSON},
		{"no targets", response(200, strings.Replace(testWatch, `"targets"`, `"other"`, 1)), nil, errNoThread},
		{"duplicate target", response(200, strings.Replace(testWatch, "owner", "main", 1)), nil, errNoThread},
		{"partial watch", response(206, testWatch), nil, nil},
		{"partial threads", response(200, testWatch), response(206, testThreads), nil},
		{"invalid host", response(200, strings.Replace(testWatch, ".jp/", ".jp.example.invalid/", 1)), nil, errNoThread},
		{"plain HTTP", response(200, strings.Replace(testWatch, "https", "http", 1)), nil, errNoThread},
		{"query", response(200, strings.Replace(testWatch, ".jp/", ".jp/?key=x", 1)), nil, errNoThread},
		{"port", response(200, strings.Replace(testWatch, ".jp/", ".jp:444/", 1)), nil, errNoThread},
		{"no key", response(200, strings.Replace(testWatch, "synthetic", "", 1)), nil, errNoThread},
		{"no video", response(200, "{}"), nil, errInvalidStreamJSON},
		{"watch status", response(200, strings.Replace(testWatch, "200", "403", 1)), nil, errInvalidStreamJSON},
		{"watch blocked", response(403, ""), nil, nil},
		{"watch redirect", response(302, ""), nil, nil},
		{"threads redirect", response(200, testWatch), response(307, ""), nil},
		{"threads busy", response(200, testWatch), response(503, ""), nil},
		{"bad status", response(200, testWatch), response(200, strings.Replace(testThreads, "200", "403", 1)), errInvalidStreamJSON},
		{"no threads", response(200, testWatch), response(200, `{"meta":{"status":200},"data":{}}`), errInvalidStreamJSON},
		{"null threads", response(200, testWatch), response(200, `{"meta":{"status":200},"data":{"threads":null}}`), errInvalidStreamJSON},
		{"bad field", response(200, testWatch), response(200, strings.Replace(testThreads, `"早い"`, "nullx", 1)), errInvalidStreamJSON},
		{"duplicate array", response(200, testWatch), response(200, `{"meta":{"status":200},"data":{"threads":[],"threads":[]}}`), errInvalidStreamJSON},
		{"bad end", response(200, testWatch), response(200, testThreads+" trailing"), errInvalidStreamJSON},
	} {
		t.Run(tc.name, func(t *testing.T) {
			queue := []*http.Response{tc.first}
			if tc.second != nil {
				queue = append(queue, tc.second)
			}
			requests := 0
			source := commentSource{transport: transportFunc(func(r *http.Request) (*http.Response, error) {
				if requests >= len(queue) {
					t.Fatal("followed redirect or made extra request")
				}
				res := *queue[requests]
				requests++
				res.Header.Set("Location", "https://example.invalid/")
				return &res, nil
			})}
			result, err := source.fetch(t.Context(), "sm9")
			if err == nil || (tc.want != nil && !errors.Is(err, tc.want)) || result.cacheable || result.rows != nil || requests != len(queue) {
				t.Fatalf("requests=%d, error=%v, rows=%d", requests, err, len(result.rows))
			}
			for _, res := range queue {
				if !res.Body.(*observedBody).closed {
					t.Fatal("body left open")
				}
			}
		})
	}
}

func TestFetchCancellation(t *testing.T) {
	for _, phase := range []string{"GET", "POST"} {
		t.Run(phase, func(t *testing.T) {
			ctx, cancel := context.WithCancel(t.Context())
			defer cancel()
			started := make(chan struct{})
			result := make(chan error, 1)
			source := commentSource{transport: transportFunc(func(r *http.Request) (*http.Response, error) {
				if r.Method != phase {
					return response(200, testWatch), nil
				}
				close(started)
				<-r.Context().Done()
				return nil, r.Context().Err()
			})}
			go func() { _, err := source.fetch(ctx, "sm9"); result <- err }()
			select {
			case <-started:
				cancel()
			case <-time.After(5 * time.Second):
				t.Fatal("request did not start")
			}
			select {
			case err := <-result:
				if !errors.Is(err, context.Canceled) {
					t.Fatalf("got %v", err)
				}
			case <-time.After(5 * time.Second):
				t.Fatal("request not cancelled")
			}
		})
	}
}

func TestCommentsReadLimits(t *testing.T) {
	var targets strings.Builder
	targets.WriteByte('[')
	for i := range nativeCommentLimit + 1 {
		if i != 0 {
			targets.WriteByte(',')
		}
		fmt.Fprintf(&targets, `{"id":"%d","fork":"main"}`, i+1)
	}
	targets.WriteByte(']')
	if _, err := threadTargets(json.RawMessage(targets.String())); !errors.Is(err, errNoThread) {
		t.Fatal("accepted excessive thread metadata")
	}
	for _, length := range []int64{-1, 4, int64(len(testThreads))} {
		blocks, err := readCommentBlocks(iotest.HalfReader(strings.NewReader(testThreads)), length)
		if err != nil {
			t.Fatal(err)
		}
		if result, err := blocks.decode(nil, "sm9", posterKey{}); err != nil || len(result.rows) != 3 {
			t.Fatalf("chunked decode: %v, rows=%d", err, len(result.rows))
		}
		broken := io.MultiReader(strings.NewReader(testThreads), iotest.ErrReader(io.ErrUnexpectedEOF))
		if _, err := readCommentBlocks(broken, length); err == nil {
			t.Fatal("accepted incomplete response")
		}
	}
	if _, err := readCommentBlocks(strings.NewReader(strings.Repeat("x", streamResponseLimit+1)), -1); err == nil {
		t.Fatal("accepted oversized response")
	}
	for i := 0; i <= len(testThreads); i++ {
		result, err := (commentBlocks{[]byte(testThreads[:i]), []byte(testThreads[i:])}).decode(nil, "sm9", posterKey{})
		if err != nil || len(result.rows) != 3 {
			t.Fatalf("split at byte %d: %v", i, err)
		}
	}
	var b strings.Builder
	b.WriteString(`{"meta":{"status":200},"data":{"threads":[{"id":"1","fork":"main","comments":[`)
	for i := 0; i < nativeCommentLimit+10; i++ {
		if i > 0 {
			b.WriteByte(',')
		}
		fmt.Fprintf(&b, `{"vposMs":%d,"body":"%d","commands":["ue"]}`, (nativeCommentLimit-i+10)%99, i)
	}
	b.WriteString(`]}]}}`)
	expected := map[threadTarget]bool{{"1", "main"}: true}
	result, err := (commentBlocks{[]byte(b.String())}).decode(expected, "sm9", posterKey{})
	rows := result.rows
	if err != nil || len(rows) != nativeCommentLimit || result.cacheable {
		t.Fatalf("row limit %d, %v", len(rows), err)
	}
	sortCommentRows(rows)
	for i := 1; i < len(rows); i++ {
		if rows[i-1].VposMs > rows[i].VposMs {
			t.Fatalf("unsorted at %d", i)
		}
	}
}

func TestNoRequestForInvalidID(t *testing.T) {
	source := commentSource{transport: transportFunc(func(*http.Request) (*http.Response, error) { t.Fatal("invalid ID left device"); return nil, nil })}
	for _, id := range []string{"", "sm9?x", "http://example.invalid", "sm9/../../sm10", "12345", "sm01"} {
		if _, err := source.fetch(t.Context(), id); !errors.Is(err, errInvalidID) {
			t.Errorf("%q: %v", id, err)
		}
	}
}

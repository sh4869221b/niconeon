package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"strconv"
	"time"
)

// Adapted from Niconico Desktop MyGo's guest watch and comment requests.
// This client has no cookie jar, media session or redirect path.
const (
	watchHome           = "https://www.nicovideo.jp/"
	streamResponseLimit = 8 << 20
)

var (
	errInvalidStreamJSON = errors.New("コメント情報の形式が正しくありません")
	errStreamRead        = errors.New("コメント情報を読み取れませんでした")
	errNoThread          = errors.New("公開コメントの情報がありません")
)

type streamEnvelope[T any] struct {
	Meta struct{ Status int }
	Data T
}

func (out *streamEnvelope[T]) result() (T, error) {
	if out.Meta.Status < 200 || out.Meta.Status >= 300 {
		var zero T
		return zero, errInvalidStreamJSON
	}
	return out.Data, nil
}

type watchData struct {
	Video   struct{ ID string }
	Comment struct {
		NVComment struct {
			Server, ThreadKey string
			Params            map[string]json.RawMessage
		}
	}
}

// commentSource exists to let the tests exercise both real HTTP requests
// with a synthetic transport, without overriding any process-wide client.
type commentSource struct{ transport http.RoundTripper }

func (s commentSource) request(ctx context.Context, target string, payload any) (*http.Response, error) {
	method := http.MethodGet
	var body io.Reader
	if payload != nil {
		raw, err := json.Marshal(payload)
		if err != nil {
			return nil, errInvalidStreamJSON
		}
		method, body = http.MethodPost, bytes.NewReader(raw)
	}
	req, err := http.NewRequestWithContext(ctx, method, target, body)
	if err != nil {
		return nil, errInvalidStreamJSON
	}
	req.Header.Set("Accept", "*/*")
	req.Header.Set("Accept-Language", "ja-JP,ja;q=0.9")
	req.Header.Set("X-Niconico-Language", "ja-jp")
	req.Header.Set("X-Frontend-ID", "6")
	req.Header.Set("X-Frontend-Version", "0")
	req.Header.Set("Referer", watchHome)
	req.Header.Set("Origin", "https://www.nicovideo.jp")
	req.Header.Set("User-Agent", "NiconeonMyGo/local-player")
	if body != nil {
		req.Header.Set("Content-Type", "text/plain;charset=UTF-8")
		req.Header.Set("X-Client-Os-Type", "others")
	}
	client := &http.Client{
		Transport:     s.transport,
		Timeout:       15 * time.Second,
		CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
	}
	res, err := client.Do(req)
	if err != nil {
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		return nil, errors.New("ニコニコと通信できませんでした")
	}
	if res.StatusCode < 200 || res.StatusCode >= 300 {
		res.Body.Close()
		return nil, fmt.Errorf("コメントを取得できませんでした（HTTP %d）", res.StatusCode)
	}
	return res, nil
}

func (s commentSource) watch(ctx context.Context, id string) (watchData, error) {
	if !validID.MatchString(id) {
		return watchData{}, errInvalidID
	}
	q := url.Values{"actionTrackId": {"AAAAAAAAAA_" + strconv.FormatInt(time.Now().UnixMilli(), 10)}}
	res, err := s.request(ctx, watchHome+"api/watch/v3_guest/"+id+"?"+q.Encode(), nil)
	if err != nil {
		return watchData{}, err
	}
	defer res.Body.Close()
	data, err := readBounded(res.Body, res.ContentLength, streamResponseLimit)
	if ctx.Err() != nil {
		return watchData{}, ctx.Err()
	}
	if err != nil || len(data) > streamResponseLimit {
		return watchData{}, errStreamRead
	}
	var out streamEnvelope[watchData]
	if json.Unmarshal(data, &out) != nil || out.Data.Video.ID != id {
		return watchData{}, errInvalidStreamJSON
	}
	return out.result()
}

func (s commentSource) fetch(ctx context.Context, id string) ([]danmakuCue, error) {
	w, err := s.watch(ctx, id)
	if err != nil {
		return nil, err
	}
	n := w.Comment.NVComment
	u, err := url.Parse(n.Server)
	if err != nil || u.Scheme != "https" || u.User != nil || u.RawQuery != "" || u.ForceQuery || u.Fragment != "" ||
		(u.EscapedPath() != "" && u.EscapedPath() != "/") ||
		(u.Host != "public.nvcomment.nicovideo.jp" && u.Host != "nvcomment.nicovideo.jp" && u.Host != "nv-comment.nicovideo.jp") ||
		len(n.Params) == 0 || n.ThreadKey == "" {
		return nil, errNoThread
	}
	n.Params["language"] = json.RawMessage(`"ja-jp"`)
	u.Path = "/v1/threads"
	payload := map[string]any{"params": n.Params, "threadKey": n.ThreadKey, "additionals": map[string]any{}}
	if ctx.Err() != nil {
		return nil, ctx.Err()
	}
	res, err := s.request(ctx, u.String(), payload)
	if err != nil {
		return nil, err
	}
	blocks, err := readCommentBlocks(res.Body, res.ContentLength)
	res.Body.Close()
	if ctx.Err() != nil {
		return nil, ctx.Err()
	}
	if err != nil {
		return nil, err
	}
	rows, err := blocks.decode()
	if err != nil {
		return nil, err
	}
	if ctx.Err() != nil {
		return nil, ctx.Err()
	}
	sortCommentRows(rows)
	return makeDanmakuCues(rows), nil
}

package main

import (
	"bytes"
	"context"
	"encoding/json"
	"encoding/json/jsontext"
	jsonv2 "encoding/json/v2"
	"errors"
	"fmt"
	"net/http"
	"net/url"
	"strconv"
	"time"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconico-mygo-shared/bounded"
	"github.com/sh4869221b/niconico-mygo-shared/comment"
)

const streamResponseLimit = comment.ResponseLimit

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
	if out.Meta.Status != http.StatusOK {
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
type commentSource struct {
	transport http.RoundTripper
	key       posterKey
}

// Keep the player notices and the invalid-document classification specific
// to comments. Thumbnail requests share just the guest HTTP policy.
func (s commentSource) open(ctx context.Context, target string, payload []byte) (*http.Response, error) {
	res, err := openGuestResponse(ctx, s.transport, target, payload)
	if status, ok := err.(guestStatusError); ok {
		return nil, fmt.Errorf("コメントを取得できませんでした（%s）", status)
	}
	if errors.Is(err, errInvalidGuestExchange) {
		return nil, errInvalidStreamJSON
	}
	return res, err
}

func (s commentSource) watch(ctx context.Context, id string) (watchData, error) {
	if !mediafile.ValidID(id) {
		return watchData{}, errInvalidID
	}
	q := url.Values{"actionTrackId": {"AAAAAAAAAA_" + strconv.FormatInt(time.Now().UnixMilli(), 10)}}
	res, err := s.open(ctx, watchHome+"api/watch/v3_guest/"+id+"?"+q.Encode(), nil)
	if err != nil {
		return watchData{}, err
	}
	defer res.Body.Close()
	data, err := bounded.Read(res.Body, res.ContentLength, streamResponseLimit)
	if ctx.Err() != nil {
		return watchData{}, ctx.Err()
	}
	if err != nil || len(data) > streamResponseLimit {
		return watchData{}, errStreamRead
	}
	var out streamEnvelope[watchData]
	if jsonv2.Unmarshal(data, &out, guestJSON) != nil || out.Data.Video.ID != id {
		return watchData{}, errInvalidStreamJSON
	}
	return out.result()
}

// Keep the existing field name matching, but reject ambiguous duplicate
// members and malformed UTF-8 before treating a response as authoritative.
var guestJSON = jsonv2.JoinOptions(jsonv2.MatchCaseInsensitiveNames(true), json.MatchCaseSensitiveDelimiter(true))

type threadTarget struct{ ID, Fork string }

// Read targets one at a time. Even malformed watch metadata made of
// millions of tiny elements must fit the same retention limit as rows.
func threadTargets(raw json.RawMessage) (map[threadTarget]bool, error) {
	d := jsontext.NewDecoder(bytes.NewReader(raw))
	targets := make(map[threadTarget]bool)
	var seen bool
	err := commentArray(d, &seen, func() error {
		var t threadTarget
		if len(targets) >= nativeCommentLimit || jsonv2.UnmarshalDecode(d, &t, guestJSON) != nil ||
			t.ID == "" || t.Fork == "" || targets[t] {
			return errNoThread
		}
		targets[t] = true
		return nil
	})
	if err != nil || len(targets) == 0 {
		return nil, errNoThread
	}
	return targets, nil
}

// A partial guest response can still supply live cues. Only a complete,
// verified response may replace a previous snapshot, even at zero rows.
type fetchedComments struct {
	rows      []timedComment
	cacheable bool
}

func (s commentSource) fetch(ctx context.Context, id string) (fetchedComments, error) {
	w, err := s.watch(ctx, id)
	if err != nil {
		return fetchedComments{}, err
	}
	n := w.Comment.NVComment
	u, err := url.Parse(n.Server)
	if err != nil || u.Scheme != "https" || u.User != nil || u.RawQuery != "" || u.ForceQuery || u.Fragment != "" ||
		(u.EscapedPath() != "" && u.EscapedPath() != "/") ||
		(u.Host != "public.nvcomment.nicovideo.jp" && u.Host != "nvcomment.nicovideo.jp" && u.Host != "nv-comment.nicovideo.jp") ||
		len(n.Params) == 0 || n.ThreadKey == "" {
		return fetchedComments{}, errNoThread
	}
	expected, err := threadTargets(n.Params["targets"])
	if err != nil {
		return fetchedComments{}, err
	}
	n.Params["language"] = json.RawMessage(`"ja-jp"`)
	u.Path = "/v1/threads"
	payload := map[string]any{"params": n.Params, "threadKey": n.ThreadKey, "additionals": map[string]any{}}
	if ctx.Err() != nil {
		return fetchedComments{}, ctx.Err()
	}
	raw, err := json.Marshal(payload)
	if err != nil {
		return fetchedComments{}, errInvalidStreamJSON
	}
	res, err := s.open(ctx, u.String(), raw)
	if err != nil {
		return fetchedComments{}, err
	}
	blocks, err := readCommentBlocks(res.Body, res.ContentLength)
	res.Body.Close()
	if ctx.Err() != nil {
		return fetchedComments{}, ctx.Err()
	}
	if err != nil {
		return fetchedComments{}, err
	}
	result, err := blocks.decode(expected, id, s.key)
	if err != nil {
		return fetchedComments{}, err
	}
	if ctx.Err() != nil {
		return fetchedComments{}, ctx.Err()
	}
	// A partial response still wins if it supplies usable comments. Only
	// a complete response can establish that there really are none.
	if len(result.rows) == 0 && !result.cacheable {
		return fetchedComments{}, errInvalidStreamJSON
	}
	sortCommentRows(result.rows)
	return result, nil
}

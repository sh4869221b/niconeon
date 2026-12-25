package main

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"io"
	"net/http"
	"time"
)

const watchHome = "https://www.nicovideo.jp/"

var errInvalidGuestExchange = errors.New("invalid guest request or partial response")

// A status is useful to the comments UI. The thumbnail loader only needs
// to know that there is no complete public response to decode.
type guestStatusError int

func (status guestStatusError) Error() string { return fmt.Sprintf("HTTP %d", int(status)) }

// The guest comment and thumbnail endpoints share this transport policy.
// No cookie jar, account session or redirects. Callers select the target,
// encode any POST body and bound and decode the response themselves.
func openGuestResponse(ctx context.Context, transport http.RoundTripper, target string, payload []byte) (*http.Response, error) {
	method := http.MethodGet
	var body io.Reader
	if payload != nil {
		method, body = http.MethodPost, bytes.NewReader(payload)
	}
	req, err := http.NewRequestWithContext(ctx, method, target, body)
	if err != nil {
		return nil, errInvalidGuestExchange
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
		Transport:     transport,
		Timeout:       15 * time.Second,
		CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
	}
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	res, err := client.Do(req)
	if err != nil {
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		if errors.Is(err, context.Canceled) {
			return nil, context.Canceled
		}
		return nil, errors.New("ニコニコと通信できませんでした")
	}
	if res.StatusCode != http.StatusOK {
		res.Body.Close()
		return nil, guestStatusError(res.StatusCode)
	}
	if res.Header.Get("Content-Range") != "" {
		res.Body.Close()
		return nil, errInvalidGuestExchange
	}
	return res, nil
}

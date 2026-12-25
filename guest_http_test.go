package main

import (
	"errors"
	"net/http"
	"testing"
)

func TestGuestResponseFailuresByConsumer(t *testing.T) {
	for _, tc := range []struct {
		name   string
		status int
		header string
		cause  error
		notice string
	}{
		{"unavailable", 503, "", guestStatusError(503), "コメントを取得できませんでした（HTTP 503）"},
		{"partial status", 206, "bytes 0-9/100", guestStatusError(206), "コメントを取得できませんでした（HTTP 206）"},
		{"partial body", 200, "bytes 0-9/100", errInvalidGuestExchange, errInvalidStreamJSON.Error()},
	} {
		t.Run(tc.name, func(t *testing.T) {
			var bodies []*observedBody
			transport := transportFunc(func(*http.Request) (*http.Response, error) {
				res := response(tc.status, "incomplete")
				res.Header.Set("Content-Range", tc.header)
				bodies = append(bodies, res.Body.(*observedBody))
				return res, nil
			})
			if res, err := openGuestResponse(t.Context(), transport, thumbAPI+"sm9", nil); res != nil || !errors.Is(err, tc.cause) {
				t.Fatalf("unexpected HTTP result: %v, %v", res, err)
			}
			source := commentSource{transport: transport}
			if _, err := source.watch(t.Context(), "sm9"); err == nil || err.Error() != tc.notice {
				t.Fatalf("unexpected comment notice: %v", err)
			}
			thumb := thumbnailSource{transport: transport}
			if data := thumb.get(t.Context(), thumbAPI+"sm9", thumbnailLimit); data != nil {
				t.Fatal("thumbnail decoder received an unsuccessful response")
			}
			if len(bodies) != 3 {
				t.Fatalf("requests = %d", len(bodies))
			}
			for _, body := range bodies {
				if !body.closed {
					t.Fatal("response left open")
				}
			}
		})
	}
}

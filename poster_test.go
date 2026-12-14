package main

import (
	"bytes"
	"errors"
	"fmt"
	"slices"
	"strings"
	"testing"
)

// Synthetic strings, including account numbers outside the uint64 range.
// No fixture, failure message or log needs a real viewer's identity.
const (
	testAccount   = "99999999999999999999"
	testAnonymous = "nvc:AAAABBBBCCCCDDDDEEEEFFFF_--"
)

func TestGuestPosterContract(t *testing.T) {
	key := newPosterKey()
	get := func(video, id string, commands ...string) posterToken {
		t.Helper()
		token, err := key.identify(video, id, commands)
		if err != nil {
			t.Fatal("unexpected identification failure")
		}
		return token
	}
	public := get("sm9", testAccount)
	anon := get("sm9", testAnonymous, "184")
	old := strings.TrimPrefix(testAnonymous, "nvc:")
	if !validPosterToken.MatchString(string(public)) || public != get("so10", testAccount) ||
		public == get("sm9", "88888888888888888888") || public == get("sm9", testAccount, "184") ||
		anon == "" || anon != get("sm9", testAnonymous) || anon == get("nm9", testAnonymous) ||
		anon == get("sm9", strings.ToLower(testAnonymous)) || anon == get("sm9", old, "184") ||
		get("sm9", old, "184") == "" || get("sm9", old) != "" || get("", testAnonymous) != "" {
		t.Fatal("lost exact public or video-scoped anonymous equality")
	}
	other, err := newPosterKey().identify("sm9", testAccount, nil)
	if err != nil || other == public || other == "" {
		t.Fatal("reused identity across profile keys")
	}
	for _, id := range []string{"", "0", "012", "+1", " 1", "1 ", "１", testAccount + "1", "anonymous", "unknown", "nvc:", testAnonymous + "x", testAnonymous[:30] + "/"} {
		if get("sm9", id) != "" {
			t.Fatal("guessed an unusable identifier")
		}
	}
}

func TestGuestPosterDecodeAndCache(t *testing.T) {
	key := newPosterKey()
	// All have the same text and time. Neither is an identity.
	var rows []string
	for _, fields := range []string{
		`,"userId":"` + testAccount + `"`, `,"userId":"` + testAccount + `"`,
		`,"userId":"` + testAnonymous + `","commands":["184"]`, `,"commands":["184"],"userId":"` + testAnonymous + `"`,
		"", `,"userId":null`, `,"userId":""`, `,"userId":"unknown"`, `,"userId":123`, `,"userId":["abc"]`,
		`,"userId":{"id":1}`, `,"userId":false`, `,"userId":"` + testAccount + `","commands":["184"]`,
		`,"userId":"` + testAccount + `","USERID":"1"`, `,"userID":"1"`, `,"id":"1","no":123`,
	} {
		rows = append(rows, `{"vposMs":1000,"body":"same"`+fields+`}`)
	}
	threads := guestThreads(strings.Replace(mainThread, liveRow, strings.Join(rows, ","), 1), ownerThread)
	if result, err := syntheticGuest(testWatch, threads)(t.Context(), "sm9"); !errors.Is(err, errPosterData) ||
		result.cacheable || result.rows != nil {
		t.Fatal("missing key silently accepted identifiable rows")
	}
	fetched, err := syntheticGuestWithKey(testWatch, threads, key)(t.Context(), "sm9")
	if err != nil || !fetched.cacheable || len(fetched.rows) != len(rows) {
		t.Fatal("optional author fields changed the accepted comment set")
	}
	first, third := fetched.rows[0].poster, fetched.rows[2].poster
	if first == "" || first != fetched.rows[1].poster || third == "" || third != fetched.rows[3].poster || first == third {
		t.Fatal("mismatched repeated identities")
	}
	for _, row := range fetched.rows[4:] {
		if row.poster != "" {
			t.Fatal("unusable identity acquired a token")
		}
	}
	s := fixtureSnapshot("sm9", 0, "")
	s.rows = fetched.rows
	raw, err := s.encode(key)
	if err != nil || !bytes.Contains(raw, []byte(`"version":2`)) || bytes.Count(raw, []byte(`"poster":`)) != 4 {
		t.Fatal("unexpected v2 schema")
	}
	assertNoPosterIDs(t, raw)
	saved, err := decodeCommentCache("sm9", raw, key)
	if err != nil || !slices.Equal(makeDanmakuCues(saved.rows), makeDanmakuCues(fetched.rows)) {
		t.Fatal("cache changed identities, row order, time or style")
	}
	for _, wrong := range []posterKey{{}, newPosterKey()} {
		if _, err := decodeCommentCache("sm9", raw, wrong); err == nil {
			t.Fatal("read v2 with an absent or foreign key")
		}
	}
	for _, bad := range []string{"", "unknown", string(third), "v" + strings.Repeat("F", 64)} {
		modified := bytes.Replace(raw, []byte(first), []byte(bad), 1)
		if _, err := decodeCommentCache("sm9", modified, key); err == nil {
			t.Fatal("accepted a damaged token or changed row")
		}
	}
	// Never accept or serialize raw identifiers in place of a token.
	s.rows[0].poster = posterToken(testAccount)
	if _, err := s.encode(key); err == nil {
		t.Fatal("serialized a raw identity")
	}
}

func TestPosterListValidation(t *testing.T) {
	entries := make([]posterToken, maxBlockedPosters)
	for i := range entries {
		entries[i] = posterToken(fmt.Sprintf("u%064x", i+1))
	}
	if !validBlockedPosters(entries) || validBlockedPosters(append(entries, "v"+entries[0][1:])) ||
		validBlockedPosters([]posterToken{entries[0], entries[0]}) || validBlockedPosters([]posterToken{""}) ||
		validBlockedPosters([]posterToken{"arbitrary"}) {
		t.Fatal("invalid list validation or limit")
	}
}

func assertNoPosterIDs(t *testing.T, data []byte) {
	t.Helper()
	for _, raw := range []string{testAccount, testAnonymous, strings.TrimPrefix(testAnonymous, "nvc:"), "userId", "threadKey"} {
		if bytes.Contains(data, []byte(raw)) {
			t.Fatal("unexpected identity or guest metadata in persisted data or output")
		}
	}
}

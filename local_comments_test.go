package main

import (
	"context"
	"errors"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
)

const ytComments = "testdata/yt-dlp.comments.json"

func writeComments(t *testing.T, name, data string) string {
	t.Helper()
	path := filepath.Join(t.TempDir(), name)
	if err := os.WriteFile(path, []byte(data), 0600); err != nil {
		t.Fatal(err)
	}
	return path
}

// The fixture is NiconicoIE._get_subtitles output (yt-dlp 484e9d210aa1)
// for two synthetic threads. Compare every cue to the native guest path.
func TestCommentFileMatchesGuest(t *testing.T) {
	data, err := os.ReadFile(ytComments)
	if err != nil {
		t.Fatal(err)
	}
	key := newPosterKey()
	reply := guestThreads(`{"id":"1","fork":"main","comments":`+string(data)+`}`, ownerThread)
	guest, err := syntheticGuestWithKey(testWatch, reply, key)(t.Context(), "sm9")
	if err != nil {
		t.Fatal(err)
	}
	source := commentFileSource{os.Open, key}
	path := writeComments(t, "別名 [SM9].comments.JSON", "\ufeff"+string(data))
	rows, matched, err := source.read(t.Context(), path, "sm9")
	// A local file has no watch-verified thread. Compare the same display
	// data as before and require that file rows have no history identity.
	for i := range guest.rows {
		guest.rows[i].origin = nil
	}
	if err != nil || !matched || !reflect.DeepEqual(rows, guest.rows) {
		t.Fatalf("rows differ from guest, matched=%t err=%v: %+v", matched, err, rows)
	}
	prepared := prepareComments(rows)
	cues, posters := prepared.allCues, prepared.posters
	if len(cues) != 4 || cues[0].Start != 0 || cues[0].Style != (commentStyle{Position: topComment, Size: 38, RGB: 0xffff00}) ||
		cues[1].Start != 3000 || cues[1].End != 7000 || cues[1].Body != "予告12" || posters.forCue(cues[1]) != "" ||
		cues[1].Style != (commentStyle{Position: scrollComment, Size: 38, RGB: 0x00ffff}) || cues[2].Start != 10000 ||
		posters.forCue(cues[2]) == "" || posters.forCue(cues[3]) == "" || posters.forCue(cues[3]) != posters.forCue(cues[0]) {
		t.Fatalf("wrong timing, commands or identity: %+v", cues)
	}
	for _, tc := range []struct{ path, id string }{{ytComments, "sm9"}, {path, ""}, {ytComments, ""}} {
		unverified, match, err := source.read(t.Context(), tc.path, tc.id)
		if err != nil || match || len(unverified) != 4 || unverified[2].poster != "" || unverified[0].poster != rows[0].poster {
			t.Fatalf("unverified file scoped anonymous users or lost public accounts: %v", err)
		}
	}
}

func TestCommentFileIDs(t *testing.T) {
	key := newPosterKey()
	source := commentFileSource{os.Open, key}
	const record = `{"vposMs":1,"body":"same","id":"sm33","no":42,"threadId":"sm88","postedAt":999999999`
	data := "[" + record + `,"userId":123},` + record + `,"userId":"invalid"},` + record + `,"user_id":"123"},` + record + `,"videoId":"SM9"}]`
	rows, match, err := source.read(t.Context(), writeComments(t, "別名.json", data), "sm9")
	if err != nil || !match || len(rows) != 4 {
		t.Fatalf("explicit video ID, duplicate bodies or author types: %v", err)
	}
	for _, row := range rows {
		if row.poster != "" || row.VposMs != 1 || row.Body != "same" {
			t.Fatalf("fabricated identity or playback time: %+v", row)
		}
	}
	for _, tc := range []struct{ name, video, data string }{
		{"違う [nm9].comments.json", "sm9", data},
		{"同名 sm9 - so9.json", "", data},
		{"[nm9].json", "", data},
		{"別名.json", "nm9", data},
		{"別名.json", "", strings.Replace(data, `"userId":123`, `"video_id":"nm9"`, 1)},
	} {
		rows, match, err := source.read(t.Context(), writeComments(t, tc.name, tc.data), tc.video)
		if !errors.Is(err, errCommentFileID) || rows != nil || match {
			t.Errorf("accepted conflicting IDs %q / %q: %v", tc.name, tc.video, err)
		}
	}
}

func TestCommentFileRejectsBrokenRowsAtomically(t *testing.T) {
	const row = `{"vposMs":0,"body":"ok"}`
	for _, data := range []string{
		"", "\ufeff \n", "[]", "null", "{}", testThreads, "[" + row + "] []", "[" + row + "] !",
		"[" + row + ",", "[" + row + ",null]", "[" + row + ",{}]", "[" + row + ",[1]]",
		`[{"body":"x","postedAt":4}]`, `[{"body":"x","vpos":1}]`, `[{"body":"x","vposMs":null}]`,
		`[{"body":"x","vposMs":"0"}]`, `[{"body":"x","vposMs":1.5}]`, `[{"body":"x","vposMs":1e3}]`,
		`[{"body":"x","vposMs":-1}]`, `[{"body":"x","vposMs":86400001}]`, `[{"vposMs":0}]`,
		`[{"body":"x","vposMs":0,"vposMs":1}]`, `[{"body":"x","vposMs":0,"commands":["ue",null]}]`,
		`[{"body":"x","vposMs":0,"commands":"red"}]`, `[{"body":"x","vposMs":0,"commands":null}]`,
		`[{"body":"x","vposMs":0,"videoId":"sm9","video_id":"nm9"}]`,
		`[{"body":"x","vposMs":0,"userId":"123","USERID":"456"}]`,
		`[{"body":"\u0000","vposMs":0}]`, `[{"body":"　","vposMs":0}]`, `[{"body":"` + "\xff" + `","vposMs":0}]`,
	} {
		got, match, err := decodeCommentFile(t.Context(), []byte(data), "", "", posterKey{})
		if got != nil || match || err != errCommentFileFormat && err != errCommentFileEmpty && err != errCommentFileRow {
			t.Errorf("should reject entire %q with a readable reason, got %v, %v", data, got, err)
		}
	}
}

func TestCommentFileBounds(t *testing.T) {
	s := commentFileSource{open: os.Open}
	const row = `{"body":"a","vposMs":86400000}`
	valid := "[" + strings.Repeat(row+",", nativeCommentLimit-1) + row + "]"
	atLimit := valid + strings.Repeat(" ", maxCommentFileBytes-len(valid))
	rows, _, err := s.read(t.Context(), writeComments(t, "exact.json", atLimit), "")
	if err != nil || len(rows) != nativeCommentLimit {
		t.Fatalf("inclusive byte or row limit: %v", err)
	}
	for _, tc := range []struct {
		name, data string
		want       error
	}{
		{"empty.json", "", errCommentFileEmpty},
		{"large.json", atLimit + " ", errCommentFileSize},
		{"many.json", "[" + row + "," + valid[1:], errCommentFileCount},
		{"commands.json", `[{"body":"ok","vposMs":0,"commands":[` + strings.Repeat(`"x",`, maxFileCommands) + `"ue"]}]`, errCommentFileCommands},
		{"wrong.txt", valid, errCommentFilePath},
	} {
		got, _, err := s.read(t.Context(), writeComments(t, tc.name, tc.data), "")
		if err != tc.want || got != nil {
			t.Errorf("%s: got %v, want %v", tc.name, err, tc.want)
		}
	}
	ctx, cancel := context.WithCancel(t.Context())
	cancel()
	if got, _, err := decodeCommentFile(ctx, []byte(valid), "", "", posterKey{}); got != nil || err != context.Canceled {
		t.Fatalf("ignored cancellation: %v", err)
	}
}

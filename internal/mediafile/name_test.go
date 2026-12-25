package mediafile

import (
	"slices"
	"testing"
)

func TestSourceAndThumbnailIdentity(t *testing.T) {
	for _, tc := range []struct {
		name, video, thumb string
		conflict           bool
	}{
		{"20240229｜sm9｜投稿者｜タイトル｜続き｜2-45.mp4", "sm9", "sm9", false},
		{"20240229übsm9üb投稿者übタイトルüb2-45.mp4", "", "sm9", false},
		{"20240229übsm9üb投稿者übタイトル [sm10]üb2-45.mp4", "sm10", "", false},
		{"20240229｜sm9｜投稿者｜タイトル [sm10]｜2-45.mp4", "", "", true},
		{"sm9/sm10 [SM10].mov", "sm10", "sm10", false},
		{"sm9/movie.mp4", "", "", false},
	} {
		id, conflict := VideoID(tc.name)
		if id != tc.video || conflict != tc.conflict || ThumbnailID(tc.name) != tc.thumb {
			t.Errorf("%s: video=%q conflict=%v thumbnail=%q", tc.name, id, conflict, ThumbnailID(tc.name))
		}
	}
}

func TestPickerCannotChangeAcceptedExtensions(t *testing.T) {
	ext := Extensions()
	ext[0] = "m3u8"
	if !slices.Equal(Extensions(), []string{"mp4", "m4v", "mov"}) || Supported("test.m3u8") || !Supported("test.MP4") {
		t.Fatal("picker changed file policy")
	}
}

package main

import (
	"context"
	"encoding/xml"
	"net/http"
	"os"
	"regexp"
	"strings"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconeon-mygo/internal/profilefs"
	"github.com/sh4869221b/niconico-mygo-shared/bounded"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
	thumbnailcheck "github.com/sh4869221b/niconico-mygo-shared/thumbnail"
)

const thumbnailLimit = 1 << 20

type thumbnailSource struct {
	base      string
	current   func() bool
	allowed   func(*os.File) bool
	transport http.RoundTripper
}

func decodeThumbnail(data []byte) *ui.Bitmap {
	limits := thumbnailcheck.Limits{MaxDimension: 2048, MaxPixels: 2 << 20, Formats: []string{"jpeg", "png", "webp"}}
	if !limits.Validate(data) {
		return nil
	}
	// One bitmap covers every preset through 200% scaling. Changing
	// the layout reuses it without fetching or decoding the image again.
	img, _ := ui.DecodeBitmapScaled(data, 2*int(fileSizes[fileLarge].width))
	return img
}

func (s thumbnailSource) cached(id string) *ui.Bitmap {
	root, err := profilefs.Open(s.base, false, appName, "thumbnails")
	if err != nil {
		return nil
	}
	defer root.Close()
	name := id + ".img"
	info, err := root.Lstat(name)
	if err != nil || !info.Mode().IsRegular() || info.Size() > thumbnailLimit {
		return nil
	}
	f, err := root.Open(name)
	if err != nil {
		return nil
	}
	defer f.Close()
	if s.allowed != nil && !s.allowed(f) {
		return nil
	}
	data, err := bounded.Read(f, info.Size(), thumbnailLimit)
	if err != nil || int64(len(data)) != info.Size() {
		return nil
	}
	return decodeThumbnail(data)
}

func (s thumbnailSource) save(ctx context.Context, id string, data []byte) {
	if s.current != nil && !s.current() {
		return
	}
	root, err := profilefs.Open(s.base, true, appName, "thumbnails")
	if err != nil {
		return
	}
	defer root.Close()
	tmp, err := profilefs.Stage(root, data)
	if err != nil {
		return
	}
	defer root.Remove(tmp)
	if ctx.Err() == nil {
		_ = profilefs.Publish(root, tmp, id+".img", false)
	}
}

// The guest client sends no cookies and refuses redirects. Only the public
// identifier goes into the request, never a file path or a watch session.
func (s thumbnailSource) get(ctx context.Context, target string, limit int64) []byte {
	res, err := openGuestResponse(ctx, s.transport, target, nil)
	if err != nil {
		return nil
	}
	defer res.Body.Close()
	if res.ContentLength > limit {
		return nil
	}
	data, err := bounded.Read(res.Body, res.ContentLength, limit)
	if err != nil || int64(len(data)) > limit || res.ContentLength >= 0 && int64(len(data)) != res.ContentLength {
		return nil
	}
	return data
}

var thumbnailKey = regexp.MustCompile(`^[0-9]+(?:\.[A-Za-z0-9_-]+)*$`)

func publicThumbnailURL(id string, meta []byte) string {
	if !mediafile.ValidID(id) {
		return ""
	}
	var info struct {
		Status string `xml:"status,attr"`
		ID     string `xml:"thumb>video_id"`
		URL    string `xml:"thumb>thumbnail_url"`
	}
	if xml.Unmarshal(meta, &info) != nil || info.Status != "ok" || info.ID != id {
		return ""
	}
	// Accept only the public CDN directory for this video, with an
	// optional revision suffix. Never follow an arbitrary metadata URL.
	prefix := "https://nicovideo.cdn.nimg.jp/thumbnails/" + id[2:] + "/"
	key, ok := strings.CutPrefix(info.URL, prefix)
	if !ok || !thumbnailKey.MatchString(key) {
		return ""
	}
	return prefix + key
}

func (s thumbnailSource) load(ctx context.Context, id string, offline bool) *ui.Bitmap {
	if !mediafile.ValidID(id) || ctx.Err() != nil || s.current != nil && !s.current() {
		return nil
	}
	if img := s.cached(id); img != nil || offline || ctx.Err() != nil {
		return img
	}
	meta := s.get(ctx, "https://ext.nicovideo.jp/api/getthumbinfo/"+id, 128<<10)
	target := publicThumbnailURL(id, meta)
	if target == "" {
		return nil
	}
	data := s.get(ctx, target, thumbnailLimit)
	img := decodeThumbnail(data)
	if img != nil && ctx.Err() == nil {
		s.save(ctx, id, data)
	}
	return img
}

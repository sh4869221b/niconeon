package main

import (
	"context"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const thumbnailWorkers = 3

type panelThumbnails struct {
	enabled     bool
	source      thumbnailSource
	active      int
	first, last *folderEntry
	byRow       map[*folderEntry]*thumbnail
	byID        map[string]*thumbnail
}

type thumbnail struct {
	bitmap *ui.Bitmap
	cancel context.CancelFunc
	done   bool // keep misses quiet for as long as the row remains visible
}

func (t *panelThumbnails) pause() {
	for id, item := range t.byID {
		if item.cancel != nil {
			item.cancel()
			delete(t.byID, id)
		}
	}
	t.first, t.last, t.byRow = nil, nil, nil
}

func (t *panelThumbnails) stop() {
	t.pause()
	t.byID = nil
	// Even a cancelled worker occupies a slot until its callback runs.
}

func thumbnailID(name string) string {
	id, conflict := fileVideoID(name)
	if conflict {
		return ""
	}
	// The template's separator ends with an ASCII letter. Only use
	// the embedded ID for an unambiguous, fully validated template.
	if fields, ok := splitFileName(name); ok {
		if id != "" && fields.id != id {
			return ""
		}
		return fields.id
	}
	return id
}

// ListState.Visible excludes virtual rows built only for measurement or
// overscan. Folder snapshots are immutable, including across a reorder.
func (t *panelThumbnails) show(rows []folderEntry, offline bool, post func(func())) {
	if !t.enabled || len(rows) == 0 {
		t.stop()
		return
	}
	first, last := &rows[0], &rows[len(rows)-1]
	if t.first != first || t.last != last {
		previous := t.byID
		t.first, t.last = first, last
		t.byID = make(map[string]*thumbnail)
		t.byRow = make(map[*folderEntry]*thumbnail)
		for i := range rows {
			entry := &rows[i]
			if !entry.video() {
				continue
			}
			id := thumbnailID(entry.name)
			if id == "" {
				continue
			}
			item := t.byID[id]
			if item == nil {
				item = previous[id]
				if item == nil {
					item = &thumbnail{}
				}
				t.byID[id] = item
			}
			t.byRow[entry] = item
		}
		for id, item := range previous {
			if t.byID[id] == nil && item.cancel != nil {
				item.cancel()
			}
		}
	}
	for id, item := range t.byID {
		if t.active >= thumbnailWorkers {
			break
		}
		if item.done || item.cancel != nil {
			continue
		}
		t.active++
		ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		item.cancel = cancel
		source := t.source
		go func() {
			img := source.load(ctx, id, offline)
			cancel()
			post(func() {
				t.active--
				if t.byID[id] == item {
					item.bitmap, item.done, item.cancel = img, true, nil
				}
			})
		}()
	}
}

func (t *panelThumbnails) draw(c *ui.Context, entry *folderEntry, width, height float32) {
	if item := t.byRow[entry]; item != nil && item.bitmap != nil {
		// Anchor only to the contained pixels, excluding the letterbox.
		// TooltipBase ignores input and is removed with its virtual row.
		image := item.bitmap
		w, h := image.Size()
		fit := func(maxW, maxH float32) (float32, float32) {
			scale := min(maxW/float32(w), maxH/float32(h))
			return float32(w) * scale, float32(h) * scale
		}
		ui.Box(c).Size(width, height).Center().AccessHidden(true).Children(func() {
			anchor := ui.Image(c, image).Size(fit(width, height)).Fit(ui.Contain).AccessHidden(true)
			if !c.WindowActive() {
				return
			}
			ui.TooltipBase(c, anchor, func(tip ui.Element) {
				windowW, windowH := c.Size()
				pw, ph := fit(min(320, windowW-24), min(240, windowH*0.4))
				tip.Label("サムネイル拡大").Size(pw, ph).Background(c.Theme().Surface).
					Shadow(0, 2, 8, 0, ui.RGBA(0, 0, 0, 0.3)).Children(func() {
					ui.Image(c, image).Size(pw, ph).Fit(ui.Contain).AccessHidden(true)
				})
			})
		})
	} else {
		ui.Box(c).Size(width, height).Center().AccessHidden(true).Children(func() {
			icon := min(width, height*0.6)
			ui.Icon(c, playSymbol).Size(icon, icon)
		})
	}
}

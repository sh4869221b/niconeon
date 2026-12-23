package main

import "github.com/sh4869221b/niconico-mygo-shared/mygo/ui"

// A window-local drag. Keep the token from pointer-down even if playback
// moves a different label under the pointer before the drag starts.
type posterDrag struct {
	token                 posterToken
	held, moving, inVideo bool
}

func (d *danmakuOverlay) posterAt(x, y float32) posterToken {
	canvas := ui.Rect{W: d.Width, H: d.Height}
	if !canvas.Contains(x, y) {
		return ""
	}
	// Last painted wins. An unidentified label on top also ends the
	// search: the poster underneath is not the one the viewer selected.
	for i := len(d.Active) - 1; i >= 0; i-- {
		item := &d.Active[i]
		if y >= item.Y && y < item.Y+item.Height && item.Hit(item.Bounds(canvas, d.Last), x, y) {
			return d.posters.forCue(d.cues[item.Index])
		}
	}
	return ""
}

// Only a press on an identifiable label starts a possible drag. The
// transparent source lets MyGo handle the drag threshold, capture, Escape
// and misses without dragging a copy of the video or exporting any data.
func (d *danmakuOverlay) dragSource(c *ui.Context, canvas, picture ui.Rect) (clicked bool) {
	drag := &d.drag
	if canvas.W < 10 || canvas.H < 30 || len(d.cues) == 0 && len(d.Active) == 0 && !drag.held {
		return false
	}
	picture.X -= canvas.X
	picture.Y -= canvas.Y
	source := ui.Box(c.Key(drag)).Absolute().Left(canvas.X).Top(canvas.Y).Size(canvas.W, canvas.H).
		AccessHidden(true).Cursor(ui.CursorGrab).Drag(drag).
		HitTest(func(x, y float32, r ui.Rect) bool {
			x, y = x-r.X, y-r.Y
			if drag.held {
				// A click still toggles playback if the label moved away.
				return picture.Contains(x, y)
			}
			return d.posterAt(x, y) != ""
		})
	source.HandleInput(func(ev ui.InputEvent) bool {
		if ev.Kind == ui.InputPointerDown && ev.Button == 0 {
			// A second press before the previous drop has been delivered
			// must not change its payload to a different author.
			if drag.held {
				*drag = posterDrag{}
				return false
			}
			*drag = posterDrag{token: d.posterAt(ev.X, ev.Y), inVideo: picture.Contains(ev.X, ev.Y), held: true}
		}
		return false
	})
	button, held := source.PressedButton()
	drag.held = held && button == 0
	// The menu target is built before the video, including while paused.
	if moving := source.Dragging(); moving != drag.moving {
		drag.moving = moving
		c.Invalidate()
	}
	if drag.moving {
		source.Cursor(ui.CursorGrabbing)
	}
	if !c.WindowActive() || drag.held && c.Shortcut(0, ui.KeyEscape) {
		*drag = posterDrag{}
	}
	return source.Clicked() && drag.inVideo
}

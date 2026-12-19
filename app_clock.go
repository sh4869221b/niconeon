package main

import (
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Read wall time on each frame, including the first frame after a resume
// or clock correction. Only the next minute needs a wake-up during pause.
type localClock struct {
	minute      time.Time
	text, label string
}

func (clock *localClock) read(now time.Time) (string, time.Duration) {
	minute := now.Truncate(time.Minute)
	if minute != clock.minute || clock.text == "" {
		clock.minute = minute
		clock.text = now.Format("2006/01/02 15:04")
		clock.label = "現在日時 " + clock.text
	}
	return clock.text, minute.Add(time.Minute).Sub(now)
}

func (clock *localClock) draw(c *ui.Context, full bool) ui.Element {
	// Keep the next sibling (the menu button) at the same index so
	// switching modes from the menu never drops keyboard focus.
	if !full {
		return ui.Text(c, "").Hidden(true)
	}
	text, delay := clock.read(c.Now().Local())
	c.After(delay)
	// Keep the fixed header slot. A dark translucent backing stays legible
	// in either theme without turning white when the theme changes.
	return ui.Text(c, text).Label(clock.label).SingleLine().FontSize(14).Width(150).TextAlign(ui.Center).
		Padding(4, 6).Radius(c.Theme().Radius).Background(ui.RGBA(15, 20, 28, 0.85)).
		TextColor(ui.RGB(248, 250, 252)).IgnoreInput(true)
}

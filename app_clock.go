package main

import (
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

// Read wall time on each frame, including the first frame after a resume
// or clock correction. Only the next minute needs a wake-up during pause.
type localClock struct {
	minute time.Time
	text   string
}

func (clock *localClock) read(now time.Time) (string, time.Duration) {
	minute := now.Truncate(time.Minute)
	if minute != clock.minute || clock.text == "" {
		clock.minute = minute
		clock.text = now.Format("2006/01/02 15:04")
	}
	return clock.text, minute.Add(time.Minute).Sub(now)
}

func (clock *localClock) draw(c *ui.Context) ui.Element {
	text, delay := clock.read(c.Now().Local())
	c.After(delay)
	theme := c.Theme()
	// Keep a fixed slot on the opaque header, outside the video canvas.
	return ui.Text(c.Key("local-clock"), text).SingleLine().FontSize(14).Width(150).TextAlign(ui.Center).
		Padding(4, 6).Radius(theme.Radius).Background(theme.Text).TextColor(theme.Background).IgnoreInput(true)
}

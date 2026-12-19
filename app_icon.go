package main

import (
	_ "embed"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
)

//go:embed assets/app-icon.png
var appIconPNG []byte

func setAppIcon(w *mygo.Window) {
	// The EXE resource also makes the icon available without a running app.
	// A platform that cannot set a window icon should still open the player.
	_ = w.SetIcon(appIconPNG)
}

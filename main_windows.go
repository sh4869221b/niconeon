//go:build windows && amd64

package main

import (
	"os"
	"time"

	"github.com/egoist/mygo"
)

func main() {
	mygo.App.SetName(appName)
	a := newApplication()
	mygo.App.WhenReady(func() {
		a.loadSettings()
		a.start(os.Args[1:])
	})
	if err := mygo.App.Run(); err != nil {
		os.Exit(1)
	}
	switch a.settings.waitForSave(3 * time.Second) {
	case nil:
		return
	case errSettingsTimeout:
		os.Exit(3)
	default:
		os.Exit(2)
	}
}

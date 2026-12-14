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
		dir, _ := os.UserCacheDir()
		store := commentCache(dir)
		a.cache.load, a.cache.save = store.load, store.write
		a.start(os.Args[1:])
	})
	if err := mygo.App.Run(); err != nil {
		os.Exit(1)
	}
	deadline := time.Now().Add(3 * time.Second)
	settingsErr := a.settings.waitForSave(time.Until(deadline))
	a.cache.wait(time.Until(deadline))
	switch settingsErr {
	case nil:
		return
	case errSettingsTimeout:
		os.Exit(3)
	default:
		os.Exit(2)
	}
}

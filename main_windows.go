//go:build windows && amd64

package main

import (
	"os"

	"github.com/egoist/mygo"
)

func main() {
	mygo.App.SetName(appName)
	mygo.App.WhenReady(func() {
		a := newApplication()
		a.loadSettings()
		a.start(os.Args[1:])
	})
	if err := mygo.App.Run(); err != nil {
		os.Exit(1)
	}
}

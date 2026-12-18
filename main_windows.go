//go:build windows && amd64

package main

import (
	"os"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
)

func main() {
	mygo.App.SetName(appName)
	a := newApplication()
	a.systemInfo = windowsDiagnosticSystem
	a.panel.openDir = openLocalFolder
	a.panel.moveToBin = moveToRecycleBin
	a.panel.deleteFile = deletePermanently
	var profileErr error
	mygo.App.WhenReady(func() {
		args, err := a.configureProfile(os.Args[1:])
		if err != nil {
			profileErr = err
			go func() {
				mygo.Dialog.Message(mygo.MessageOptions{
					Type: mygo.MessageError, Title: appName + " - プロファイルエラー",
					Message: "試用プロファイルを使用できないため、起動を中止しました。",
					Detail:  err.Error(),
				})
				mygo.App.Quit()
			}()
			return
		}
		a.start(args)
	})
	if err := mygo.App.Run(); err != nil {
		os.Exit(1)
	}
	if profileErr != nil {
		os.Exit(2)
	}
	deadline := time.Now().Add(3 * time.Second)
	settingsErr := a.settings.waitForSave(time.Until(deadline))
	for _, done := range []<-chan error{a.panel.memory.done, a.posters.done, a.filters.done} {
		if err := waitForSave(done, time.Until(deadline)); settingsErr == nil || err == errSettingsTimeout {
			settingsErr = err
		}
	}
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

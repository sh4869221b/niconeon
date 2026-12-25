//go:build windows && amd64

package main

import (
	"os"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
)

func main() {
	os.Exit(runPlayer(os.Args[1:]))
}

func runPlayer(arguments []string) int {
	mygo.App.SetName(appName)
	a := newApplication()
	a.systemInfo = windowsDiagnosticSystem
	a.panel.openDir = openLocalFolder
	a.panel.moveToBin = moveToRecycleBin
	a.panel.deleteFile = deletePermanently
	var profileErr error
	mygo.App.WhenReady(func() {
		args, err := a.configureProfile(arguments)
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
		return 1
	}
	if profileErr != nil {
		return 2
	}
	return a.finishSaves(time.Now().Add(3 * time.Second))
}

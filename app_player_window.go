package main

import "github.com/sh4869221b/niconico-mygo-shared/mygo"

// Finish dismissing the player menu before showing a native window: showing
// or activating it can run another frame. Each tool keeps one slot until
// OnClosed. A late request for the old slot must never recreate that window.
func (a *application) showPlayerWindow(slot **mygo.Window, opts mygo.WindowOptions, closed func()) {
	if a.win == nil {
		return
	}
	a.win.Update(func() {
		if a.closed || a.win.IsDestroyed() {
			return
		}
		if w := *slot; w != nil {
			if !w.IsDestroyed() {
				w.Focus() // restores a minimized window on Windows
			}
			return
		}
		opts.Parent = a.win // non-modal, destroyed with the player
		w := mygo.NewWindow(opts)
		*slot = w
		w.OnClose(func(*mygo.CloseEvent) {
			// Never take focus from another window when closing in the background.
			if w.IsFocused() && !a.win.IsDestroyed() && !a.win.IsMinimized() {
				a.win.Focus()
				a.menuButton.Focus()
			}
		})
		w.OnClosed(closed)
	})
}

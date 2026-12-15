package main

import "github.com/egoist/mygo/ui"

type filePanel struct {
	open  bool
	width float32
}

func (a *application) toggleFilePanel(c *ui.Context) {
	// The keyboard menu can replace the slider while a pointer is held
	// down. The old slider will never receive the release in that case.
	if p := a.current; p != nil {
		p.scrub.Cancel()
	}
	a.panel.open = !a.panel.open
	c.Invalidate()
}

func (a *application) drawPanes(c *ui.Context, showPanel bool, player func(ui.Element)) {
	// A new movie or a change of layout replaces the focused controls.
	// Keep Shift+F10 and the Menu key available before any click or Tab.
	layout := struct {
		movie *playback
		panel bool
	}{a.current, showPanel}
	root := ui.Column(c.Key(layout)).Fill().Background(c.Theme().Background).TabStop(false).FocusRing(false).AutoFocus()
	if !layout.panel {
		root.Children(func() { player(root) })
		return
	}
	// The panel belongs on the left even in a right-to-left locale.
	// Keep the player's own reading direction unchanged.
	dir := c.Direction()
	root.Direction(ui.LeftToRight).Children(func() {
		// Split constrains only the displayed width when the window shrinks.
		// Leave room for both panes inside the 640 DIP minimum including frame.
		ui.Split(c, &a.panel.width, func() {
			a.drawFilePanel(c)
		}, func() {
			ui.Column(c).Direction(dir).Fill().Children(func() { player(root) })
		}).Fill().SplitLimits(ui.SplitLimits{FirstMin: 164, SecondMin: 432})
	})
}

func (a *application) drawFilePanel(c *ui.Context) {
	ui.Column(c).Fill().Role(ui.RoleRegion).Label("ファイル一覧").Padding(8, 12).Gap(12).Children(func() {
		ui.Row(c).FillWidth().AlignItems(ui.Center).Children(func() {
			ui.Text(c, "ファイル").Bold()
			ui.Spacer(c)
			if ui.Button(c, "隠す").Label("ファイルパネルを隠す").Clicked() {
				a.toggleFilePanel(c)
			}
		})
		if a.current == nil {
			ui.Text(c, "「動画を開く」か、動画のドロップで再生できます。").TextColor(c.Theme().TextMuted).Wrap()
		}
	})
}

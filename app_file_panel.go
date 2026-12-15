package main

import (
	"context"
	"fmt"
	"os"
	"path/filepath"
	"slices"

	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

type filePanel struct {
	open  bool
	width float32

	openDir func(string) (*os.File, error)
	dir     string
	order   folderOrder
	rows    []folderEntry
	message string
	pending *folderJob
}

type folderJob struct {
	cancel context.CancelFunc
}

func (b *filePanel) cancel() {
	if b.pending != nil {
		b.pending.cancel()
		b.pending = nil
	}
}

func (a *application) toggleFilePanel(c *ui.Context) {
	// The keyboard menu can replace the slider while a pointer is held
	// down. The old slider will never receive the release in that case.
	if p := a.current; p != nil {
		p.scrub.Cancel()
	}
	b := &a.panel
	b.open = !b.open
	if !b.open {
		b.cancel()
		b.rows = nil
	} else if b.openDir != nil {
		dir := b.dir
		if dir == "" {
			if p := a.current; p != nil && p.folder != "" {
				dir = p.folder
			} else if exe, err := os.Executable(); err == nil {
				dir = filepath.Dir(exe)
			}
		}
		a.visitFolder(dir)
	}
	c.Invalidate()
}

func (a *application) chooseFolder() {
	a.pick(mygo.OpenDialogOptions{Title: "フォルダーを選ぶ", Directory: true}, func(paths []string, err error) {
		switch {
		case !a.panel.open:
		case err != nil:
			a.panel.message = "フォルダー選択画面を開けませんでした"
		case len(paths) == 1:
			a.visitFolder(paths[0])
		}
	})
}

func (a *application) visitFolder(path string) {
	b := &a.panel
	b.cancel()
	b.dir, b.message, b.rows = path, "", nil
	a.loadFolder(nil)
}

func (a *application) changeFolderOrder(order folderOrder) {
	b := &a.panel
	b.order = order
	// Coalesce changes during a read or sort. Only the final order gets
	// published, without restarting a large directory scan.
	if b.pending == nil && len(b.rows) > 1 {
		a.loadFolder(b.rows)
	}
}

func (a *application) loadFolder(rows []folderEntry) {
	b := &a.panel
	ctx, cancel := context.WithCancel(context.Background())
	job := &folderJob{cancel}
	b.pending = job
	path, order, open, post := b.dir, b.order, b.openDir, a.post
	go func() {
		defer cancel()
		var err error
		if rows == nil {
			rows, err = readFolder(ctx, path, open)
		} else {
			// The previous frame may still be drawing these rows.
			rows = slices.Clone(rows)
		}
		if ctx.Err() != nil {
			return
		}
		order.sort(rows)
		if ctx.Err() != nil {
			return
		}
		post(func() {
			// A callback can already be queued when another visit starts,
			// including a return to exactly the same directory.
			if a.closed || b.pending != job {
				return
			}
			b.pending = nil
			if err != nil {
				b.message = folderError(err)
			} else if order != b.order && len(rows) > 1 {
				a.loadFolder(rows)
			} else {
				b.rows = rows
			}
		})
	}()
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

var folderColumns = []string{byName: "ファイル名", byModified: "更新日時", bySize: "サイズ"}

func (a *application) drawFilePanel(c *ui.Context) {
	b := &a.panel
	ui.Column(c).Fill().Role(ui.RoleRegion).Label("ファイル一覧").Padding(8).Gap(6).Children(func() {
		ui.Row(c).FillWidth().Gap(4).Children(func() {
			parent := filepath.Dir(b.dir)
			if ui.Button(c, "親へ").Padding(6, 4).Grow(1).Label("親フォルダーへ").Disabled(b.dir == "" || parent == b.dir).Clicked() {
				a.visitFolder(parent)
				c.Invalidate()
			}
			if ui.Button(c, "移動").Padding(6, 4).Grow(1).Label("フォルダーを選ぶ").Tooltip("フォルダーを選ぶ").Disabled(a.picking).Clicked() {
				a.chooseFolder()
			}
			if ui.Button(c, "更新").Padding(6, 4).Grow(1).Label("フォルダーを再読み込み").Disabled(b.dir == "").Clicked() {
				a.visitFolder(b.dir)
				c.Invalidate()
			}
		})
		path := ui.Text(c, b.dir).FillWidth().Bold().SingleLine().TruncateMiddle().Label("現在のフォルダー " + b.dir)
		showFullName(c, path, b.dir)
		ui.Row(c).FillWidth().Gap(4).Children(func() {
			order := b.order
			column := folderColumns[order.column]
			if ui.Select(c, &column, folderColumns).Grow(1).MinWidth(0).Padding(6, 6).Label("並べ替え").Changed() {
				order.column = slices.Index(folderColumns, column)
			}
			direction, next := "昇順", "降順"
			if order.descending {
				direction, next = next, direction
			}
			if ui.Button(c, direction).Padding(6, 6).Tooltip(next + "に切り替え").Clicked() {
				order.descending = !order.descending
			}
			if order != b.order {
				a.changeFolderOrder(order)
				c.Invalidate()
			}
		})
		ui.Divider(c)
		if b.message != "" {
			ui.Text(c, b.message).FillWidth().Role(ui.RoleStatus).Wrap()
		}
		rows := b.rows
		status := fmt.Sprintf("%d 件", len(rows))
		if len(rows) == 0 {
			ui.Spacer(c)
			if b.pending != nil {
				status = "読み込み中…"
			} else if b.message == "" {
				ui.Text(c, "このフォルダーは空です").FillWidth().Wrap().TextColor(c.Theme().TextMuted)
				ui.Spacer(c)
			}
		} else {
			// Keep deferred row builds on one snapshot. A newly published
			// list starts at the top and cannot inherit an old press.
			ui.List(c.Key(&rows[0]), nil, len(rows), func(i int) {
				row := &rows[i]
				if drawFolderEntry(c, row) {
					a.visitFolder(row.path)
					c.Invalidate()
				}
			}).FillWidth().Grow(1).MinHeight(0).Label("フォルダーの内容")
			if b.pending != nil {
				status = "並べ替え中…"
			}
		}
		ui.Divider(c)
		// Hide stays the last tab stop before the splitter.
		ui.Row(c).FillWidth().Gap(4).AlignItems(ui.Center).Children(func() {
			ui.Text(c, status).Role(ui.RoleStatus).FontSize(12).Grow(1).MinWidth(0).SingleLine()
			if ui.Button(c, "隠す").Label("ファイルパネルを隠す").Clicked() {
				a.toggleFilePanel(c)
			}
		})
	})
}

func drawFolderEntry(c *ui.Context, entry *folderEntry) bool {
	t := c.Theme()
	var row ui.Element
	if entry.dir {
		row = ui.ButtonBase(c).Label("フォルダー " + entry.name).Radius(t.Radius).Gap(4)
		if row.Pressed() {
			row.Background(t.SurfacePressed)
		} else if row.Hovered() {
			row.Background(t.SurfaceHover)
		}
	} else {
		row = ui.Row(c)
	}
	row.FillWidth().Padding(5, 10, 5, 4).Children(func() {
		ui.Column(c).Grow(1).MinWidth(0).Gap(2).Children(func() {
			name := ui.Text(c, entry.name).FillWidth().SingleLine().TruncateMiddle()
			if entry.dir {
				name.Bold()
			} else {
				name.Label("ファイル " + entry.name)
			}
			ui.Row(c).FillWidth().Gap(4).FontSize(11).TextColor(t.TextMuted).Children(func() {
				format := "2006/01/02 15:04"
				if row.Bounds().W < 180 {
					format = "06/01/02 15:04"
				}
				ui.Text(c, entry.modified.Format(format)).Grow(1).MinWidth(0).SingleLine().Tooltip(entry.modified.Format("2006/01/02 15:04:05"))
				if !entry.dir {
					ui.Text(c, folderSize(entry.size)).SingleLine().Tooltip(fmt.Sprintf("%d バイト", entry.size))
				}
			})
		})
		if entry.dir {
			ui.Text(c, "›").FontSize(18).TextColor(t.TextMuted)
		}
	})
	showFullName(c, row, entry.name)
	return entry.dir && row.Clicked()
}

func showFullName(c *ui.Context, anchor ui.Element, name string) {
	width, height := c.Size()
	if height >= 600 || name == "" {
		anchor.Tooltip(name)
		return
	}
	// The standard 320 DIP tip cuts off the last lines of a 255-character
	// Japanese name near the middle of the minimum-height window.
	ui.TooltipBase(c, anchor.Description(name), func(tip ui.Element) {
		t := c.Theme()
		tip.MaxWidth(min(width-12, 600)).Padding(5, 8).Radius(t.Radius).
			Background(t.Text).TextColor(t.Background).FontSize(13).
			Children(func() { ui.Text(c, name) })
	})
}

func folderSize(bytes int64) string {
	if bytes < 1024 {
		return fmt.Sprintf("%d B", bytes)
	}
	units := [...]string{"KB", "MB", "GB", "TB", "PB", "EB"}
	size, unit := float64(bytes)/1024, 0
	for size >= 1024 && unit < len(units)-1 {
		size /= 1024
		unit++
	}
	return fmt.Sprintf("%.1f %s", size, units[unit])
}

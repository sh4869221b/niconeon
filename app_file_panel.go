package main

import (
	"context"
	"fmt"
	"os"
	"path/filepath"
	"slices"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

type filePanel struct {
	open          bool
	width         float32
	region        ui.Handle
	menuOpen      bool
	columnToggles fileColumns
	columnWidths  columnWidths
	displaySize   fileDisplaySize
	thumbnails    panelThumbnails
	memory        panelMemory
	place         folderPlace // last published folder, even during a new read

	openDir    func(string) (*os.File, error)
	dir        string
	order      folderOrder
	rows       []folderEntry
	list       *folderList
	message    string
	pending    *folderJob
	recycle    *recycleBatch
	moveToBin  recycleOperation
	deleteFile recycleOperation
}

// One visit owns the selection. A new visit, even a refresh of the
// same path, must not inherit a press, a range anchor or missing files.
type folderList struct {
	state        ui.ListState
	selected     ui.Selection[string]
	cursor       int
	single       int // cached lookup when Ctrl moves the cursor off the selection
	restoreFocus bool
	restoreTop   *int
}

type folderJob struct {
	cancel context.CancelFunc
}

func (b *filePanel) cancel() {
	b.thumbnails.stop()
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
		b.rememberRows()
		b.cancel()
		b.rows, b.list = nil, nil
	} else if b.list == nil && b.pending == nil {
		a.showPanelFolder()
	}
	c.Invalidate()
}

func (a *application) showPanelFolder() {
	b := &a.panel
	if b.openDir == nil {
		return
	}
	if place := b.place; place.Folder != "" {
		b.dir, b.message = place.Folder, ""
		a.loadFolder(nil, &place)
		return
	}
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
	b.rememberRows()
	b.cancel()
	b.dir, b.message, b.rows, b.list = path, "", nil, nil
	a.loadFolder(nil, nil)
}

func (a *application) changeFolderOrder(order folderOrder) {
	b := &a.panel
	b.order = order
	// Coalesce changes during a read or sort. Only the final order gets
	// published, without restarting a large directory scan.
	if b.pending == nil && len(b.rows) > 1 {
		a.loadFolder(b.rows, nil)
	}
}

func (a *application) loadFolder(rows []folderEntry, restore *folderPlace) {
	b := &a.panel
	ctx, cancel := context.WithCancel(context.Background())
	job := &folderJob{cancel}
	b.pending = job
	path, order, open, post := b.dir, b.order, b.openDir, a.post
	identify := b.memory.identify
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
		var restored *folderList
		if restore != nil && len(rows) != 0 && ctx.Err() == nil {
			restored = restore.resolve(rows, identify)
		}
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
				a.loadFolder(rows, restore)
			} else {
				b.publishRows(rows)
				if restored != nil {
					b.list = restored
					b.rememberRows()
				}
			}
		})
	}()
}

func (b *filePanel) publishRows(rows []folderEntry) {
	if l := b.list; l != nil {
		// Only sorting reuses a visit. Resolve the latest cursor when the
		// result arrives, even if the user moved during the sort. MyGo's
		// nearby key search alone can miss a reversal of a large list.
		if l.cursor >= 0 {
			entry := b.rows[l.cursor]
			i, ok := slices.BinarySearchFunc(rows, entry, b.order.compare)
			l.cursor = -1
			if ok && rows[i].path == entry.path {
				l.cursor = i
			}
		}
		l.state = ui.ListState{}
		l.restoreTop = nil
	} else {
		b.place = folderPlace{Folder: b.dir}
	}
	b.rows = rows
}

func (a *application) drawPanes(c *ui.Context, showPanel bool, player func(ui.Element)) {
	a.panel.menuOpen = false
	l := a.panel.list
	listFocused := l != nil && l.state.Handle.FocusWithin(c)
	// A new movie or a change of layout replaces the focused controls.
	// Keep Shift+F10 and the Menu key available before any click or Tab.
	layout := struct {
		movie *playback
		panel bool
	}{a.current, showPanel}
	root := ui.Column(c.Key(layout)).Fill().Background(c.Theme().Background).TabStop(false).FocusRing(false).AutoFocus()
	// A new movie replaces the root just as F11 does. Keep the list
	// focused only if the viewer was still there when the movie changed.
	if listFocused && (!showPanel || root.Focused()) {
		l.restoreFocus = true
	}
	if !layout.panel {
		a.panel.thumbnails.stop()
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
		}).Fill().SplitLimits(ui.SplitLimits{FirstMin: minPanelWidth, SecondMin: 432})
	})
}

var folderColumns = []string{byName: "ファイル名", byModified: "更新日時", bySize: "サイズ"}

func (a *application) drawFilePanel(c *ui.Context) {
	b := &a.panel
	ui.Column(c).Fill().Role(ui.RoleRegion).Label("ファイル一覧").Bind(&b.region).TabStop(false).Padding(8).Gap(6).Children(func() {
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
		b.drawColumnHeader(c)
		ui.Divider(c)
		if b.message != "" {
			ui.Text(c, b.message).FillWidth().Role(ui.RoleStatus).Wrap()
		}
		rows := b.rows
		status := fmt.Sprintf("%d 件", len(rows))
		if len(rows) == 0 {
			b.thumbnails.stop()
			ui.Spacer(c)
			if b.pending != nil {
				status = "読み込み中…"
			} else if b.message == "" {
				ui.Text(c, "このフォルダーは空です").FillWidth().Wrap().TextColor(c.Theme().TextMuted)
				ui.Spacer(c)
			}
		} else {
			a.drawFolderList(c, rows)
			if b.pending != nil {
				status = "並べ替え中…"
			}
		}
		ui.Divider(c)
		// Hide stays the last tab stop before the splitter.
		ui.Row(c).FillWidth().Gap(4).AlignItems(ui.Center).Children(func() {
			ui.Column(c).Grow(1).MinWidth(0).FontSize(12).Children(func() {
				ui.Text(c, status).Role(ui.RoleStatus).SingleLine()
				if b.list != nil {
					ui.Text(c, fmt.Sprintf("選択 %d 件", b.list.selected.Len())).Role(ui.RoleStatus).SingleLine()
				}
			})
			if ui.Button(c, "隠す").Label("ファイルパネルを隠す").Clicked() {
				a.toggleFilePanel(c)
			}
		})
	})
}

func (a *application) drawFolderList(c *ui.Context, rows []folderEntry) {
	if a.panel.list == nil {
		a.panel.list = &folderList{cursor: -1}
	}
	l := a.panel.list
	s := &l.state
	fresh := s.Selected == nil
	if fresh {
		// Deferred row builds and lookups share this immutable snapshot.
		s.Key = func(i int) any { return rows[i].path }
		s.Label = func(i int) string {
			if rows[i].dir {
				return "フォルダー項目 " + rows[i].name
			}
			return "ファイル " + rows[i].name
		}
		s.Selected, s.Selection = &l.cursor, &l.selected
	}
	// Opening or dismissing a menu must not change even a single
	// selection. The menu knows the precise row under the pointer.
	s.MenuKeepsSelection = true
	list := ui.List(c.Key(l), s, len(rows)).FillWidth().Grow(1).MinHeight(0).Label("フォルダーの内容")
	a.fileDeleteShortcut(c, list)
	// List.Submitted also includes double-clicks. Take just Enter before
	// Rows consumes it, leaving a focused folder button's own Enter alone.
	if list.Focused() && list.Shortcut(0, ui.KeyEnter) && !c.ShortcutRepeated() && !a.picking && l.selected.Len() == 1 {
		// Ctrl can move the cursor off the sole selected file.
		i := l.cursor
		if i < 0 || !l.selected.Has(rows[i].path) {
			i = slices.IndexFunc(rows, func(e folderEntry) bool { return l.selected.Has(e.path) })
		}
		if i >= 0 && rows[i].video() {
			a.playListed(rows[i].path)
		}
	}
	thumbs := &a.panel.thumbnails
	if thumbs.enabled {
		first, last := s.Visible()
		if last >= first && first >= 0 && last < len(rows) {
			thumbs.show(rows[first:last+1], a.settings.values.Offline, a.post)
		} else {
			// Sorting briefly clears Visible. Cancel work until the next
			// layout but keep completed IDs for that reconciliation.
			thumbs.pause()
		}
	}
	list.Rows(func(r ui.ListRow) {
		entry := &rows[r.Index]
		row, open := a.panel.drawFolderEntry(r, entry, r.Index == l.cursor)
		// A double click is reported on the second press. Use the
		// actual row, never the cursor left by a previous selection.
		if row.RowDoubleClicked() && c.Modifiers() == 0 && !a.picking && entry.video() &&
			l.selected.Len() == 1 && l.selected.Has(entry.path) {
			a.playListed(entry.path)
		}
		row.PopoverMenu(func(m *ui.Menu) {
			if !c.WindowActive() || a.panel.list != l {
				return
			}
			if !a.panel.menuOpen {
				a.panel.menuOpen = true
				dismissMenuOnPress(c)
			}
			enabled := !a.picking && l.selected.Len() <= 1 && entry.video()
			if m.Item("再生").Shortcut(0, ui.KeyEnter).Disabled(!enabled).Chosen() {
				l.selected.Clear()
				l.selected.Add(entry.path)
				l.cursor = r.Index
				l.restoreFocus = true
				a.playListed(entry.path)
			}
			a.recycleMenu(c, m, r.Index)
		}, ui.PopoverMenuOptions{Panel: func(panel ui.Element) { panel.Label("ファイルメニュー") }})
		if open {
			// The folder button will disappear. Keep its focus in the
			// panel while reading, including an empty or failed visit.
			a.panel.region.Focus(c)
			a.visitFolder(entry.path)
			c.Invalidate()
		}
	})
	// Restore after F11 or a folder visit. A delayed read must not
	// reclaim focus if the user went back to the player in the meantime.
	if l.restoreFocus || fresh && a.panel.region.Focused(c) {
		list.Focus()
		l.restoreFocus = false
	}
	if list.Changed() {
		// Arrow keys also work from a folder's button. Don't leave Space
		// or Enter targeting the old folder after moving to another row.
		if list.FocusWithin() && !list.Focused() {
			list.Focus()
		}
	} else if fresh && l.cursor >= 0 {
		// After a sort, start the next Shift range at the relocated cursor.
		// ExtendTo sets the anchor on a fresh list. Keep the actual set
		// intact, including a cursor toggled off with Ctrl+click.
		s.Selection = &ui.Selection[string]{}
		s.ExtendTo(l.cursor)
		s.Selection = &l.selected
	}
	if l.restoreTop != nil {
		// ExtendTo also reveals the cursor. The previous viewport takes
		// precedence on restart, including a fallback to the first row.
		s.ScrollTo(*l.restoreTop, ui.Start)
		l.restoreTop = nil
	}
	// An unclaimed Space scrolls a whole page. Keep the cursor in view
	// and leave the separate folder button's own Space activation intact.
	if list.Focused() && list.Shortcut(0, ui.KeySpace) && l.cursor >= 0 {
		s.ScrollIntoView(l.cursor)
	}
}

func (e *folderEntry) video() bool {
	return !e.dir && mediafile.Supported(e.name)
}

func (a *application) playListed(path string) {
	// Capture the full path at activation. Finish the list/menu frame
	// before opening or closing any native decoder, just like a drop.
	a.post(func() { a.open(path, routePanel) })
}

func (b *filePanel) drawFolderEntry(r ui.ListRow, entry *folderEntry, current bool) (ui.Element, bool) {
	c := r.Context
	t := c.Theme()
	size := fileSizes[b.displaySize]
	titleSize := t.FontSize + size.fontStep
	cols := defaultColumns ^ b.columnToggles
	detail := t.TextMuted
	if r.Emphasized() {
		detail = t.AccentText
	}
	open := false
	row := ui.Row(c).FillWidth().MinHeight(size.height()+10).Gap(4).AlignItems(ui.Center).Padding(5, 10, 5, 4)
	if current && r.ListFocused() {
		// Several adjacent selections share one background. Mark the row
		// the next key will move, even after Ctrl+click removed it.
		color := t.Accent
		if r.Emphasized() {
			color = t.AccentText
		}
		row.DrawOver(func(p *ui.Painter, box ui.Rect) {
			p.Fill(ui.Rect{X: box.X + 1, Y: box.Y + 7, W: 2, H: box.H - 14}, color, 1)
		})
	}
	row.Children(func() {
		if b.thumbnails.enabled && entry.video() {
			b.thumbnails.draw(c, entry, size.thumbnailWidth(row.Bounds().W, cols), size.height())
		}
		ui.Column(c).Grow(1).MinWidth(0).Gap(2).Children(func() {
			fields := ui.Local(row, entry.name, func() mediafile.Fields {
				f, _ := mediafile.Parse(entry.name)
				return f
			})
			if fields.ID != "" && !entry.dir && cols != 0 {
				cells := ui.Row(c).FillWidth().Gap(4).AlignItems(ui.Center)
				cells.Children(func() { b.drawColumns(c, *fields, false, titleSize, cells.Bounds().W) })
			} else {
				// The list item already exposes the complete name.
				if entry.dir {
					ui.Text(c, entry.name).FontSize(titleSize).FillWidth().SingleLine().TruncateMiddle().AccessHidden(true).Bold()
				} else {
					fileTitle(c, entry.name, titleSize).FillWidth()
				}
			}
			ui.Row(c).FillWidth().Gap(4).FontSize(11).TextColor(detail).Children(func() {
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
			arrow := ui.Button(c, "›").FontSize(18).Padding(6, 4).Width(32).TabStop(current && r.Selected()).
				Label("フォルダー " + entry.name).Tooltip("このフォルダーへ移動")
			open = arrow.Clicked() && arrow.ClickModifiers() == 0
		}
	})
	showFullName(c, row, entry.name)
	return row, open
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

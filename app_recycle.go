package main

import (
	"context"
	"fmt"
	"os"

	"github.com/egoist/mygo/ui"
)

// The worker can ask the UI thread to close this specific player, once.
// A nil player means there is no decoder. A nil source on a live player
// means its identity is unknown, so the operation must fail closed.
type recyclePlayer struct {
	source *os.File
	stop   func() bool
}

type recycleOperation func(context.Context, folderEntry, *recyclePlayer) recycleResult

type recycleResult struct {
	moved, cancelled bool
	reason           string
}

func (r recycleResult) label() string {
	switch {
	case r.moved:
		return "移動しました"
	case r.cancelled:
		return "キャンセル"
	default:
		return "失敗　" + r.reason
	}
}

type recycleBatch struct {
	targets []folderEntry
	anchor  int
	list    ui.ListState
	cancel  context.CancelFunc
	results []recycleResult
	summary string
}

func (e folderEntry) kind() string {
	if e.dir {
		return "フォルダー"
	}
	return "ファイル"
}

func (b *recycleBatch) label(i int) string {
	e := b.targets[i]
	label := e.kind() + "　" + e.name
	if b.results != nil {
		label += "　" + b.results[i].label()
	}
	return label
}

func (a *application) recycleMenu(c *ui.Context, m *ui.Menu, index int) {
	b := &a.panel
	l, entry := b.list, b.rows[index]
	n := l.selected.Len()
	enabled := b.moveToBin != nil && !a.picking && a.candidate == nil && b.pending == nil && b.recycle == nil
	detail := fmt.Sprintf("選択した %d 件", n)
	if n <= 1 {
		detail = entry.kind() + " 1 件　" + entry.name
	} else if !l.selected.Has(entry.path) {
		// Do not apply a multi-selection to an unrelated right-click.
		detail = fmt.Sprintf("選択した %d 件の上で右クリックしてください", n)
		enabled = false
	}
	item := m.Item("ごみ箱に移す")
	if name := []rune(detail); len(name) > 34 {
		item.Tooltip(detail)
		detail = string(name[:23]) + "…" + string(name[len(name)-10:])
	}
	if !item.Subtitle(detail).Disabled(!enabled).Chosen() {
		return
	}
	batch := &recycleBatch{anchor: index}
	if n <= 1 {
		batch.targets = []folderEntry{entry}
	} else {
		for _, row := range b.rows {
			if l.selected.Has(row.path) {
				batch.targets = append(batch.targets, row)
			}
		}
		if len(batch.targets) != n {
			return
		}
		if l.cursor >= 0 && l.selected.Has(b.rows[l.cursor].path) {
			batch.anchor = l.cursor
		}
	}
	b.recycle = batch
	c.Invalidate()
}

func (a *application) drawRecycle(c *ui.Context) {
	b := &a.panel
	batch := b.recycle
	n := len(batch.targets)
	open, confirm := true, false
	running := batch.cancel != nil
	done := batch.results != nil
	title := fmt.Sprintf("%d 件をごみ箱に移しますか？", n)
	hint := "フォルダーは中身も移します。対象に含まれる動画は停止します。"
	if running {
		title = fmt.Sprintf("%d 件を処理中…", n)
	} else if done {
		title = "ごみ箱への移動結果"
		hint = batch.summary
	}
	w, h := c.Size()
	width := min(620, w-100)
	ui.Modal(c.Key(batch), &open, func() {
		ui.Text(c, title).Bold().FontSize(18)
		path := ui.Text(c, b.dir).Width(width).SingleLine().TruncateMiddle()
		showFullName(c, path, b.dir)
		ui.Text(c, hint).Width(width).Role(ui.RoleStatus).Wrap()
		batch.list.Label = batch.label
		ui.List(c, &batch.list, n, func(i int) {
			entry := batch.targets[i]
			ui.Column(c).FillWidth().Padding(4).Children(func() {
				ui.Text(c, entry.kind()+"　"+entry.name).FillWidth().Wrap()
				if done {
					ui.Text(c, batch.results[i].label()).FillWidth().Wrap().Role(ui.RoleStatus)
				}
			})
		}).Width(width).Height(min(320, h-240)).Label("移動する項目")
		ui.Row(c).Width(width).Gap(12).Justify(ui.End).Children(func() {
			switch {
			case running:
				ui.Text(c, "処理が終わるまでお待ちください")
			case done:
				if ui.Button(c, "閉じる").AutoFocus().Clicked() {
					open = false
				}
			default:
				if ui.Button(c, "キャンセル").AutoFocus().Clicked() {
					open = false
				}
				confirm = ui.Button(c, fmt.Sprintf("%d 件をごみ箱に移す", n)).Clicked()
			}
		})
	}).Label(title)
	if running {
		return
	}
	if !open {
		b.recycle = nil
		if b.list != nil {
			b.list.restoreFocus = true
		} else {
			b.region.Focus(c)
		}
		c.Invalidate()
	} else if confirm && !done {
		a.runRecycle(batch)
		c.Invalidate()
	}
}

// Keep Shell work, handle probes and the directory refresh off the frame
// thread. The modal owns one immutable visit until the result is dismissed.
func (a *application) runRecycle(batch *recycleBatch) {
	b := &a.panel
	ctx, cancel := context.WithCancel(context.Background())
	batch.cancel = cancel
	post, move, dir, open, order := a.post, b.moveToBin, b.dir, b.openDir, b.order
	old := b.rows
	selected := make(map[string]bool, b.list.selected.Len())
	for path := range b.list.selected.All() {
		selected[path] = true
	}
	var player *recyclePlayer
	if p := a.current; p != nil && p.stream != nil {
		player = &recyclePlayer{source: p.source, stop: func() bool {
			stopped := make(chan bool, 1)
			post(func() {
				if a.closed || a.current != p || b.recycle != batch || a.candidate != nil {
					stopped <- false
					return
				}
				// Media Foundation shutdown may dispatch queued window events.
				a.current, a.title, a.message = nil, "", ""
				a.lastFailure = playbackSample{}
				if a.win != nil {
					a.win.SetTitle(appName)
				}
				p.close()
				a.invalidateCommentWindow()
				stopped <- !a.closed
			})
			select {
			case ok := <-stopped:
				if ok {
					player = nil
				}
				return ok
			case <-ctx.Done():
				return false
			}
		}}
	}
	go func() {
		defer cancel()
		results := make([]recycleResult, len(batch.targets))
		moved, cancelled := 0, 0
		for i, entry := range batch.targets {
			if ctx.Err() != nil {
				return
			}
			// A cancellation from the Shell also cancels the unstarted
			// remainder. A failure affects only the current item.
			if cancelled > 0 {
				results[i].cancelled = true
			} else {
				results[i] = move(ctx, entry, player)
			}
			if results[i].moved {
				moved++
			}
			if results[i].cancelled {
				cancelled++
			}
		}
		rows, err := readFolder(ctx, dir, open)
		if ctx.Err() != nil {
			return
		}
		order.sort(rows)
		list := selectionAfterRecycle(old, rows, selected, batch.anchor)
		post(func() {
			if a.closed || b.recycle != batch {
				return
			}
			batch.results, batch.cancel, batch.list = results, nil, ui.ListState{}
			batch.summary = fmt.Sprintf("成功 %d 件　失敗 %d 件　キャンセル %d 件", moved, len(results)-moved-cancelled, cancelled)
			b.message = ""
			if err != nil {
				b.message = folderError(err)
			}
			b.rows, b.list = rows, list
			b.place = folderPlace{Folder: dir}
		})
	}()
}

func selectionAfterRecycle(old, rows []folderEntry, selected map[string]bool, anchor int) *folderList {
	if len(rows) == 0 {
		return nil
	}
	indices := make(map[string]int, len(rows))
	for i, row := range rows {
		indices[row.path] = i
	}
	l := &folderList{cursor: -1}
	nearest, distance := -1, len(old)
	for i, row := range old {
		j, ok := indices[row.path]
		if !ok || !os.SameFile(row.info, rows[j].info) {
			continue
		}
		d := max(i-anchor, anchor-i)
		// Prefer a surviving selection, then the nearest original row
		// (the next row on ties). Never select a same-name replacement.
		if selected[row.path] {
			l.selected.Add(row.path)
			if l.cursor < 0 || d <= distance {
				l.cursor, distance = j, d
			}
		} else if l.cursor < 0 && d <= distance {
			nearest, distance = j, d
		}
	}
	if l.cursor < 0 && nearest >= 0 {
		l.cursor = nearest
		l.selected.Add(rows[nearest].path)
	}
	return l
}

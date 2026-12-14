package main

import (
	"fmt"

	"github.com/egoist/mygo/ui"
)

const (
	filterLoadNotice = "本文フィルターを読み込めません。元のファイルは上書きしません。"
	filterSaveNotice = "本文フィルターを保存できませんでした。一覧は変更していません。"
)

type appTextFilters struct {
	rules                  textFilters
	save                   func(textFilters) error
	done                   chan error
	writing, open          bool
	number                 int
	draft, notice, message string
	field                  ui.Handle
	list                   ui.ListState
}

// Validation, compilation and disk I/O use an immutable snapshot. Only a
// successful publication can replace the active list or start a new match.
func (a *application) changeTextFilter(number int, pattern string, remove bool) {
	e := &a.filters
	if a.closed || e.writing || e.save == nil {
		return
	}
	done := make(chan error, 1)
	e.writing, e.done, e.notice, e.message = true, done, "", ""
	current, save, post := e.rules, e.save, a.post
	go func() {
		next, reason := current.change(number, pattern, remove)
		var err error
		if reason == "" {
			err = save(next)
		}
		done <- err
		post(func() {
			if a.closed {
				return
			}
			e.writing = false
			if reason != "" {
				e.message = reason
				return
			}
			if err != nil {
				e.notice = filterSaveNotice
				return
			}
			e.rules, e.number, e.draft = next, 0, ""
			switch {
			case remove:
				e.message = "式を削除しました。"
			case number > 0:
				e.message = "式を変更しました。"
			default:
				e.message = "式を追加しました。"
				e.list.ScrollTo(len(next)-1, ui.Center)
			}
			if p := a.current; p != nil {
				p.filterText(a)
			}
		})
	}()
}

func (a *application) drawTextFilters(c *ui.Context) {
	e := &a.filters
	if ui.Button(c, "本文フィルター").Tooltip("正規表現でコメントを非表示にする").Disabled(e.save == nil || e.writing).Clicked() {
		e.open, e.number, e.draft, e.message = true, 0, "", ""
		e.list = ui.ListState{}
		e.field.Focus(c)
	}
	if !e.open {
		return
	}
	w, h := c.Size()
	width := min(640, w-100)
	ui.Modal(c, &e.open, func() {
		ui.Row(c).Gap(12).AlignItems(ui.Center).Children(func() {
			ui.Text(c, "本文フィルター").Bold().FontSize(18)
			ui.Text(c, fmt.Sprintf("%d / %d 件", len(e.rules), maxTextFilters)).TextColor(c.Theme().TextMuted)
		})
		ui.Text(c, fmt.Sprintf("いずれかの正規表現に一致するコメントを隠します。1 件 %d 文字まで。", maxPatternRunes)).Width(width).Wrap()
		ui.Row(c).Width(width).Gap(8).AlignItems(ui.Center).Children(func() {
			// MyGo counts UTF-16 units and truncates past MaxLength. Leave
			// room for an over-limit rune so a long paste cannot become valid.
			input := ui.TextInput(c, &e.draft).Bind(&e.field).Label("正規表現").Placeholder("例  ^ネタバレ|広告[0-9]+").
				MaxLength(2*maxPatternRunes + 2).Grow(1).MinWidth(0).ReadOnly(e.writing)
			if input.Changed() {
				e.message, e.notice = "", ""
			}
			action := "追加"
			if e.number != 0 {
				action = "変更を保存"
			}
			if ui.PrimaryButton(c, action).Disabled(e.writing).Clicked() || input.Submitted() {
				a.changeTextFilter(e.number, e.draft, false)
				c.Invalidate()
			}
			if e.number != 0 && ui.Button(c, "編集を中止").Disabled(e.writing).Clicked() {
				e.number, e.draft, e.message, e.notice = 0, "", "", ""
				e.field.Focus(c)
				c.Invalidate()
			}
		})
		ui.List(c, &e.list, len(e.rules), func(i int) {
			pattern := e.rules[i].String()
			ui.Row(c).FillWidth().Gap(8).Padding(4, 6).AlignItems(ui.Center).Children(func() {
				ui.Text(c, fmt.Sprintf("%d", i+1)).TextColor(c.Theme().TextMuted)
				ui.Text(c, pattern).Grow(1).MinWidth(0).SingleLine().Tooltip(pattern)
				if ui.Button(c, "編集").Label(fmt.Sprintf("式 %d を編集", i+1)).Disabled(e.writing).Clicked() {
					e.number, e.draft, e.notice = i+1, pattern, ""
					e.message = fmt.Sprintf("%d 件目を編集中", i+1)
					e.field.SelectAll(c)
					c.Invalidate()
				}
				if ui.Button(c, "削除").Label(fmt.Sprintf("式 %d を削除", i+1)).Disabled(e.writing || e.number != 0).Clicked() {
					a.changeTextFilter(i+1, "", true)
					c.Invalidate()
				}
			})
		}).Width(width).Height(min(300, h-284)).Label("登録した正規表現")
		ui.Row(c).Width(width).Gap(8).AlignItems(ui.Center).Children(func() {
			status := e.message
			if e.notice != "" {
				status = e.notice
			} else if e.writing {
				status = "保存中…"
			}
			ui.Text(c, status).Role(ui.RoleStatus).Wrap().Grow(1).MinWidth(0)
			if ui.Button(c, "閉じる").Clicked() {
				e.open = false
				c.Invalidate()
			}
		})
	}).Label("本文フィルターの管理")
}

package main

import (
	"fmt"
	"slices"
	"strings"
	"time"

	"github.com/egoist/mygo/ui"
)

const (
	posterLoadNotice  = "NGユーザーを読み込めません。投稿者を識別できるコメントと保存を停止しました。"
	posterSaveNotice  = "NGユーザーを保存できませんでした。一覧は変更していません。"
	posterLimitNotice = "登録上限に達しました。登録済み一覧から解除してください。"
)

type appPosters struct {
	entries          []posterToken
	undo             posterToken // last successful addition this session, never loaded from disk
	save             func([]posterToken) error
	done             chan error
	writing          bool
	notice, message  string
	open, registered bool
	list             ui.ListState
}

// The original cues and the queued snapshot stay immutable. Apply the
// current rules on UI delivery and after each successful list edit only.
func (p *playback) filterPosters(entries []posterToken) {
	if p.textCues == nil {
		return // local file, pending request or text filter, or demo
	}
	p.danmaku = danmakuOverlay{}
	p.cues = p.textCues
	if len(entries) == 0 {
		return
	}
	blocked := make(map[posterToken]bool, len(entries))
	for _, token := range entries {
		if token != "" {
			blocked[token] = true
		}
	}
	p.cues = slices.DeleteFunc(slices.Clone(p.textCues), func(c danmakuCue) bool {
		return blocked[c.poster]
	})
}

// Only a committed edit changes the visible list or the overlay. Keep
// playing while the worker checks for external edits and syncs the file.
func (a *application) changePoster(token posterToken, block bool) {
	e := &a.posters
	if a.closed || e.writing || e.save == nil || !validPosterToken.MatchString(string(token)) {
		return
	}
	i := slices.Index(e.entries, token)
	if (i >= 0) == block {
		return
	}
	next := slices.Clone(e.entries)
	if block {
		if len(next) >= maxBlockedPosters {
			e.notice = posterLimitNotice
			return
		}
		next = append(next, token)
	} else {
		next = slices.Delete(next, i, i+1)
	}
	done := make(chan error, 1)
	e.writing, e.done, e.notice, e.message = true, done, "", ""
	save, post := e.save, a.post
	go func() {
		err := save(next)
		done <- err
		post(func() {
			if a.closed {
				return
			}
			e.writing = false
			if err != nil {
				e.notice = posterSaveNotice
				return
			}
			e.entries = next
			e.message = "NGユーザーを解除しました。"
			if block {
				e.undo = token
				e.message = "NGユーザーを登録しました。"
			} else if e.undo == token {
				e.undo = ""
			}
			if p := a.current; p != nil {
				p.filterPosters(next)
			}
		})
	}()
}

// Show only a short local label. Selection and filtering use the full
// token, never this label, the time or the comment text.
func (token posterToken) label() string {
	if len(token) < 13 {
		return "識別情報なし"
	}
	scope := "全動画"
	if token[0] == 'v' {
		scope = "動画限定"
	}
	return scope + " " + string(token[1:13])
}

func (a *application) drawPosters(c *ui.Context) {
	e := &a.posters
	p := a.current
	label := "NGユーザー"
	moving := p != nil && p.danmaku.drag.moving && p.danmaku.drag.token != ""
	if e.writing {
		label = "NG保存中…"
	} else if moving {
		label = "NGにドロップ"
	}
	target := ui.Button(c, label).Width(122).Label("NGユーザー").
		Tooltip("弾幕をここにドラッグしてNG登録。クリックで一覧を開く").Disabled(e.save == nil || e.writing)
	if p != nil && p.visible && c.WindowActive() && !e.open && !e.writing {
		if moving {
			target.BorderColor(c.Theme().Accent)
			if _, over := ui.DragOver[*posterDrag](target); over {
				target.Background(c.Theme().Accent).TextColor(c.Theme().AccentText)
			}
		}
		if drag, ok := ui.Drop[*posterDrag](target); ok && drag == &p.danmaku.drag {
			a.changePoster(drag.token, true)
			c.Invalidate()
		}
	}
	if ui.Button(c, "NG登録を取り消す").Hidden(e.undo == "").Disabled(e.writing).Clicked() {
		a.changePoster(e.undo, false)
		c.Invalidate()
	}
	if target.Clicked() {
		e.open, e.message = true, ""
		e.registered = p == nil || len(p.cues) == 0
		e.list = ui.ListState{}
		if !e.registered && p.stream != nil {
			at := p.stream.Position().Milliseconds()
			i, _ := slices.BinarySearchFunc(p.cues, at, func(c danmakuCue, t int64) int { return int(c.start - t) })
			e.list.ScrollTo(max(0, i-1), ui.Center)
		}
	}
	if !e.open {
		return
	}
	w, h := c.Size()
	ui.Modal(c, &e.open, func() {
		ui.Row(c).Gap(10).AlignItems(ui.Center).Children(func() {
			ui.Text(c, "NGユーザー").Bold().FontSize(18)
			if ui.Button(c, "コメントから登録").Disabled(!e.registered).Clicked() {
				e.registered, e.list = false, ui.ListState{}
			}
			if ui.Button(c, fmt.Sprintf("登録済み %d 人", len(e.entries))).Label("登録済み一覧").Disabled(e.registered).Clicked() {
				e.registered, e.list = true, ui.ListState{}
			}
		})
		n := len(e.entries)
		if !e.registered {
			n = 0
			if p != nil && p.allCues != nil {
				n = len(p.cues)
			}
		}
		hint := "匿名の投稿者はこの動画だけが対象です。識別情報がない投稿者は登録できません。"
		switch {
		case e.registered && n == 0:
			hint = "登録済みのユーザーはいません。"
		case e.registered:
			hint = "登録順に表示しています。解除すると現在の動画にもすぐに反映されます。"
		case len(e.entries) >= maxBlockedPosters:
			hint = posterLimitNotice
		case n == 0:
			hint = "登録できるコメントがありません。"
		}
		width := min(680, w-100)
		ui.Text(c, hint).Width(width).Wrap().TextColor(c.Theme().TextMuted)
		ui.List(c.Key(e.registered), &e.list, n, func(i int) {
			var token posterToken
			var text, action, label string
			if e.registered {
				token = e.entries[i]
				text, action, label = token.label(), "解除", fmt.Sprintf("登録 %d を解除", i+1)
				if p != nil {
					for _, cue := range p.allCues {
						if cue.poster == token {
							text += "  ·  " + cue.body
							break
						}
					}
				}
			} else {
				cue := p.cues[i]
				token = cue.poster
				text = formatPlaybackTime(time.Duration(cue.start)*time.Millisecond) + "  " + token.label() + "  ·  " + cue.body
				action, label = "登録", fmt.Sprintf("コメント %d の投稿者を登録", int(cue.row)+1)
			}
			ui.Row(c).FillWidth().Gap(10).Padding(4, 8).AlignItems(ui.Center).Children(func() {
				text = strings.ReplaceAll(text, "\n", " ")
				ui.Text(c, text).Grow(1).MinWidth(0).SingleLine().Tooltip(text)
				disabled := e.writing || token == "" || !e.registered && len(e.entries) >= maxBlockedPosters
				if ui.Button(c.Key(token), action).Label(label).Disabled(disabled).Clicked() {
					a.changePoster(token, !e.registered)
					c.Invalidate()
				}
			})
		}).Width(width).Height(min(340, h-238)).Label("投稿者一覧")
		ui.Row(c).FillWidth().Gap(8).AlignItems(ui.Center).Children(func() {
			status := e.message
			if e.notice != "" {
				status = e.notice
			}
			if e.writing {
				status = "保存中…"
			}
			ui.Text(c, status).Role(ui.RoleStatus).Grow(1).MinWidth(0).Wrap()
			if ui.Button(c, "閉じる").Clicked() {
				e.open = false
				c.Invalidate()
			}
		})
	}).Label("NGユーザーの管理")
}

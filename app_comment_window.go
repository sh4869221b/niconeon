package main

import (
	"cmp"
	"fmt"
	"slices"
	"strings"
	"time"

	"github.com/egoist/mygo"
	"github.com/egoist/mygo/ui"
)

type commentWindow struct {
	win        *mygo.Window
	registered bool
}

func (a *application) openCommentWindow() {
	if a.closed {
		return
	}
	if a.comments == nil {
		a.comments = &commentWindow{}
		a.posters.message = ""
	}
	w := a.comments
	opts := mygo.WindowOptions{
		Title: "コメント一覧 | " + appName,
		Width: 480, Height: 560, MinWidth: 380, MinHeight: 360,
		Content: ui.View(a.drawCommentWindow),
	}
	// Prefer the freer side of the player. Leave the movie and its
	// controls in place and respect a position the viewer later chooses.
	if a.win != nil && w.win == nil {
		player := a.win.Bounds()
		area := mygo.Screen.DisplayMatching(player).WorkArea
		if area.Width >= opts.MinWidth && area.Height >= opts.MinHeight {
			left, right := player.X-area.X, area.X+area.Width-player.X-player.Width
			opts.Width = min(opts.Width, max(opts.MinWidth, left, right))
			opts.Height = min(opts.Height, area.Height)
			x := area.X + area.Width - opts.Width
			if left > right {
				x = area.X
			}
			y := player.Y + (player.Height-opts.Height)/2
			opts.Position = &mygo.Point{X: x, Y: max(area.Y, min(y, area.Y+area.Height-opts.Height))}
		}
	}
	a.showPlayerWindow(&w.win, opts, func() { a.comments = nil })
}

func (a *application) invalidateCommentWindow() {
	if w := a.comments; w != nil && w.win != nil {
		w.win.Invalidate()
	}
}

func (a *application) drawCommentWindow(c *ui.Context) {
	w, p, e := a.comments, a.current, &a.posters
	if a.closed || w == nil {
		return
	}
	ui.Column(c).Fill().Background(c.Theme().Background).Children(func() {
		ui.Row(c).FillWidth().Padding(12).Gap(8).AlignItems(ui.Center).Children(func() {
			if ui.Button(c, "コメント一覧").Disabled(!w.registered).Clicked() {
				w.registered = false
				c.Invalidate()
			}
			if ui.Button(c, fmt.Sprintf("NG登録済み %d 人", len(e.entries))).Label("登録済み一覧").Disabled(w.registered).Clicked() {
				w.registered = true
				c.Invalidate()
			}
		})
		if p != nil {
			ui.Text(c, p.file).FillWidth().Padding(0, 12, 6, 12).Bold().SingleLine().TruncateMiddle().Tooltip(p.file)
			if p.failure == "" {
				a.drawCommentStatus(c, p)
			}
		}
		ui.Divider(c)
		switch {
		case w.registered:
			a.drawRegisteredPosters(c, p)
		case p != nil && p.failure == "" && len(p.cues) != 0:
			a.drawCommentRows(c, p)
		default:
			hint := a.emptyCommentHint(p)
			ui.Column(c).FillWidth().Grow(1).MinHeight(0).Padding(20).Justify(ui.Center).AlignItems(ui.Center).
				TabStop(false).FocusRing(false).AutoFocus().Children(func() {
				ui.Text(c, hint).Role(ui.RoleStatus).Wrap().TextColor(c.Theme().TextMuted)
			})
		}
		ui.Divider(c)
		ui.Row(c).FillWidth().Shrink(0).Padding(10, 12).Gap(8).AlignItems(ui.Center).Children(func() {
			ui.Text(c, a.commentFooter()).Role(ui.RoleStatus).Grow(1).MinWidth(0).Wrap()
			if ui.Button(c, "閉じる").Clicked() || playerToggleShortcut(c, ui.KeyEscape) {
				if w.win != nil {
					w.win.Update(w.win.Close)
				} else {
					a.comments = nil
					a.menuButton.Focus()
				}
			}
		})
	})
}

func (a *application) emptyCommentHint(p *playback) string {
	switch {
	case p == nil:
		return "動画を開くと、ここにコメントが表示されます。"
	case p.failure != "":
		return p.failure
	case p.filtering != nil || p.pending != nil:
		return "" // the shared status already identifies the pending work
	case p.autoFetch && !p.visible && !a.settings.values.Offline && p.sidecar == "":
		return "コメントは未取得です。弾幕をオンにすると取得します。"
	case p.autoFetch:
		return "動画を準備中…"
	case len(p.allCues) > 0:
		return "すべてのコメントがフィルターで非表示です。"
	case p.id == "":
		return "コメントは未取得です。プレーヤーのメニューからコメントファイルや動画IDを指定できます。"
	default:
		return "表示できるコメントはありません。"
	}
}

func (a *application) commentFooter() string {
	e, p := &a.posters, a.current
	switch {
	case e.notice != "":
		return e.notice
	case e.writing:
		return "保存中…"
	case e.message != "":
		return e.message
	case a.comments.registered && len(e.entries) == 0:
		return "登録済みのユーザーはいません。"
	case a.comments.registered:
		return "登録順に表示しています。"
	case len(e.entries) >= maxBlockedPosters:
		return posterLimitNotice
	case p != nil && len(p.cues) > 0:
		return fmt.Sprintf("表示 %d 件", len(p.cues))
	default:
		return ""
	}
}

// A scrolling cue enters one second before its recorded position. The
// reading list uses the original time and the stable order of source rows.
func (cue danmakuCue) commentTime() time.Duration {
	ms := cue.start
	if cue.style.position == scrollComment {
		ms += scrollLeadMS
	}
	return time.Duration(ms) * time.Millisecond
}

type commentList struct {
	list  ui.ListState
	order []int
}

func newCommentList(p *playback) commentList {
	// Only sort indices. The immutable cues must stay in entrance order
	// for playback, including seeks and poster hit testing.
	order := make([]int, len(p.cues))
	for i := range order {
		order[i] = i
	}
	slices.SortFunc(order, func(i, j int) int { return cmp.Compare(p.cues[i].row, p.cues[j].row) })
	selected := -1
	list := ui.ListState{Selected: &selected}
	if p.stream != nil {
		i, _ := slices.BinarySearchFunc(order, p.stream.Position(), func(i int, at time.Duration) int {
			return cmp.Compare(p.cues[i].commentTime(), at)
		})
		list.ScrollTo(max(0, i-1), ui.Center)
	}
	return commentList{list, order}
}

func (a *application) drawCommentRows(c *ui.Context, p *playback) {
	// A new movie, file, lookup or filter result publishes a new slice.
	// Retire the old scroll state and pending row clicks with that slice.
	panel := ui.Column(c.Key(&p.cues[0])).FillWidth().Grow(1).MinHeight(0)
	rows := ui.Local(panel, "rows", func() commentList { return newCommentList(p) })
	panel.Children(func() {
		ui.List(c, &rows.list, len(rows.order), func(i int) {
			cue := p.cues[rows.order[i]]
			body := cue.body
			if int(cue.row) < len(p.bodies) {
				body = p.bodies[cue.row] // before the smaller overlay limits
			}
			at := cue.commentTime()
			stamp := formatPlaybackTime(at)
			if ms := at.Milliseconds() % 1000; ms != 0 {
				stamp += fmt.Sprintf(".%03d", ms)
			}
			ui.Row(c).FillWidth().Padding(6, 12).Gap(10).AlignItems(ui.Start).Children(func() {
				ui.Text(c, stamp).Width(90).SingleLine()
				ui.Column(c).Grow(1).MinWidth(0).Gap(2).Children(func() {
					ui.Text(c, body).FillWidth().Wrap()
					if !p.demo {
						color := c.Theme().TextMuted
						if *rows.list.Selected == i && rows.list.Emphasized(c) {
							color = c.Theme().AccentText
						}
						ui.Text(c, cue.poster.label()).FontSize(12).TextColor(color)
					}
				})
				if !p.demo {
					label := fmt.Sprintf("コメント %d の投稿者を登録", int(cue.row)+1)
					disabled := a.posters.save == nil || a.posters.writing || cue.poster == "" || len(a.posters.entries) >= maxBlockedPosters
					if ui.Button(c.Key(cue.poster), "登録").Label(label).Tooltip("この投稿者をNGユーザーに登録").Disabled(disabled).Clicked() {
						a.changePoster(cue.poster, true)
						c.Invalidate()
					}
				}
			})
		}).Fill().MinHeight(0).Label("時刻とコメント").AutoFocus()
	})
}

func (a *application) drawRegisteredPosters(c *ui.Context, p *playback) {
	e := &a.posters
	ui.List(c.Key("registered"), nil, len(e.entries), func(i int) {
		token := e.entries[i]
		text := token.label()
		if p != nil {
			for _, cue := range p.textCues {
				if cue.poster == token {
					text += "  ·  " + strings.ReplaceAll(cue.body, "\n", " ")
					break
				}
			}
		}
		ui.Row(c).FillWidth().Gap(10).Padding(4, 12).AlignItems(ui.Center).Children(func() {
			ui.Text(c, text).Grow(1).MinWidth(0).SingleLine().Tooltip(text)
			label := fmt.Sprintf("登録 %d を解除", i+1)
			if ui.Button(c.Key(token), "解除").Label(label).Disabled(e.save == nil || e.writing).Clicked() {
				a.changePoster(token, false)
				c.Invalidate()
			}
		})
	}).FillWidth().Grow(1).MinHeight(0).Label("投稿者一覧").Focusable().AutoFocus()
}

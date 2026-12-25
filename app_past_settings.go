package main

import (
	"slices"
	"strconv"
	"strings"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const pastGoalLabel = "過去コメントを指定件数まで自動取得"

func (a *application) setPastGoal(n int) {
	if a.closed || !validPastGoal(n) {
		return
	}
	if a.settings.values.PastCommentGoal == n && (n != 0 || !a.settings.values.RestorePastLogin && a.past.login == nil) {
		return
	}
	a.cancelPast()
	if p := a.current; p != nil {
		p.history.restore = nil
	}
	a.settings.values.PastCommentGoal = n
	if n == 0 {
		a.settings.values.RestorePastLogin = false
		a.endPastLogin(nil)
	} else if a.win != nil && a.settings.values.RestorePastLogin && a.past.login == nil {
		a.win.Update(a.restorePastLogin)
	}
	a.saveSettings(a.settings.values)
}

type pastGoalEditor struct {
	draft   string
	field   ui.Handle
	invalid bool
}

func (a *application) drawPastSettings(c *ui.Context) {
	ui.Divider(c)
	ui.Text(c, "過去コメントの自動取得").Bold().Wrap()
	e := &a.preferences.past
	apply := func(n int) {
		a.setPastGoal(n)
		e.draft, e.invalid = strconv.Itoa(n), false
		c.Invalidate()
	}
	labels := []string{"オフ", "100 件", "300 件", "500 件"}
	goal := a.settings.values.PastCommentGoal
	index := slices.Index(pastGoals, goal)
	if index < 0 {
		index = len(labels)
		labels = append(labels, strconv.Itoa(goal)+" 件")
	}
	label := labels[index]
	ui.Row(c).FillWidth().Wrap().AlignItems(ui.Center).Gap(8).Children(func() {
		if ui.Select(c, &label, labels).Width(116).Label(pastGoalLabel).Changed() {
			if i := slices.Index(labels, label); i >= 0 && i < len(pastGoals) {
				apply(pastGoals[i])
			}
		}
		input := ui.TextInput(c, &e.draft).Bind(&e.field).Width(92).Label("過去コメントの目標件数")
		if input.Changed() {
			e.invalid = false
		}
		if ui.Button(c, "件数を適用").Clicked() || input.Submitted() {
			n, err := strconv.ParseUint(strings.TrimSpace(e.draft), 10, 16)
			if err != nil || !validPastGoal(int(n)) {
				e.invalid = true
				e.field.SelectAll(c)
				c.Invalidate()
			} else {
				apply(int(n))
			}
		}
	})
	if e.invalid {
		ui.Text(c, "0～1200 の半角整数を入力してください。設定は変更していません。").Role(ui.RoleStatus).FillWidth().Wrap()
	}
	ui.Text(c, "1～1,200 件を直接入力できます（0 はオフ）。保存済みの過去分を含む目標です。").FillWidth().Wrap().TextColor(c.Theme().TextMuted)
	ui.Row(c).FillWidth().Wrap().AlignItems(ui.Center).Gap(12).Children(func() {
		if a.settings.values.Offline || a.cache.history == nil {
			return
		}
		if a.past.login == nil {
			if !a.past.clearing && !a.settings.values.ClearPastLogin && !a.past.guard.isStopped() && ui.Button(c, "ニコニコ公式ログイン").Clicked() && a.win != nil {
				a.win.Update(a.openPastLogin)
			}
			if a.win != nil && a.settings.values.RestorePastLogin && !a.settings.values.ClearPastLogin && !a.past.guard.isStopped() && ui.Button(c, "保存済みログインを確認").Clicked() {
				a.win.Update(func() { a.startPastLogin(true) })
			}
			if a.win != nil && !a.past.clearing && ui.Button(c, "ニコニコからログアウト").Clicked() {
				a.logoutPastLogin()
			}
			return
		}
		s := a.past.login
		if s.fetch != nil && s.checking == nil && ui.Button(c, "ログイン状態を再確認").Clicked() {
			a.checkPastLogin(s)
		}
		if ui.Button(c, "ニコニコからログアウト").Clicked() && a.win != nil {
			a.logoutPastLogin()
			c.Invalidate()
		}
	})
	ui.Text(c, "ログイン後に開く動画で、1 分以上の間隔を空けて最大 3 ページ取得します。進捗の確認と中止はコメント一覧から行えます。").FillWidth().Wrap().TextColor(c.Theme().TextMuted)
	state := a.pastSettingsStatus()
	ui.Text(c, state).Role(ui.RoleStatus).FillWidth().Wrap()
}

func (a *application) pastSettingsStatus() string {
	state := a.past.status
	switch {
	case a.settings.values.Offline:
		state = "オフライン中はログインも自動取得も行いません。"
	case a.cache.history == nil:
		state = "このプロファイルでは履歴を保存できません。"
	case a.past.guard.isStopped():
		state = errPastStopped.Error()
	case a.settings.values.ClearPastLogin && state == "":
		state = "前回のログアウトが完了していません。ニコニコからログアウトを押して削除を再試行できます。"
	case state == "" && a.settings.values.RestorePastLogin:
		state = "保存済みのログインは未確認です。自動取得がオフの間は起動時に確認しません。"
	case state == "":
		state = "未ログイン。公式サイトを Niconeon 専用の WebView2 プロファイルで開きます。"
	}
	return state
}

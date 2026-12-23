package main

import "slices"

const (
	posterLoadNotice  = "NGユーザーを読み込めません。投稿者を識別できるコメントと保存を停止しました。"
	posterSaveNotice  = "NGユーザーを保存できませんでした。一覧は変更していません。"
	posterLimitNotice = "登録上限に達しました。登録済み一覧から解除してください。"
)

type appPosters struct {
	entries         []posterToken
	undo            posterToken // last successful addition this session, never loaded from disk
	save            func([]posterToken) error
	done            chan error
	writing         bool
	notice, message string
}

// The original cues and the queued snapshot stay immutable. Apply the
// current rules on UI delivery and after each successful list edit only.
func (p *playback) filterPosters(entries []posterToken) {
	if p.textCues == nil {
		return // local file, pending request or text filter, or demo
	}
	p.danmaku.cancelOpening()
	p.danmaku = danmakuOverlay{posters: p.posters}
	p.density = commentDensity{}
	p.cues = p.textCues
	if len(entries) == 0 || len(p.posters) == 0 {
		return
	}
	blocked := make(map[posterToken]bool, len(entries))
	for _, token := range entries {
		if token != "" {
			blocked[token] = true
		}
	}
	p.cues = slices.DeleteFunc(slices.Clone(p.textCues), func(c danmakuCue) bool {
		return blocked[p.posters.forCue(c)]
	})
}

// Only a committed edit changes the visible list or the overlay. Keep
// playing while the worker checks for external edits and syncs the file.
func (a *application) changePoster(token posterToken, block bool) {
	e := &a.posters
	if a.closed || e.writing || e.save == nil || !validPosterToken.MatchString(string(token)) {
		return
	}
	// Either window may be the origin of this edit.
	if a.win != nil {
		a.win.Invalidate()
		a.invalidateCommentWindow()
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

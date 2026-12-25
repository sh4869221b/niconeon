package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"strings"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
)

const cacheSaveNotice = "（コメントを保存できませんでした）"

type fetchComments func(context.Context, string) (fetchedComments, error)

type commentJob struct {
	cancel     context.CancelFunc
	manualFile bool
	history    bool
	past       bool
}

func (p *playback) cancelComments() {
	p.danmaku.cancelOpening()
	if p.filtering != nil {
		p.filtering()
		p.filtering = nil
	}
	p.preparedComments, p.textCues = preparedComments{}, nil
	p.density = commentDensity{}
	p.saving = nil // Ignore notifications from a previous request.
	p.cancelLookup()
}

func (p *playback) cancelLookup() {
	if p.pending != nil {
		if p.pending.history {
			p.history.message = ""
		} else if !p.pending.manualFile {
			p.notice = ""
		}
		p.pending.cancel()
		p.pending = nil
	}
}

func (p *playback) request(raw string, a *application) {
	id := strings.ToLower(strings.TrimSpace(raw))
	// Validation belongs to the editor. Keep the active source/status intact
	// if the viewer cancels an invalid edit.
	p.invalidID = !mediafile.ValidID(id)
	if p.invalidID {
		return
	}
	p.id, p.draft, p.editing = id, id, false
	p.sidecar = "" // An explicit ID or retry bypasses automatic detection.
	p.loadComments(a)
}

func (p *playback) clearComments() {
	p.cancelComments()
	p.fileSource, p.fileStatus = "", ""
	p.history = commentHistory{}
	p.notice = ""
	p.cues, p.danmaku, p.savedNotice = nil, danmakuOverlay{}, ""
}

func (p *playback) loadComments(a *application) {
	a.invalidateCommentWindow()
	if p.sidecar != "" {
		p.readCommentFile(a, p.sidecar, true)
		return
	}
	p.lookupID(a, false)
}

// Decoder shutdown can pump queued updates after the save queues close.
// All sources, including progress reports, check ownership on the UI thread.
func (p *playback) ownsCommentJob(a *application, job *commentJob, id string) bool {
	return !a.closed && a.current == p && p.pending == job && p.id == id
}

// Toggling offline retires the guest job even on a round trip for the same ID.
func (p *playback) acceptsLookup(a *application, job *commentJob, id string, offline bool) bool {
	return p.ownsCommentJob(a, job, id) && a.settings.values.Offline == offline
}

type lookupMode uint8

const (
	guestLookup lookupMode = iota
	offlineLookup
	sidecarFallbackLookup
)

func (mode lookupMode) pendingNotice() string {
	switch mode {
	case offlineLookup:
		return "オフライン・保存分を確認中…"
	case sidecarFallbackLookup:
		return "保存分を確認中…"
	default:
		return "取得中…"
	}
}

func (mode lookupMode) notices(result commentLookup, count int) (notice, saved string) {
	err := result.err
	if mode == guestLookup && err == nil {
		if count == 0 {
			return "表示できるコメントはありません", ""
		}
		return fmt.Sprintf("コメント %d 件", count), ""
	}
	// A valid saved zero and a missing snapshot are different states.
	if result.rows != nil {
		saved = fmt.Sprintf("保存済みコメント %d 件", count)
	} else if result.fallbackErr != nil && !errors.Is(result.fallbackErr, os.ErrNotExist) {
		saved = "保存分を使えません"
	}
	if mode != guestLookup {
		if mode == offlineLookup {
			notice = "オフライン"
		}
		if err == nil {
			return notice, saved
		}
		if notice != "" {
			notice += "・"
		}
		if errors.Is(err, os.ErrNotExist) {
			return notice + "動画のみ（保存分なし）", saved
		}
		return notice + "動画のみ（保存分を使えません）", saved
	}
	switch {
	case errors.Is(err, context.DeadlineExceeded):
		return "コメント取得がタイムアウトしました", saved
	case errors.Is(err, context.Canceled):
		return "コメント取得をキャンセルしました", saved
	default:
		return err.Error(), saved
	}
}

// Capture source selection, login and worker inputs once. An unusable
// sidecar may consult the cache, but cannot trigger a guest request.
func (p *playback) lookupID(a *application, localFallback bool) {
	history := p.planHistory(a)
	p.clearComments()
	p.autoFetch = false
	id := p.id
	mode := guestLookup
	if a.settings.values.Offline {
		mode = offlineLookup
	} else if localFallback {
		mode = sidecarFallbackLookup
	}
	p.notice = mode.pendingNotice()
	ctx, cancel := context.WithCancel(context.Background())
	job := &commentJob{cancel: cancel}
	p.pending = job
	fetch, cache, post := a.fetch, a.cache.reader(id), a.post
	canImport := a.cache.history != nil
	go func() {
		defer cancel()
		result := cache.lookup(ctx, id, mode != guestLookup, fetch)
		prepared := prepareComments(result.rows)
		var seed []timedComment
		if canImport && result.snapshot != nil {
			seed = historySeed(result.rows)
		}
		post(func() {
			if !p.acceptsLookup(a, job, id, mode == offlineLookup) {
				return
			}
			p.pending = nil
			if result.rows != nil {
				p.installComments(a, prepared)
			}
			p.notice, p.savedNotice = mode.notices(result, len(prepared.allCues))
			if mode != guestLookup || result.err != nil {
				return
			}
			if result.snapshot != nil {
				p.history.seed = seed
				p.saveGuestComments(a, job, *result.snapshot)
			}
			history.resume(a, p, job)
		})
	}()
}

func (p *playback) saveGuestComments(a *application, job *commentJob, snapshot commentSnapshot) {
	if a.cache.save == nil {
		return
	}
	p.saving = job
	post := a.post
	accepted := a.cache.enqueue(snapshot, func() {
		post(func() {
			if p.saving == job {
				p.notice += cacheSaveNotice
			}
		})
	})
	if !accepted {
		p.notice += cacheSaveNotice
	}
}

// Hold the original text and poster tokens for future edits without retaining
// the commands, metadata or the whole queued cache snapshot.
type preparedComments struct {
	allCues []danmakuCue
	bodies  []string
	posters posterByRow
}

func prepareComments(rows []timedComment) preparedComments {
	bodies := make([]string, len(rows))
	var posters posterByRow
	for i := range rows {
		bodies[i] = rows[i].Body
		if rows[i].poster != "" {
			if posters == nil {
				posters = make(posterByRow, len(rows))
			}
			posters[i] = rows[i].poster
		}
	}
	return preparedComments{makeDanmakuCues(rows), bodies, posters}
}

// Cues refer to original rows by index. Install the three slices together,
// then apply the filters that are current on the player thread.
func (p *playback) installComments(a *application, rows preparedComments) {
	p.preparedComments = rows
	p.filterText(a)
}

// All sources and successful edits use the same path. Keep the last
// complete overlay during an edit. A new source starts with no visible cues
// until its text matches are known. Never run regexps in the frame loop.
func (p *playback) filterText(a *application) {
	if p.allCues == nil {
		return // demo or no comments loaded yet
	}
	if p.filtering != nil {
		p.filtering()
		p.filtering = nil
	}
	rules, cues, bodies, post := a.filters.rules, p.allCues, p.bodies, a.post
	if len(rules) == 0 || len(cues) == 0 {
		p.textCues = cues
		p.filterPosters(a.posters.entries)
		return
	}
	ctx, cancel := context.WithCancel(context.Background())
	p.filtering = cancel
	go func() {
		visible := rules.filter(ctx, cues, bodies)
		if ctx.Err() != nil {
			return
		}
		post(func() {
			defer cancel()
			if ctx.Err() != nil || a.closed || a.current != p {
				return
			}
			p.filtering = nil
			p.textCues = visible
			p.filterPosters(a.posters.entries)
		})
	}()
}

package main

import (
	"context"
	"fmt"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconico-mygo-shared/mygo"
)

func (p *playback) usingCommentFile() bool {
	return p.fileSource != "" || p.pending != nil && p.pending.manualFile
}

func (a *application) chooseComments(p *playback) {
	id := p.id
	filter := mygo.FileFilter{Name: "ニコニココメント（JSON）", Extensions: []string{"json"}}
	a.pickFile("コメントを開く", filter, func(paths []string, err error) {
		// A nested picker can outlive the playback that opened it.
		if a.current == p && p.id == id && p.failure == "" && a.candidate == nil {
			p.selectComments(a, paths, err)
		}
	})
}

func (p *playback) selectComments(a *application, paths []string, err error) {
	if err == nil && len(paths) == 0 {
		return // Cancel never changes the current source or pending work.
	}
	if err != nil {
		p.fileStatus = "ファイル選択画面を開けませんでした"
		return
	}
	if len(paths) != 1 {
		p.fileStatus = errCommentFilePath.Error()
		return
	}

	if p.id == "" {
		if _, conflict := mediafile.VideoID(p.file); conflict {
			p.fileStatus = "動画のファイル名に複数の動画IDがあります。動画IDを指定してください"
			return
		}
	}
	p.sidecar = ""
	p.readCommentFile(a, paths[0], false)
}

func (p *playback) readCommentFile(a *application, path string, automatic bool) {
	// Retire a pending lookup without clearing the last good picture.
	// File data has no path to the guest cache, including on failure.
	p.cancelLookup()
	p.autoFetch = false
	ctx, cancel := context.WithCancel(context.Background())
	job := &commentJob{cancel: cancel, manualFile: !automatic}
	p.pending, p.fileStatus = job, "コメントファイルを読み込み中…"
	id, files, post := p.id, a.files, a.post
	go func() {
		defer cancel()
		rows, matched, err := files.read(ctx, path, id)
		if ctx.Err() != nil {
			return
		}
		cues, bodies, posters := prepareComments(rows)
		if err == nil && (len(cues) == 0 || len(cues) != len(rows)) {
			err = errCommentFileRow
		}
		post(func() {
			if a.closed || a.current != p || p.pending != job || p.id != id {
				return
			}
			p.pending = nil
			if err != nil {
				if automatic {
					p.sidecarFallback(a, err)
				} else {
					p.fileStatus = err.Error()
				}
				return
			}
			p.clearComments()
			p.sidecar = ""
			check := "動画ID未照合"
			if matched {
				check = "動画ID一致"
			}
			p.fileSource = fmt.Sprintf("ファイル %d 件（%s）", len(cues), check)
			if automatic {
				p.fileSource = "同名" + p.fileSource
			}
			p.allCues, p.bodies, p.posters = cues, bodies, posters
			p.filterText(a)
		})
	}()
}

func (p *playback) sidecarFallback(a *application, err error) {
	if p.id == "" {
		p.notice = "ID なし・ローカル再生"
	}
	if err == errCommentFileMissing {
		// Resume the ordinary ID path on the next frame. In particular an
		// online request must still wait while the overlay is hidden.
		p.sidecar, p.fileStatus = "", ""
		p.autoFetch = p.id != ""
		return
	}
	// A present but unusable file permits a read of this video's cache
	// only. Never use an ID found inside the file for a lookup.
	if p.id != "" {
		p.lookupID(a, true)
	}
	p.fileStatus = "同名ファイル：" + err.Error()
}

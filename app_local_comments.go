package main

import (
	"context"
	"fmt"

	"github.com/egoist/mygo"
)

func (p *playback) usingCommentFile() bool {
	return p.fileSource != "" || p.pending != nil && p.pending.file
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
		if _, conflict := fileVideoID(p.file); conflict {
			p.fileStatus = "動画のファイル名に複数の動画IDがあります。動画IDを指定してください"
			return
		}
	}
	// Retire a pending lookup without clearing the last good picture.
	// File data has no path to the guest cache, including on failure.
	p.cancelLookup()
	p.autoFetch = false
	ctx, cancel := context.WithCancel(context.Background())
	job := &commentJob{cancel: cancel, file: true}
	p.pending, p.fileStatus = job, "コメントファイルを読み込み中…"
	id, path, files, post := p.id, paths[0], a.files, a.post
	go func() {
		defer cancel()
		rows, matched, err := files.read(ctx, path, id)
		if ctx.Err() != nil {
			return
		}
		cues, bodies := prepareComments(rows)
		if err == nil && (len(cues) == 0 || len(cues) != len(rows)) {
			err = errCommentFileRow
		}
		post(func() {
			if a.closed || a.current != p || p.pending != job || p.id != id {
				return
			}
			p.pending = nil
			if err != nil {
				p.fileStatus = err.Error()
				return
			}
			p.clearComments()
			check := "動画ID未照合"
			if matched {
				check = "動画ID一致"
			}
			p.fileSource = fmt.Sprintf("ファイル %d 件（%s）", len(cues), check)
			p.allCues, p.bodies = cues, bodies
			p.filterText(a)
		})
	}()
}

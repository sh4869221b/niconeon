package main

import (
	"context"
	"errors"
	"time"
)

const cacheSaveNotice = "（コメントを保存できませんでした）"

// Wait for a previously accepted save of this ID only on failure. A fast
// retry must not resurrect older comments while a newer snapshot (including
// a successful zero) is being published.
type commentReader struct {
	load    func(string) (commentSnapshot, error)
	written <-chan struct{}
}

func (r commentReader) fallback(ctx context.Context, id string, failure error) []timedComment {
	if r.load == nil || failure == nil || errors.Is(failure, context.Canceled) || errors.Is(failure, errInvalidID) {
		return nil
	}
	if r.written != nil {
		select {
		case <-r.written:
		case <-ctx.Done():
			return nil
		}
	}
	if ctx.Err() != nil {
		return nil
	}
	s, err := r.load(id)
	if err != nil || s.id != id {
		return nil
	}
	return s.rows // A valid saved zero is a non-nil empty slice.
}

// Only the UI may enqueue a completed, still-current guest request. Slow
// storage must not hold up playback, or retain unbounded response data.
type appCommentCache struct {
	load    func(string) (commentSnapshot, error)
	save    func(commentSnapshot) error
	writing map[string]<-chan struct{}
	queue   chan func()
	done    chan struct{}
}

// Capture the two values on the UI thread. Workers never access the map.
func (w *appCommentCache) reader(id string) commentReader {
	return commentReader{w.load, w.writing[id]}
}

func (w *appCommentCache) enqueue(s commentSnapshot, p *playback, job *commentJob, post func(func())) {
	if w.save == nil {
		return
	}
	if w.queue == nil {
		w.writing = make(map[string]<-chan struct{})
		w.queue = make(chan func(), 2)
		w.done = make(chan struct{})
		go func() {
			defer close(w.done)
			for write := range w.queue {
				write()
			}
		}()
	}
	p.saving = job
	written := make(chan struct{})
	select {
	case w.queue <- func() {
		err := w.save(s)
		close(written)
		if err != nil {
			post(func() {
				if p.saving == job {
					p.notice += cacheSaveNotice
				}
			})
		}
	}:
		// Keep only outstanding writes plus this one, bounded by the queue.
		for id, done := range w.writing {
			select {
			case <-done:
				delete(w.writing, id)
			default:
			}
		}
		w.writing[s.id] = written
	default:
		p.notice += cacheSaveNotice
	}
}

// Share the existing shutdown deadline with settings. A cache write is
// best effort and never changes the player's settings exit status.
func (w *appCommentCache) wait(timeout time.Duration) {
	if w.done != nil {
		select {
		case <-w.done:
		case <-time.After(timeout):
		}
	}
}

package main

import (
	"context"
	"errors"
	"os"
	"time"
)

// A fast retry must not resurrect older comments while a newer snapshot
// (including a successful zero) of the same ID is being published.
type commentReader struct {
	load    func(string) (commentSnapshot, error)
	written <-chan struct{}
}

func (r commentReader) read(ctx context.Context, id string) ([]timedComment, error) {
	if r.load == nil {
		return nil, os.ErrNotExist
	}
	if r.written != nil {
		select {
		case <-r.written:
		case <-ctx.Done():
			return nil, ctx.Err()
		}
	}
	if ctx.Err() != nil {
		return nil, ctx.Err()
	}
	s, err := r.load(id)
	if err != nil {
		return nil, err
	}
	if s.id != id || s.rows == nil {
		return nil, errInvalidCommentCache
	}
	return s.rows, nil // A valid saved zero is a non-nil empty slice.
}

type commentLookup struct {
	rows        []timedComment
	snapshot    *commentSnapshot
	err         error
	fallbackErr error // A failed cache read must not hide the original network failure.
}

// Only a complete online result may supply a new snapshot. A network
// timeout can still use the cache, but cancellation invalidates both paths.
func (r commentReader) lookup(ctx context.Context, id string, cacheOnly bool, fetch fetchComments) commentLookup {
	if cacheOnly {
		rows, err := r.read(ctx, id)
		return commentLookup{rows: rows, err: err}
	}
	if ctx.Err() != nil {
		return commentLookup{err: ctx.Err()}
	}
	online, stop := context.WithTimeout(ctx, 25*time.Second)
	result, err := fetch(online, id)
	fetchedAt := time.Now().UTC()
	if online.Err() != nil {
		err = online.Err()
	}
	stop()
	if err != nil {
		if errors.Is(err, context.Canceled) || errors.Is(err, errInvalidID) {
			return commentLookup{err: err}
		}
		rows, fallbackErr := r.read(ctx, id)
		return commentLookup{rows: rows, err: err, fallbackErr: fallbackErr}
	}
	var snapshot *commentSnapshot
	if result.cacheable {
		snapshot = &commentSnapshot{id, fetchedAt, result.rows}
	}
	return commentLookup{rows: result.rows, snapshot: snapshot}
}

// Only the UI may enqueue a completed, still-current guest request. Slow
// storage must not hold up playback, or retain unbounded response data.
type appCommentCache struct {
	history *historyStore
	load    func(string) (commentSnapshot, error)
	save    func(commentSnapshot, *commentWrites) error
	session *commentWrites
	writing map[string]<-chan struct{}
	queue   chan func()
	done    chan struct{}
}

func (w *appCommentCache) stopWrites() {
	if s := w.session; s != nil {
		s.stop()
		w.session = nil
		clear(w.writing)
	}
}

// Capture the two values on the UI thread. Workers never access the map.
func (w *appCommentCache) reader(id string) commentReader {
	return commentReader{w.load, w.writing[id]}
}

// enqueue reports immediate queue saturation to the caller. For an accepted
// save, failed runs on the writer goroutine only while the session is active.
func (w *appCommentCache) enqueue(s commentSnapshot, failed func()) bool {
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
	if w.session == nil {
		w.session = &commentWrites{}
	}
	session := w.session
	written := make(chan struct{})
	select {
	case w.queue <- func() {
		if !session.active() {
			close(written)
			return
		}
		err := w.save(s, session)
		close(written)
		if err != nil && session.active() {
			failed()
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
		return true
	default:
		return false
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

package main

import (
	"context"
	"errors"
	"os"
	"sync"
	"time"
)

const cacheSaveNotice = "（コメントを保存できませんでした）"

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
func (r commentReader) lookup(ctx context.Context, id string, offline bool, fetch fetchComments) commentLookup {
	if offline {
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

// Accepted saves normally drain even across video changes and shutdown.
// Entering offline mode retires the entire previous online session, even
// if the user immediately goes online again. Only the final link/rename
// contends with the toggle, never encoding, file sync or lock retries.
type commentWrites struct {
	mu      sync.Mutex
	stopped bool
}

func (s *commentWrites) active() bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	return !s.stopped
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
		s.mu.Lock()
		s.stopped = true
		s.mu.Unlock()
		w.session = nil
		clear(w.writing)
	}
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

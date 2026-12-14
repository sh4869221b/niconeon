package main

import "time"

const cacheSaveNotice = "（コメントを保存できませんでした）"

// Only the UI may enqueue a completed, still-current guest request. Slow
// storage must not hold up playback, or retain unbounded response data.
type commentWriter struct {
	save  func(commentSnapshot) error
	queue chan func()
	done  chan struct{}
}

func (w *commentWriter) enqueue(s commentSnapshot, p *playback, job *commentJob, post func(func())) {
	if w.save == nil {
		return
	}
	if w.queue == nil {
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
	select {
	case w.queue <- func() {
		if w.save(s) != nil {
			post(func() {
				if p.saving == job {
					p.notice += cacheSaveNotice
				}
			})
		}
	}:
	default:
		p.notice += cacheSaveNotice
	}
}

// Share the existing shutdown deadline with settings. A cache write is
// best effort and never changes the player's settings exit status.
func (w *commentWriter) wait(timeout time.Duration) {
	if w.done != nil {
		select {
		case <-w.done:
		case <-time.After(timeout):
		}
	}
}

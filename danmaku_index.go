package main

import (
	"cmp"
	"math"
	"slices"
)

// Count reservations by their vertical boundaries. Adjacent equal-depth
// bands need no internal boundary, even when they belong to different cues.
type coverage []overlapEdge

func (b *coverage) change(y float32, delta int) {
	k, found := slices.BinarySearchFunc(*b, y, func(e overlapEdge, y float32) int { return cmp.Compare(e.y, y) })
	if !found {
		*b = slices.Insert(*b, k, overlapEdge{y: y, delta: delta})
		return
	}
	(*b)[k].delta += delta
	if (*b)[k].delta == 0 {
		*b = slices.Delete(*b, k, k+1)
	}
}

func (b *coverage) add(c commentBox, delta int) {
	b.change(c.y, delta)
	b.change(c.y+c.height, -delta)
}

// Merge sorted boundaries without expanding multiple reservations at
// the same height. Only the hard constraints contribute to overflow cost.
func (p *danmakuPlacement) include(bands coverage, optional bool) {
	if len(bands) == 0 {
		return
	}
	old, out := p.edges, p.scratch[:0]
	for _, e := range bands {
		if optional {
			e.extra, e.delta = e.delta, 0
		}
		for len(old) > 0 && old[0].y < e.y {
			out = append(out, old[0])
			old = old[1:]
		}
		if len(old) > 0 && old[0].y == e.y {
			e.delta += old[0].delta
			e.extra += old[0].extra
			old = old[1:]
		}
		if e.delta != 0 || e.extra != 0 {
			out = append(out, e)
		}
	}
	p.edges, p.scratch = append(out, old...), p.edges[:0]
}

// Both scrolling labels take D milliseconds to cross W pixels. For a
// separation d in their starts the two endpoint gaps are (W+w)*d/D-w,
// once for each label's width w. Each endpoint clears a margin at the
// first integer millisecond at or after D*(w+margin)/(W+w).
func (b commentBox) clearance(width, margin float32) int64 {
	w := float64(b.width)
	ms := float64(scrollLifetime) * (w + float64(margin)) / (float64(width) + w)
	return min(scrollLifetime, int64(math.Ceil(ms)))
}

// A previous scrolling label blocks if it has not fully entered yet OR
// if this label would catch it. Move labels from the first set into a
// suffix index once, when their right edge clears the entrance. Query the
// suffix that the new width can catch. The two sets are disjoint.
type scrollIndex struct {
	next     int
	entering coverage
	clearAt  [][]int
	released []coverage // Fenwick tree in reverse entrance order
}

func (s *scrollIndex) release(k int, b commentBox) {
	for j := len(s.released) - 1 - k; j < len(s.released); j += j & -j {
		s.released[j].add(b, 1)
	}
}

func (s *scrollIndex) collect(p *danmakuPlacement, cues []danmakuCue, i int, width, margin float32, optional bool) {
	c := p.boxes[i]
	lowerBound := func(t int64) int {
		k, _ := slices.BinarySearchFunc(cues, t, func(c danmakuCue, t int64) int { return cmp.Compare(c.start, t) })
		return k
	}
	// Positions survive a seek. When entering a previously unvisited
	// earlier region, reconstruct the index from its live predecessors.
	if s.released == nil || i < s.next {
		*s = scrollIndex{next: lowerBound(c.start - scrollLifetime + 1), clearAt: make([][]int, len(cues)), released: make([]coverage, len(cues)+1)}
	}
	for s.next < i {
		k := s.next
		b := p.boxes[k]
		if b.position == scrollComment && b.end > c.start && b.width > 0 && b.height > 0 {
			at := b.start + b.clearance(width, margin)
			if at <= c.start {
				s.release(k, b.commentBox)
			} else {
				s.entering.add(b.commentBox, 1)
				if j := lowerBound(at); j < len(cues) {
					s.clearAt[j] = append(s.clearAt[j], k)
				}
			}
		}
		s.next++
		for _, j := range s.clearAt[s.next] {
			prev := p.boxes[j].commentBox
			s.entering.add(prev, -1)
			s.release(j, prev)
		}
		s.clearAt[s.next] = nil
	}
	p.include(s.entering, optional)
	first := lowerBound(c.start - c.clearance(width, margin) + 1)
	for j := len(cues) - first; j > 0; j -= j & -j {
		p.include(s.released[j], optional)
	}
}

// Fixed captions can already be reserved beyond the current frame.
// Index them separately by entrance order, so a query can exclude an
// entire time range, or include its coverage without visiting each label.
type fixedIndex struct {
	child              [2]*fixedIndex
	first, last        int
	minWidth, maxWidth float32
	bands              coverage
}

func (f *fixedIndex) add(i, lo, hi int, b commentBox) {
	if f.minWidth == 0 {
		f.first, f.last, f.minWidth = i, i, b.width
	}
	f.first, f.last = min(f.first, i), max(f.last, i)
	f.minWidth, f.maxWidth = min(f.minWidth, b.width), max(f.maxWidth, b.width)
	f.bands.add(b, 1)
	if hi-lo <= 1 {
		return
	}
	mid := (lo + hi) / 2
	n := 0
	if i < mid {
		hi = mid
	} else {
		n = 1
		lo = mid
	}
	if f.child[n] == nil {
		f.child[n] = new(fixedIndex)
	}
	f.child[n].add(i, lo, hi, b)
}

func (f *fixedIndex) collect(p *danmakuPlacement, c plannedComment, end int, width, margin float32) {
	if f == nil || f.minWidth == 0 || f.first >= end || p.boxes[f.last].end <= c.start {
		return
	}
	a, b := p.boxes[f.first], p.boxes[f.last]
	if f.first == f.last {
		if gap := c.horizontalGap(a, width); gap < margin {
			p.include(f.bands, gap >= labelWidthAllowance)
		}
		return
	}
	if f.last < end && a.end > c.start {
		if c.position != scrollComment {
			p.include(f.bands, false)
			return
		}
		// The moving label is furthest right at the earliest start
		// and furthest left at the latest end. Check the widest fixed
		// text for a guaranteed miss, the narrowest for a guaranteed hit.
		left := (width - f.maxWidth) / 2
		best := max(c.x(min(c.end, b.end), width)-left-f.maxWidth, left-c.x(max(c.start, a.start), width)-c.width)
		if best >= margin {
			return
		}
		a.width, b.width = f.minWidth, f.minWidth
		worst := max(c.horizontalGap(a, width), c.horizontalGap(b, width))
		if worst < labelWidthAllowance || best >= labelWidthAllowance && worst < margin {
			p.include(f.bands, best >= labelWidthAllowance)
			return
		}
	}
	for _, child := range f.child {
		child.collect(p, c, end, width, margin)
	}
}

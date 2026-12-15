package main

import (
	"cmp"
	"math"
	"slices"
)

type verticalBand struct{ top, bottom float32 }

// Hundreds of fitted labels can each have a different fractional height.
// Keep the first reservations in any lifetime exact. Beyond that, bound
// the number of distinct edges by rounding reservations outwards. This
// never clears occupied pixels or changes the measured box used to paint.
// Use the entrance index (not cache state or the number of previous draws)
// so pre-reserving a fixed caption and replaying it produce the same band.
const exactReservations = 192

func (c plannedComment) reservation(cues []danmakuCue, i int, height float32) verticalBand {
	b := verticalBand{c.y, c.y + c.height}
	if i < exactReservations || c.start-cues[i-exactReservations].start >= scrollLifetime {
		return b
	}
	unit := math.Ceil(float64(height) / exactReservations)
	b.top = float32(math.Floor(float64(b.top)/unit) * unit)
	b.bottom = min(height, float32(math.Ceil(float64(b.bottom)/unit)*unit))
	return b
}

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

func (b *coverage) add(c verticalBand, delta int) {
	b.change(c.top, delta)
	b.change(c.bottom, -delta)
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

func (s *scrollIndex) release(k int, b verticalBand) {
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
				s.release(k, b.band)
			} else {
				s.entering.add(b.band, 1)
				if j := lowerBound(at); j < len(cues) {
					s.clearAt[j] = append(s.clearAt[j], k)
				}
			}
		}
		s.next++
		for _, j := range s.clearAt[s.next] {
			prev := p.boxes[j].band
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

// For crossings with fixed captions, keep disjoint power-of-two
// groups of assigned indices of each motion type. A new caption
// only changes the groups it joins. Within a group we may partition by
// width as well as time without changing placement or paint order.
type placementGroup struct {
	rows               []int
	child              [2]*placementGroup
	first, last        int
	minWidth, maxWidth float32
	bands              coverage
}

func (p *danmakuPlacement) addGroup(groups []*placementGroup, i int) []*placementGroup {
	rows := []int{i}
	for n := len(groups); n > 0 && len(groups[n-1].rows) == len(rows); n-- {
		rows = append(groups[n-1].rows, rows...)
		groups[n-1] = nil
		groups = groups[:n-1]
	}
	return append(groups, summarizeGroup(p.boxes, rows))
}

func summarizeGroup(boxes []plannedComment, rows []int) *placementGroup {
	g := &placementGroup{rows: rows, first: rows[0], last: rows[0], minWidth: boxes[rows[0]].width}
	for _, i := range rows {
		b := boxes[i].commentBox
		g.first, g.last = min(g.first, i), max(g.last, i)
		g.minWidth, g.maxWidth = min(g.minWidth, b.width), max(g.maxWidth, b.width)
		g.bands.add(boxes[i].band, 1)
	}
	return g
}

func (f *placementGroup) collect(p *danmakuPlacement, c plannedComment, end int, width, margin float32) {
	if f.first >= end || p.boxes[f.last].end <= c.start {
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
		if c.position != scrollComment && a.position != scrollComment {
			p.include(f.bands, false)
			return
		}
		// For either crossing direction, delaying the other label
		// decreases the first signed gap and increases the second.
		// The widest label bounds both gaps from below, the narrowest
		// bounds them from above. Descend only if the bounds disagree.
		a.width, b.width = f.maxWidth, f.maxWidth
		_, firstGap := c.sideGaps(a, width)
		lastGap, _ := c.sideGaps(b, width)
		best := max(firstGap, lastGap)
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
	// Only ambiguous groups need children. Split on the larger
	// horizontal spread. Compare the distance travelled between the
	// first and last entries with half the difference in fixed widths.
	// Split by time at lifetime boundaries.
	if f.child[0] == nil {
		movingWidth := c.width
		if a.position == scrollComment {
			movingWidth = f.maxWidth
		}
		dx := float32(b.start-a.start) * (width + movingWidth) / float32(scrollLifetime)
		if f.last < end && a.end > c.start && dx < (f.maxWidth-f.minWidth)/2 {
			slices.SortFunc(f.rows, func(i, j int) int {
				if order := cmp.Compare(p.boxes[i].width, p.boxes[j].width); order != 0 {
					return order
				}
				return cmp.Compare(i, j)
			})
		} else {
			slices.Sort(f.rows)
		}
		mid := len(f.rows) / 2
		f.child[0] = summarizeGroup(p.boxes, f.rows[:mid])
		f.child[1] = summarizeGroup(p.boxes, f.rows[mid:])
	}
	for _, child := range f.child {
		child.collect(p, c, end, width, margin)
	}
}

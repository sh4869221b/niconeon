package main

import (
	"cmp"
	"slices"
)

// A slot belongs to an index in the current, filtered entrance order.
// A fixed caption may be positioned ahead of its turn to paint.
type plannedComment struct {
	commentBox
	band     verticalBand
	position commentPosition
	visited  bool
}

type danmakuPlacement struct {
	boxes            []plannedComment
	fixedOrder       []int
	cuts             []int64
	cut, nextCut     int64
	moving           [2]scrollIndex // actual width, then preferred horizontal margin
	fixed, scrolling []*placementGroup
	// Scratch for one placement. No glyphs or source text are retained.
	edges, scratch []overlapEdge
}

// A long chain of displacements could require shaping the entire video
// on a first seek. Break it at the same media times for playback and
// seeking. Count expirations, not entrances: fixed and moving labels can
// exit in a different order. Only timestamps are needed for this pass.
const placementHistory = 192

func placementCuts(cues []danmakuCue) []int64 {
	if len(cues) <= placementHistory {
		return nil
	}
	ends := make([]int64, len(cues))
	for i := range cues {
		ends[i] = cues[i].end
	}
	slices.Sort(ends)
	var cuts []int64
	started, base := 0, 0
	for i, at := range ends {
		ended := i + 1
		if ended == len(cues) || ends[ended] == at {
			continue
		}
		for started < len(cues) && cues[started].start < at {
			started++
		}
		live := started - ended
		// restart already stops at a gap of a full scrolling lifetime.
		if live == 0 && cues[started].start-cues[started-1].start >= scrollLifetime {
			base = ended
			continue
		}
		// Keep less than one history budget of expired work, or less
		// than the work of displaying the current burst. Rebuilding
		// survivors then costs at most one placement per expiration.
		if ended-base >= max(placementHistory, live) {
			cuts = append(cuts, at)
			base = ended
		}
	}
	return cuts
}

func (p *danmakuPlacement) outside(ms int64) bool {
	return ms < p.cut || p.nextCut != 0 && ms >= p.nextCut
}

// Reuse positions inside one interval. At its boundary, lay out all
// surviving labels in entrance order, retaining their original clocks.
func (p *danmakuPlacement) restart(cues []danmakuCue, ms int64, resized bool) int {
	if len(p.boxes) != len(cues) {
		p.cuts = placementCuts(cues)
		resized = true
	}
	if resized || p.outside(ms) {
		n, _ := slices.BinarySearch(p.cuts, ms+1)
		p.cut, p.nextCut = 0, 0
		if n > 0 {
			p.cut = p.cuts[n-1]
		}
		if n < len(p.cuts) {
			p.nextCut = p.cuts[n]
		}
		p.boxes = slices.Grow(p.boxes[:0], len(cues))[:len(cues)]
		clear(p.boxes)
		p.moving = [2]scrollIndex{}
		p.fixed, p.scrolling = nil, nil
		p.fixedOrder = p.fixedOrder[:0]
		for i, c := range cues {
			if c.end > p.cut && c.style.position != scrollComment {
				p.fixedOrder = append(p.fixedOrder, i)
			}
		}
	}
	first, _ := slices.BinarySearchFunc(cues, ms-scrollLifetime+1, func(c danmakuCue, t int64) int {
		return cmp.Compare(c.start, t)
	})
	for first < len(cues) && cues[first].end <= ms {
		first++
	}
	if first < len(cues) && cues[first].start <= ms {
		for first > 0 && !p.boxes[first-1].visited && cues[first-1].start+scrollLifetime > max(cues[first].start, p.cut) {
			first--
		}
	}
	return first
}

func (d *danmakuOverlay) placeCue(cues []danmakuCue, i int, m commentMeasure) commentBox {
	p := &d.placement
	p.boxes[i].visited = true
	if p.boxes[i].end != 0 {
		return p.boxes[i].commentBox
	}
	// Grant priority to the next four fixed captions along this path.
	// All entrances processed in a frame refer to at most the same four
	// still-future slots. Count slots even on cache hits so a cold seek
	// and warm playback make exactly the same decisions.
	end := i
	if cues[i].style.position == scrollComment {
		first, _ := slices.BinarySearch(p.fixedOrder, i)
		for _, j := range p.fixedOrder[first:min(first+danmakuMeasuresPerFrame, len(p.fixedOrder))] {
			if cues[j].start >= cues[i].end {
				break
			}
			if p.boxes[j].end == 0 {
				p.place(cues, j, i, d.reservationMeasure(cues[j]), d.width, d.height)
			}
			end = j + 1
		}
	}
	return p.place(cues, i, end, m, d.width, d.height)
}

// Leave prepared dimensions available until measureLayout admits
// the reserved caption to the paint list.
func (d *danmakuOverlay) reservationMeasure(c danmakuCue) commentMeasure {
	key := c.measureKey()
	if m, ok := d.cachedMeasure(key); ok {
		return m
	}
	if m, ok := d.prewarm.prepared[key]; ok {
		return m
	}
	// Required geometry gets this frame's lookahead allowance. Do not
	// start an additional speculative pass. Cache the numeric result so
	// repeated text and the eventual entrance do not measure it again.
	if c.start > d.last {
		d.prewarm.frame = d.prewarm.drawFrame
	}
	return d.measure(c)
}

func (p *danmakuPlacement) place(cues []danmakuCue, i, end int, m commentMeasure, width, height float32) commentBox {
	cue := cues[i]
	c := &p.boxes[i]
	c.commentBox = commentBox{row: cue.row, start: cue.start, end: cue.end, width: m.width, height: m.height}
	c.position = cue.style.position
	if c.width <= 0 || c.height <= 0 {
		return c.commentBox
	}
	if c.height < height {
		p.edges = p.edges[:0]
		margin := max(4, height/30)
		fixedEnd := i
		if c.position == scrollComment {
			fixedEnd = end
			p.moving[0].collect(p, cues, i, width, labelWidthAllowance, false)
			p.moving[1].collect(p, cues, i, width, margin, true)
		} else {
			// A later fixed caption avoids moving labels that were already
			// placed before it got priority.
			for _, group := range p.scrolling {
				group.collect(p, *c, end, width, margin)
			}
		}
		for _, group := range p.fixed {
			group.collect(p, *c, fixedEnd, width, margin)
		}
		if c.position == bottomComment {
			// Search from the bottom using the same preferred-edge rule.
			for j := range p.edges {
				e := &p.edges[j]
				e.y, e.delta, e.extra = height-e.y, -e.delta, -e.extra
			}
			slices.Reverse(p.edges)
			c.y = height - c.height - p.chooseY(c.height, height)
		} else {
			c.y = p.chooseY(c.height, height)
		}
	}
	c.band = c.reservation(cues, i, height)
	if c.position != scrollComment {
		p.fixed = p.addGroup(p.fixed, i)
	} else if len(p.fixedOrder) > danmakuMeasuresPerFrame {
		p.scrolling = p.addGroup(p.scrolling, i)
	}
	return c.commentBox
}

// The signed gap of two linearly moving intervals over their shared
// lifetime. A nonnegative gap requires the same interval to stay to the
// left at both ends. This catches passes even between two clear endpoints.
func (c plannedComment) horizontalGap(b plannedComment, width float32) float32 {
	left, right := c.sideGaps(b, width)
	return max(left, right)
}

func (c plannedComment) sideGaps(b plannedComment, width float32) (float32, float32) {
	delta := func(at int64) float32 {
		return c.left(at, width, c.position) - b.left(at, width, b.position)
	}
	a, z := delta(max(c.start, b.start)), delta(min(c.end, b.end))
	return min(a, z) - b.width, -max(a, z) - c.width
}

// Between two consecutive edges the number of overlapping labels is
// constant. Optional edges only enforce the preferred horizontal gap.
type overlapEdge struct {
	y            float32
	delta, extra int
}

// Keep room for the outline if possible, then retry without margins.
func (p *danmakuPlacement) chooseY(h, height float32) float32 {
	limit := height - h
	for _, gap := range [...]float32{2 * max(1, height/280), 0} {
		y, depth := float32(0), 0
		for _, e := range p.edges {
			if gap == 0 && e.delta == 0 {
				continue
			}
			if depth == 0 && y+h+gap <= e.y {
				break
			}
			depth += e.delta
			if gap != 0 {
				depth += e.extra
			}
			if depth == 0 {
				y = max(y, e.y+gap)
			}
		}
		if y <= limit {
			return y
		}
	}
	return p.leastOverlap(h, limit)
}

// Minimize the sum of intersecting heights, including prior overflows.
// The slope of that sum is the coverage at y+h minus the coverage at y.
// Sweep those two sets of events together, keeping the first minimum.
func (p *danmakuPlacement) leastOverlap(h, limit float32) float32 {
	var prev, best float32
	var slope int
	var cost, lowest float64 // relative to cost at zero
	edges := p.edges
	for top, bottom := 0, 0; top < len(edges); {
		var e overlapEdge
		if bottom < len(edges) && edges[bottom].y-h <= edges[top].y {
			e = edges[bottom]
			e.y -= h
			bottom++
		} else {
			e = edges[top]
			e.delta = -e.delta
			top++
		}
		if e.delta == 0 {
			continue
		}
		y := min(limit, max(0, e.y))
		cost += float64(slope) * (float64(y) - float64(prev))
		if cost < lowest {
			best, lowest = y, cost
		}
		if y == limit {
			break
		}
		slope += e.delta
		prev = y
	}
	return best
}

package main

import (
	"cmp"
	"slices"
)

// A slot belongs to an index in the current, filtered entrance order.
// A fixed caption may be positioned ahead of its turn to paint.
type plannedComment struct {
	commentBox
	position commentPosition
	visited  bool
}

type danmakuPlacement struct {
	boxes     []plannedComment
	nextFixed int
	moving    [2]scrollIndex // actual width, then preferred horizontal margin
	fixed     []*fixedGroup
	// Scratch for one placement. No glyphs or source text are retained.
	edges, scratch []overlapEdge
}

// An expired caption can have displaced another caption that displaced
// another one, and so on. A fixed lookback cannot reproduce that chain.
// Reuse positions for this geometry or replay from the last empty gap.
func (p *danmakuPlacement) restart(cues []danmakuCue, ms int64, resized bool) int {
	if resized || len(p.boxes) != len(cues) {
		p.boxes = slices.Grow(p.boxes[:0], len(cues))[:len(cues)]
		clear(p.boxes)
		p.moving = [2]scrollIndex{}
		p.fixed = nil
	}
	first, _ := slices.BinarySearchFunc(cues, ms-scrollLifetime+1, func(c danmakuCue, t int64) int {
		return cmp.Compare(c.start, t)
	})
	for first < len(cues) && cues[first].end <= ms {
		first++
	}
	if first < len(cues) && cues[first].start <= ms {
		for first > 0 && !p.boxes[first-1].visited && cues[first-1].start+scrollLifetime > cues[first].start {
			first--
		}
	}
	p.nextFixed = first
	return first
}

func (d *danmakuOverlay) placeCue(cues []danmakuCue, i int, m commentMeasure) commentBox {
	p := &d.placement
	p.boxes[i].visited = true
	if p.boxes[i].end != 0 {
		return p.boxes[i].commentBox
	}
	// Reserve fixed captions in their own entrance order, including any
	// that start during this crossing. Only the moving text yields to
	// them. No visible caption has to jump when a new one appears.
	end := i
	if cues[i].style.position == scrollComment {
		p.nextFixed = max(p.nextFixed, i+1)
		for p.nextFixed < len(cues) && cues[p.nextFixed].start < cues[i].end {
			j := p.nextFixed
			p.nextFixed++
			if cues[j].style.position != scrollComment && p.boxes[j].end == 0 {
				p.place(cues, j, j, d.reservationMeasure(cues[j]), d.width, d.height)
			}
		}
		end = p.nextFixed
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
	return d.measureUncached(key)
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
		if c.position == scrollComment {
			p.moving[0].collect(p, cues, i, width, labelWidthAllowance, false)
			p.moving[1].collect(p, cues, i, width, margin, true)
		}
		for _, group := range p.fixed {
			group.collect(p, *c, end, width, margin)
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
	if c.position != scrollComment {
		p.indexFixed(i)
	}
	return c.commentBox
}

// The signed gap of two linearly moving intervals over their shared
// lifetime. A nonnegative gap requires the same interval to stay to the
// left at both ends. This catches passes even between two clear endpoints.
func (c plannedComment) horizontalGap(b plannedComment, width float32) float32 {
	delta := func(at int64) float32 {
		return c.left(at, width, c.position) - b.left(at, width, b.position)
	}
	a, z := delta(max(c.start, b.start)), delta(min(c.end, b.end))
	return max(min(a, z)-b.width, -max(a, z)-c.width)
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

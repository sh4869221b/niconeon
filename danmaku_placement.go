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
	// Scratch for one placement. No glyphs or source text are retained.
	bands []verticalBand
	edges []overlapEdge
}

// An expired caption can have displaced another caption that displaced
// another one, and so on. A fixed lookback cannot reproduce that chain.
// Reuse positions for this geometry or replay from the last empty gap.
func (p *danmakuPlacement) restart(cues []danmakuCue, ms int64, resized bool) int {
	if resized || len(p.boxes) != len(cues) {
		p.boxes = slices.Grow(p.boxes[:0], len(cues))[:len(cues)]
		clear(p.boxes)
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

// Reserving space is not an entrance. Leave the prepared dimensions
// available until measureLayout admits that caption to the paint list.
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
	if c.width <= 0 || c.height <= 0 || c.height >= height {
		return c.commentBox
	}
	p.bands = p.bands[:0]
	for j := end - 1; j >= 0 && cues[j].start+scrollLifetime > c.start; j-- {
		b := &p.boxes[j]
		// Fixed captions see only earlier fixed captions. A seek can
		// leave later moving captions cached, but they never take priority.
		if j == i || b.width <= 0 || b.height <= 0 || b.end <= c.start ||
			b.position == scrollComment && (c.position != scrollComment || j > i) {
			continue
		}
		gap := c.horizontalGap(*b, width)
		if gap >= max(4, height/30) {
			continue
		}
		top, bottom := b.y, b.y+b.height
		if c.position == bottomComment {
			top, bottom = height-bottom, height-top
		}
		p.bands = append(p.bands, verticalBand{top, bottom, gap < labelWidthAllowance})
	}
	y := p.chooseY(c.height, height)
	if c.position == bottomComment {
		y = height - c.height - y
	}
	c.y = y
	return c.commentBox
}

// The signed gap of two linearly moving intervals over their shared
// lifetime. A nonnegative gap requires the SAME interval to stay to the
// left at both ends. This catches passes even between two clear endpoints.
func (c plannedComment) horizontalGap(b plannedComment, width float32) float32 {
	delta := func(at int64) float32 {
		return c.left(at, width, c.position) - b.left(at, width, b.position)
	}
	a, z := delta(max(c.start, b.start)), delta(min(c.end, b.end))
	return max(min(a, z)-b.width, -max(a, z)-c.width)
}

type verticalBand struct {
	top, bottom float32
	crosses     bool // actual intersection, not just the preferred horizontal margin
}

// Work from the preferred edge (bottom for shita) in measured coordinates.
// Keep room for the outline if possible, then try without optional margins.
func (p *danmakuPlacement) chooseY(h, height float32) float32 {
	slices.SortFunc(p.bands, func(a, b verticalBand) int { return cmp.Compare(a.top, b.top) })
	limit := height - h
	for _, gap := range [...]float32{2 * max(1, height/280), 0} {
		y := float32(0)
		for _, b := range p.bands {
			if gap == 0 && !b.crosses {
				continue
			}
			if y+h+gap <= b.top {
				break
			}
			y = max(y, b.bottom+gap)
		}
		if y <= limit {
			return y
		}
	}
	return p.leastOverlap(h, limit)
}

type overlapEdge struct {
	y     float32
	delta int
}

// With no free band, minimize the sum of intersecting heights, counting
// each crossing caption (including previous overflows). As the box moves
// down, the cost grows by the coverage at its lower edge and shrinks by
// the coverage at its upper edge. Only these four events can change that
// slope. Equal minima keep the first position from the preferred edge.
func (p *danmakuPlacement) leastOverlap(h, limit float32) float32 {
	p.edges = p.edges[:0]
	for _, b := range p.bands {
		if b.crosses {
			p.edges = append(p.edges, overlapEdge{b.top - h, 1}, overlapEdge{b.bottom - h, -1},
				overlapEdge{b.top, -1}, overlapEdge{b.bottom, 1})
		}
	}
	slices.SortFunc(p.edges, func(a, b overlapEdge) int { return cmp.Compare(a.y, b.y) })
	var prev, best float32
	var slope int
	var cost, lowest float64 // relative to cost at zero
	for _, e := range p.edges {
		y := min(limit, max(0, e.y))
		cost += float64(slope) * (float64(y) - float64(prev))
		if cost < lowest {
			best, lowest = y, cost
		}
		slope += e.delta
		prev = y
	}
	return best
}

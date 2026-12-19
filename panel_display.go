package main

import "math/bits"

type fileDisplaySize uint8

const (
	fileSmall fileDisplaySize = iota
	fileMedium
	fileLarge
)

type fileSizePreset struct {
	label           string
	width, fontStep float32
}

// Logical pixels. Keep the original layout as the zero value for old profiles.
var fileSizes = [...]fileSizePreset{
	fileSmall:  {"小（標準）", 40, 0},
	fileMedium: {"中", 60, 3},
	fileLarge:  {"大", 80, 6},
}

func (s fileSizePreset) height() float32 { return s.width * 3 / 4 }

func (s fileSizePreset) thumbnailWidth(width float32, cols fileColumns) float32 {
	// Keep the original small slot, including at the minimum split.
	if width < 190 {
		return min(s.width*0.55, max(22, width-110))
	}
	// Reserve the row padding and gap, then enough text space to avoid
	// reducing the author to just an ellipsis at the default panel width.
	// Share the space left over between the medium and large steps.
	text := max(106, 35*float32(bits.OnesCount8(uint8(cols))))
	small, large := fileSizes[fileSmall].width, fileSizes[fileLarge].width
	limit := min(large, max(small+8, width-18-text))
	return small + (s.width-small)*(limit-small)/(large-small)
}

func (b *filePanel) chooseDisplaySize(size fileDisplaySize) {
	if b.displaySize == size {
		return
	}
	b.displaySize = size
	// Keep a visible cursor in view as rows grow. A selection left behind
	// by scrolling must not pull the list back to a different page.
	if l := b.list; l != nil {
		first, last := l.state.Visible()
		if l.cursor >= first && l.cursor <= last {
			l.state.ScrollIntoView(l.cursor)
		}
	}
}

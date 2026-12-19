package main

import (
	"math/bits"
	"path/filepath"
	"regexp"
	"strings"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

type fileColumns uint8

const (
	titleColumn fileColumns = 1 << iota
	authorColumn
	durationColumn
	dateColumn
	videoIDColumn
	defaultColumns = titleColumn | authorColumn | durationColumn
	allColumns     = defaultColumns | dateColumn | videoIDColumn
)

type fileFields struct{ title, author, duration, date, id string }

// yt-dlp uses a full-width colon for Windows-safe names. Do not
// interpret arbitrary punctuation or a second separator inside a value.
var fileDuration = regexp.MustCompile(`^(?:[0-9]+:)?[0-5]?[0-9]:[0-5][0-9]$`)

func splitFileName(name string) (fileFields, bool) {
	const sep = "üb"
	if !strings.Contains(name, sep) || !videoExtension(name) {
		return fileFields{}, false
	}
	stem := strings.TrimSuffix(name, filepath.Ext(name))
	if strings.Count(stem, sep) != 4 {
		return fileFields{}, false
	}
	date, tail, _ := strings.Cut(stem, sep)
	id, tail, _ := strings.Cut(tail, sep)
	author, tail, _ := strings.Cut(tail, sep)
	title, duration, _ := strings.Cut(tail, sep)
	if !validID.MatchString(id) || strings.TrimSpace(author) == "" || strings.TrimSpace(title) == "" ||
		!fileDuration.MatchString(strings.ReplaceAll(duration, "：", ":")) {
		return fileFields{}, false
	}
	if day, err := time.Parse("20060102", date); err != nil || day.Year() == 0 {
		return fileFields{}, false
	}
	return fileFields{title, author, duration, date, id}, true
}

var fieldHeaders = fileFields{"動画名", "投稿者名", "動画時間", "投稿日", "動画ID"}

// Proportions are independent of content so header and data stay aligned.
// The complete filename remains available on the row and to accessibility.
func (cols fileColumns) draw(c *ui.Context, f fileFields, header bool) {
	cell := func(column fileColumns, text string, weight float32) {
		if cols&column == 0 {
			return
		}
		if column == titleColumn && !header {
			fileTitle(c, text).Basis(0).Grow(weight).MinWidth(0)
			return
		}
		value := ui.Text(c, text).Basis(0).Grow(weight).MinWidth(0).SingleLine()
		if header {
			value.Bold()
		} else {
			value.AccessHidden(true)
		}
	}
	cell(titleColumn, f.title, 5)
	cell(authorColumn, f.author, 3)
	cell(durationColumn, f.duration, 2.5)
	cell(dateColumn, f.date, 3)
	cell(videoIDColumn, f.id, 3)
}

func (b *filePanel) drawColumnHeader(c *ui.Context) {
	cols := defaultColumns ^ b.columnToggles
	header := ui.Row(c).FillWidth().Padding(1, 10, 1, 4).FontSize(12).Gap(4).Role(ui.RoleGroup).Label("ファイル一覧の列").Tooltip("右クリックで列とサムネイルを選択")
	header.Children(func() {
		if b.thumbnails.enabled {
			ui.Box(c).Width(thumbnailWidth(header.Bounds().W))
		}
		if cols == 0 {
			ui.Text(c, "ファイル名").Bold()
		} else {
			labels := fieldHeaders
			space := header.Bounds().W - 14
			if b.thumbnails.enabled {
				space -= thumbnailWidth(header.Bounds().W) + 4
			}
			if n := float32(bits.OnesCount8(uint8(cols))); space > 0 && space < 74*n {
				labels = fileFields{"動画名", "作者", "時間", "日付", "ID"}
				if space < 42*n {
					labels = fileFields{"題", "作", "長", "日", "ID"}
				}
			}
			cols.draw(c, labels, true)
		}
	})
	header.PopoverMenu(func(m *ui.Menu) {
		if !c.WindowActive() {
			return
		}
		if !b.menuOpen {
			b.menuOpen = true
			dismissMenuOnPress(c)
		}
		if m.Item("サムネイル").Checked(b.thumbnails.enabled).Chosen() {
			b.thumbnails.enabled = !b.thumbnails.enabled
			b.thumbnails.stop()
			c.Invalidate()
		}
		m.Separator()
		for i, label := range [...]string{fieldHeaders.title, fieldHeaders.author, fieldHeaders.duration, fieldHeaders.date, fieldHeaders.id} {
			bit := fileColumns(1 << i)
			if m.Item(label).Checked(cols&bit != 0).Chosen() {
				b.columnToggles ^= bit
				c.Invalidate()
			}
		}
	}, ui.PopoverMenuOptions{Panel: func(panel ui.Element) { panel.Label("表示する列") }})
}

// Reserve a clearly marked final episode number only if it fits together
// with a readable beginning. Irregular names keep normal middle ellipsis.
var episodeEnding = regexp.MustCompile(`(?:[ 　](?:Part|part|PART)[ 　]?[0-9]{1,6}|[ 　]?第[0-9０-９]{1,6}話)(?:\.(?i:mp4|m4v|mov))?$`)

func fileTitle(c *ui.Context, name string) ui.Element {
	if strings.Contains(name, "第") || strings.Contains(name, "art") || strings.Contains(name, "ART") {
		if tail := episodeEnding.FindString(name); tail != "" && len(tail) < len(name) {
			cell := ui.Row(c).MinWidth(0).AccessHidden(true)
			type widths struct{ full, ending float32 }
			w := ui.Local(cell, name, func() widths {
				full, _ := c.MeasureText(0, ui.Span{Text: name})
				ending, _ := c.MeasureText(0, ui.Span{Text: tail})
				return widths{full, ending}
			})
			cell.Children(func() {
				if width := cell.Bounds().W; width < w.full && width >= w.ending+30 {
					ui.Text(c, strings.TrimSuffix(name, tail)).MinWidth(0).Grow(1).SingleLine()
					ui.Text(c, tail).Shrink(0).SingleLine()
				} else {
					ui.Text(c, name).FillWidth().SingleLine().TruncateMiddle()
				}
			})
			return cell
		}
	}
	return ui.Text(c, name).SingleLine().TruncateMiddle().AccessHidden(true)
}

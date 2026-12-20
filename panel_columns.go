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

// yt-dlp may emit just seconds, or replace colons with a Windows-safe
// character. Keep the original spelling for display.
var fileDuration = regexp.MustCompile(`^(?:[0-5]?[0-9]|(?:[0-9]+:)?[0-5]?[0-9]:[0-5][0-9]|(?:[0-9]+-)?[0-5]?[0-9]-[0-5][0-9])$`)

func splitFileName(name string) (fileFields, bool) {
	const dateLayout = "20060102"
	stem := strings.TrimSuffix(name, filepath.Ext(name))
	if len(stem) <= len(dateLayout) || !videoExtension(name) {
		return fileFields{}, false
	}
	// Select one literal delimiter after the date. Normalizing every
	// vertical line would also split unrelated punctuation inside a title.
	var fields []string
	rest := strings.TrimSpace(stem[len(dateLayout):])
	for _, sep := range [...]string{"｜", "|", "üb", "│", "∣", "￨", "¦"} {
		if !strings.HasPrefix(rest, sep) {
			continue
		}
		if sep == "｜" {
			// The yt-dlp format reserves the first three separators for
			// date, ID, and author, and the last for duration. Keep all
			// intervening separators as part of the title.
			fields = strings.SplitN(stem, sep, 4)
			if len(fields) == 4 {
				if i := strings.LastIndex(fields[3], sep); i >= 0 {
					title, duration := fields[3][:i], fields[3][i+len(sep):]
					fields[3] = title
					fields = append(fields, duration)
				}
			}
		} else {
			// Continue rejecting extra legacy delimiters as ambiguous.
			fields = strings.SplitN(stem, sep, 6)
		}
		break
	}
	if len(fields) != 5 {
		return fileFields{}, false
	}
	for i, s := range fields {
		fields[i] = strings.TrimSpace(s)
	}
	date, id, author, title, duration := fields[0], fields[1], fields[2], fields[3], fields[4]
	if !validID.MatchString(id) || author == "" || title == "" || !fileDuration.MatchString(strings.ReplaceAll(duration, "：", ":")) {
		return fileFields{}, false
	}
	if day, err := time.Parse(dateLayout, date); err != nil || day.Year() == 0 {
		return fileFields{}, false
	}
	return fileFields{title, author, duration, date, id}, true
}

var fieldHeaders = fileFields{"動画名", "投稿者名", "動画時間", "投稿日", "動画ID"}

type panelColumn struct {
	bit    fileColumns
	text   string
	weight float32
}

// Headers, values and menu items follow the filename. The saved bit
// positions predate this order and must stay independent of it.
func (f fileFields) ordered() [5]panelColumn {
	return [5]panelColumn{
		{dateColumn, f.date, 3},
		{videoIDColumn, f.id, 3},
		{authorColumn, f.author, 3},
		{titleColumn, f.title, 5},
		{durationColumn, f.duration, 2.5},
	}
}

// Relative widths in filename order. The zero value retains the original
// proportions. Hidden columns keep their share when a divider is dragged.
type columnWidths [5]float32

func (w columnWidths) valid() bool {
	if w == (columnWidths{}) {
		return true
	}
	var sum float32
	for _, n := range w {
		if !(n > 0 && n < 17) {
			return false
		}
		sum += n
	}
	return sum > 16.49 && sum < 16.51
}

// Work in logical pixels while dragging. On a narrow panel bring the
// smallest column up to a usable minimum without changing the saved split.
func (w columnWidths) layout(cols fileColumns, space float32) (widths columnWidths, minimum, scale float32) {
	n := float32(bits.OnesCount8(uint8(cols)))
	space -= 4 * (n - 1)
	if w == (columnWidths{}) {
		for i, col := range fieldHeaders.ordered() {
			w[i] = col.weight
		}
	}
	var total float32
	for i, col := range fieldHeaders.ordered() {
		if cols&col.bit != 0 {
			widths[i] = w[i]
			total += w[i]
		}
	}
	if space <= 0 || n == 0 {
		return widths, 0, 0
	}
	scale = space / total
	average := space / n
	minimum = min(24, average*0.65)
	smallest := average
	for i, width := range widths {
		if width > 0 {
			widths[i] *= scale
			smallest = min(smallest, widths[i])
		}
	}
	if smallest < minimum {
		factor := (average - minimum) / (average - smallest)
		for i, width := range widths {
			if width > 0 {
				widths[i] = average + (width-average)*factor
			}
		}
	}
	return widths, minimum, scale
}

func (b *filePanel) drawColumns(c *ui.Context, f fileFields, header bool, titleSize, space float32) {
	cols := defaultColumns ^ b.columnToggles
	widths, minimum, scale := b.columnWidths.layout(cols, space)
	previous := -1
	for i, col := range f.ordered() {
		if cols&col.bit == 0 {
			continue
		}
		if header && previous >= 0 {
			b.drawColumnDivider(c, previous, i, widths, minimum, scale)
		}
		previous = i
		if col.bit == titleColumn && !header {
			fileTitle(c, col.text, titleSize).Basis(0).Grow(widths[i]).MinWidth(0)
			continue
		}
		value := ui.Text(c, col.text).Basis(0).Grow(widths[i]).MinWidth(0).SingleLine()
		if header {
			value.Bold()
		} else {
			value.AccessHidden(true)
		}
	}
}

func (b *filePanel) drawColumnDivider(c *ui.Context, left, right int, widths columnWidths, minimum, scale float32) {
	// A wider hit target in the existing four-DIP gap. Only the header
	// accepts drags, so the list keeps its normal selection behaviour.
	ui.Box(c.Key(left)).Width(4).Shrink(0).AlignSelf(ui.Stretch).Children(func() {
		grip := ui.Box(c).Absolute().Left(-3).Width(10).Top(0).Bottom(0).
			Cursor(ui.CursorResizeColumn).Role(ui.RoleSeparator).Label(fieldHeaders.ordered()[left].text + "の列幅")
		dx, _, held := grip.Dragged()
		color := c.Theme().TextMuted
		if grip.Hovered() || held {
			color = c.Theme().Accent
		}
		grip.DrawOver(func(p *ui.Painter, box ui.Rect) {
			p.Fill(ui.Rect{X: box.X + 4.5, Y: box.Y + 1, W: 1, H: box.H - 2}, color, 0)
		})
		if !held || dx == 0 || scale <= 0 {
			return
		}
		dx = max(minimum-widths[left], min(dx, widths[right]-minimum))
		if dx == 0 {
			return
		}
		widths[left] += dx
		widths[right] -= dx
		for i, col := range fieldHeaders.ordered() {
			if widths[i] > 0 {
				b.columnWidths[i] = widths[i] / scale
			} else if b.columnWidths[i] == 0 {
				b.columnWidths[i] = col.weight
			}
		}
		c.Invalidate()
	})
}

func (b *filePanel) drawColumnHeader(c *ui.Context) {
	cols := defaultColumns ^ b.columnToggles
	header := ui.Row(c).FillWidth().Padding(1, 10, 1, 4).FontSize(12).Role(ui.RoleGroup).Label("ファイル一覧の列").Tooltip("境界をドラッグで列幅を調整、右クリックで表示設定")
	header.Children(func() {
		space := header.Bounds().W - 14
		if b.thumbnails.enabled {
			w := fileSizes[b.displaySize].thumbnailWidth(header.Bounds().W, cols)
			ui.Box(c).Width(w).MarginEnd(4)
			space -= w + 4
		}
		if cols == 0 {
			ui.Text(c, "ファイル名").Bold()
		} else {
			labels := fieldHeaders
			if n := float32(bits.OnesCount8(uint8(cols))); space > 0 && space < 74*n {
				labels = fileFields{"動画名", "作者", "時間", "日付", "ID"}
				if space < 42*n {
					labels = fileFields{"題", "作", "長", "日", "ID"}
				}
			}
			b.drawColumns(c, labels, true, 0, space)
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
		m.Submenu("サムネイルとファイル名のサイズ", func(m *ui.Menu) {
			for i, preset := range fileSizes {
				size := fileDisplaySize(i)
				if m.Item(preset.label).Radio(b.displaySize == size).Chosen() {
					b.chooseDisplaySize(size)
					c.Invalidate()
				}
			}
		})
		if m.Item("列幅を初期値に戻す").Disabled(b.columnWidths == (columnWidths{})).Chosen() {
			b.columnWidths = columnWidths{}
			c.Invalidate()
		}
		m.Separator()
		for _, col := range fieldHeaders.ordered() {
			if m.Item(col.text).Checked(cols&col.bit != 0).Chosen() {
				b.columnToggles ^= col.bit
				c.Invalidate()
			}
		}
	}, ui.PopoverMenuOptions{Panel: func(panel ui.Element) { panel.Label("表示する列") }})
}

// Reserve a clearly marked final episode number only if it fits together
// with a readable beginning. Irregular names keep normal middle ellipsis.
var episodeEnding = regexp.MustCompile(`(?:[ 　](?:Part|part|PART)[ 　]?[0-9]{1,6}|[ 　]?第[0-9０-９]{1,6}話)(?:\.(?i:mp4|m4v|mov))?$`)

func fileTitle(c *ui.Context, name string, fontSize float32) ui.Element {
	if strings.Contains(name, "第") || strings.Contains(name, "art") || strings.Contains(name, "ART") {
		if tail := episodeEnding.FindString(name); tail != "" && len(tail) < len(name) {
			cell := ui.Row(c).FontSize(fontSize).MinWidth(0).AccessHidden(true)
			type widths struct{ full, ending float32 }
			key := struct {
				name string
				size float32
			}{name, fontSize}
			w := ui.Local(cell, key, func() widths {
				full, _ := c.MeasureText(0, ui.Span{Text: name, Size: fontSize})
				ending, _ := c.MeasureText(0, ui.Span{Text: tail, Size: fontSize})
				return widths{full, ending}
			})
			cell.Children(func() {
				if width := cell.Bounds().W; width < w.full && width >= w.ending+2*fontSize+2 {
					ui.Text(c, strings.TrimSuffix(name, tail)).MinWidth(0).Grow(1).SingleLine()
					ui.Text(c, tail).Shrink(0).SingleLine()
				} else {
					ui.Text(c, name).FillWidth().SingleLine().TruncateMiddle()
				}
			})
			return cell
		}
	}
	return ui.Text(c, name).FontSize(fontSize).SingleLine().TruncateMiddle().AccessHidden(true)
}

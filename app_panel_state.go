package main

import (
	"os"
	"slices"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const (
	defaultPanelWidth = 260
	minPanelWidth     = 164
	panelLoadNotice   = "ファイルパネルの設定を読み込めません。初期状態で開き、元の設定は上書きしません。"
	panelSaveNotice   = "ファイルパネルの設定を保存できませんでした。元の設定は変更していません。"
)

// The UI holds just the two directory entries, never an entire visit.
// The worker checks their original identities before serializing them.
type panelItem struct {
	Name string `json:"name"`
	ID   string `json:"id"`
	info os.FileInfo
}

type folderPlace struct {
	Folder   string    `json:"folder"`
	Top      panelItem `json:"top,omitzero"`
	Selected panelItem `json:"selected,omitzero"`
}

type panelState struct {
	// Store differences from the defaults so older profiles and all-off are distinct.
	ColumnWidths  columnWidths    `json:"columnWidths,omitzero"`
	ColumnToggles fileColumns     `json:"columnToggles,omitzero"`
	Thumbnails    bool            `json:"thumbnails,omitzero"`
	DisplaySize   fileDisplaySize `json:"displaySize,omitzero"`
	Version       int             `json:"version"`
	Visible       bool            `json:"visible"`
	Width         float32         `json:"width"`
	Column        int             `json:"column"`
	Descending    bool            `json:"descending"`
	folderPlace
}

type panelMemory struct {
	identify func(folderEntry) string
	save     func(panelState) error
	notice   string
	observed panelState
	due      time.Time
	queued   *panelState
	queue    chan *panelState
	done     chan error
}

// Resolve after sorting, on the folder worker. A name only locates a
// candidate. Missing identities must never select a different file.
func (p folderPlace) resolve(rows []folderEntry, identify func(folderEntry) string) *folderList {
	find := func(item panelItem) int {
		if item.Name == "" {
			return -1
		}
		i := slices.IndexFunc(rows, func(e folderEntry) bool { return e.name == item.Name })
		if i < 0 || identify == nil {
			return -1
		}
		id := identify(rows[i])
		// Until restart we still have the original directory entry.
		if id != "" && (item.ID == id || item.info != nil && os.SameFile(item.info, rows[i].info)) {
			return i
		}
		return -1
	}
	top := max(0, find(p.Top))
	l := &folderList{cursor: -1, restoreTop: &top}
	if i := find(p.Selected); i >= 0 && !rows[i].dir {
		l.cursor = i
		l.selected.Add(rows[i].path)
	}
	return l
}

func (b *filePanel) rememberRows() {
	l := b.list
	if l == nil || b.place.Folder == "" {
		return
	}
	first, last := l.state.Visible()
	if l.restoreTop != nil {
		first = *l.restoreTop
	} else if last < first {
		return // no layout yet
	}
	entry := b.rows[first]
	b.place.Top = panelItem{Name: entry.name, info: entry.info}
	if l.selected.Len() != 1 {
		b.place.Selected = panelItem{}
		return
	}
	i := l.cursor
	if i < 0 || !l.selected.Has(b.rows[i].path) {
		// Ctrl can move the keyboard cursor without moving the selection.
		i = l.single
		if i < 0 || !l.selected.Has(b.rows[i].path) {
			i = slices.IndexFunc(b.rows, func(e folderEntry) bool { return l.selected.Has(e.path) })
		}
	}
	l.single = i
	b.place.Selected = panelItem{}
	if i >= 0 && !b.rows[i].dir {
		b.place.Selected = panelItem{Name: b.rows[i].name, info: b.rows[i].info}
	}
}

func (b *filePanel) snapshot() panelState {
	b.rememberRows()
	// Use the preferred split width and the actual menu choice. F11 and
	// a narrow window change only the layout, never these preferences.
	return panelState{Version: 1, Visible: b.open, Width: b.width, Column: b.order.column,
		Descending: b.order.descending, ColumnToggles: b.columnToggles, Thumbnails: b.thumbnails.enabled,
		DisplaySize: b.displaySize, ColumnWidths: b.columnWidths, folderPlace: b.place}
}

// Coalesce dragging, scrolling and key repeats. Closing the window takes
// a final snapshot even when the next scheduled frame will never run.
func (a *application) trackPanel(c *ui.Context) {
	m := &a.panel.memory
	if m.save == nil || a.closed {
		return
	}
	if next := a.panel.snapshot(); next != m.observed {
		m.observed, m.due = next, c.Now().Add(500*time.Millisecond)
	}
	if !m.due.IsZero() {
		if d := m.due.Sub(c.Now()); d > 0 {
			c.After(d)
		} else {
			a.enqueuePanel(m.observed)
			m.due = time.Time{}
		}
	}
}

func (a *application) finishPanelSave() {
	m := &a.panel.memory
	if m.save == nil {
		return
	}
	if next := a.panel.snapshot(); next != m.observed || !m.due.IsZero() {
		a.enqueuePanel(next)
	}
	if m.queue != nil {
		close(m.queue)
	}
}

func (a *application) enqueuePanel(next panelState) {
	m := &a.panel.memory
	if m.queue == nil {
		m.queue, m.done = make(chan *panelState, 1), make(chan error, 1)
		post := a.post
		go func() {
			var lastErr error
			for state := range m.queue {
				err := m.save(*state)
				lastErr = err
				post(func() {
					if !a.closed && m.queued == state {
						m.notice = ""
						if err != nil {
							m.notice = panelSaveNotice
						}
					}
				})
			}
			m.done <- lastErr
		}()
	}
	m.queued = &next
	select {
	case <-m.queue:
	default:
	}
	m.queue <- &next
}

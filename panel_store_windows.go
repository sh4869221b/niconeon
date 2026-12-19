//go:build windows && amd64

package main

import (
	"encoding/hex"
	"encoding/json/jsontext"
	json "encoding/json/v2"
	"fmt"
	"os"
	"path/filepath"
	"syscall"
	"unsafe"
)

var panelVolumeInfo = kernel32.NewProc("GetVolumeInformationByHandleW")

// Probe only the two candidates, off the UI thread. Do not trust a
// replacement at the same path between enumeration and saving. On a
// volume without comparable enumeration IDs, leave the item unset.
func panelItemID(e folderEntry) string {
	if e.info == nil || e.info.Name() != filepath.Base(e.path) {
		return ""
	}
	const offline = 0x1000 // FILE_ATTRIBUTE_OFFLINE
	attrs, ok := e.info.Sys().(*syscall.Win32FileAttributeData)
	if !ok || attrs.FileAttributes&(syscall.FILE_ATTRIBUTE_REPARSE_POINT|offline) != 0 {
		return ""
	}
	f, err := openLocalFolder(e.path)
	if err != nil {
		return ""
	}
	defer f.Close()
	// Without both flags Readdir may defer obtaining the file ID until
	// SameFile. That would miss a replacement between the two calls.
	const required = 0x00010000 | 0x01000000 // FILE_SUPPORTS_OBJECT_IDS | FILE_SUPPORTS_OPEN_BY_FILE_ID
	var flags uint32
	if ok, _, _ := panelVolumeInfo.Call(f.Fd(), 0, 0, 0, 0, uintptr(unsafe.Pointer(&flags)), 0, 0); ok == 0 || flags&required != required {
		return ""
	}
	var id syscall.ByHandleFileInformation
	if syscall.GetFileInformationByHandle(syscall.Handle(f.Fd()), &id) != nil ||
		id.FileAttributes&syscall.FILE_ATTRIBUTE_REPARSE_POINT != 0 ||
		id.FileIndexHigh == 0 && id.FileIndexLow == 0 {
		return ""
	}
	if info, err := f.Stat(); err != nil || !os.SameFile(info, e.info) {
		return ""
	}
	return fmt.Sprintf("%08x%08x%08x%08x%08x", id.VolumeSerialNumber, id.FileIndexHigh, id.FileIndexLow,
		id.CreationTime.HighDateTime, id.CreationTime.LowDateTime)
}

func (item panelItem) forDisk(dir string) panelItem {
	if item.info == nil {
		return item // already loaded and still waiting for the first visit
	}
	id := panelItemID(folderEntry{path: filepath.Join(dir, item.Name), info: item.info})
	if id == "" {
		return panelItem{}
	}
	return panelItem{Name: item.Name, ID: id}
}

func (s panelState) valid() bool {
	if s.Version != 1 || !s.ColumnWidths.valid() || s.ColumnToggles&^allColumns != 0 || s.DisplaySize > fileLarge ||
		s.Column < byName || s.Column > bySize || s.Width < minPanelWidth ||
		s.Width > 32768 || s.Folder != "" && !validFolderPath(s.Folder) {
		return false
	}
	for _, item := range []panelItem{s.Top, s.Selected} {
		if item == (panelItem{}) {
			continue
		}
		if s.Folder == "" || item.Name == "." || !filepath.IsLocal(item.Name) || filepath.Base(item.Name) != item.Name ||
			!validProfilePath(filepath.Join(s.Folder, item.Name)) || len(item.ID) != 40 {
			return false
		}
		if _, err := hex.DecodeString(item.ID); err != nil {
			return false
		}
	}
	return true
}

func decodePanelState(data []byte) (panelState, bool) {
	var s panelState
	if json.Unmarshal(data, &s, json.RejectUnknownMembers(true)) != nil || !s.valid() {
		return panelState{}, false
	}
	// Missing fields and JSON null otherwise silently become zero (e.g.
	// sort by name). Column preferences are optional for prior profiles.
	var fields map[string]jsontext.Value
	if json.Unmarshal(data, &fields) != nil {
		return panelState{}, false
	}
	for _, name := range []string{"version", "visible", "width", "column", "descending", "folder"} {
		if v := fields[name]; v == nil || v.Kind() == 'n' {
			return panelState{}, false
		}
	}
	for _, name := range []string{"columnToggles", "thumbnails", "displaySize", "columnWidths"} {
		if v := fields[name]; v != nil && v.Kind() == 'n' {
			return panelState{}, false
		}
	}

	if _, present := fields["top"]; present && s.Top.Name == "" {
		return panelState{}, false
	}
	if _, present := fields["selected"]; present && s.Selected.Name == "" {
		return panelState{}, false
	}
	return s, true
}

// Folder paths are local to this PC. Keep them with the other local
// profile documents, independent of roaming settings and rate changes.
func (b *filePanel) loadState(base commentCache) {
	m := &b.memory
	file, err := openProfileList(base, "file-panel.json", maxSettingsSize)
	if err != nil {
		m.notice = panelLoadNotice
		return
	}
	saved := b.snapshot()
	if file.original != nil {
		state, ok := decodePanelState(file.original)
		if !ok {
			m.notice = panelLoadNotice
			return
		}
		saved = state
		b.place, b.open, b.width = state.folderPlace, state.Visible, state.Width
		b.columnToggles = state.ColumnToggles
		b.columnWidths = state.ColumnWidths
		b.thumbnails.enabled = state.Thumbnails
		b.displaySize = state.DisplaySize
		b.order = folderOrder{column: state.Column, descending: state.Descending}
	}
	m.observed, m.identify = saved, panelItemID
	m.save = func(next panelState) error {
		next.Top = next.Top.forDisk(next.Folder)
		next.Selected = next.Selected.forDisk(next.Folder)
		if next == saved {
			return nil
		}
		if !next.valid() {
			return errInvalidSettings
		}
		data, err := json.Marshal(next)
		if err != nil {
			return err
		}
		if err := file.commit(true, data); err != nil {
			return err
		}
		saved = next
		return nil
	}
}

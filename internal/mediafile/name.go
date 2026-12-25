// Package mediafile interprets local video names without opening files or
// contacting the network. Display fields never replace the original path.
package mediafile

import (
	"path/filepath"
	"regexp"
	"strings"
	"time"
)

var (
	validID = regexp.MustCompile(`^(sm|nm|so)[1-9][0-9]{0,19}$`)
	fileID  = regexp.MustCompile(`(?:[sS][mM]|[nN][mM]|[sS][oO])[0-9]+`)
)

// ValidID checks the canonical, lower-case identifier used for local data
// and guest requests. Callers normalize only where their input permits it.
func ValidID(id string) bool { return validID.MatchString(id) }

// Extensions returns a fresh list for the file picker and the About page.
func Extensions() []string { return []string{"mp4", "m4v", "mov"} }

func asciiAlnum(b byte) bool {
	return ('a' <= b && b <= 'z') || ('A' <= b && b <= 'Z') || ('0' <= b && b <= '9')
}

// VideoID considers the basename only. Adjacent Japanese text or an
// underscore is allowed. A conflict must block automatic sidecar selection
// even though a file with no ID can have a valid sidecar.
func VideoID(path string) (id string, conflict bool) {
	name := path[strings.LastIndexAny(path, "/\\")+1:]
	for _, m := range fileID.FindAllStringIndex(name, -1) {
		i, j := m[0], m[1]
		if i > 0 && asciiAlnum(name[i-1]) || j < len(name) && asciiAlnum(name[j]) {
			continue
		}
		candidate := strings.ToLower(name[i:j])
		if !ValidID(candidate) {
			continue
		}
		if id != "" && id != candidate {
			return "", true
		}
		id = candidate
	}
	return id, false
}

// Supported checks the filename extension only.
func Supported(path string) bool {
	for _, ext := range Extensions() {
		if strings.EqualFold(filepath.Ext(path), "."+ext) {
			return true
		}
	}
	return false
}

// Fields preserves the filename spelling, including the duration separator.
type Fields struct{ Title, Author, Duration, Date, ID string }

// yt-dlp may emit just seconds, or replace colons with a Windows-safe
// character. Keep the original spelling for display.
var fileDuration = regexp.MustCompile(`^(?:[0-5]?[0-9]|(?:[0-9]+:)?[0-5]?[0-9]:[0-5][0-9]|(?:[0-9]+-)?[0-5]?[0-9]-[0-5][0-9])$`)

// Parse extracts the five fields from an unambiguous video name.
func Parse(name string) (Fields, bool) {
	const dateLayout = "20060102"
	stem := strings.TrimSuffix(name, filepath.Ext(name))
	if len(stem) <= len(dateLayout) || !Supported(name) {
		return Fields{}, false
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
		return Fields{}, false
	}
	for i, s := range fields {
		fields[i] = strings.TrimSpace(s)
	}
	date, id, author, title, duration := fields[0], fields[1], fields[2], fields[3], fields[4]
	if !ValidID(id) || author == "" || title == "" || !fileDuration.MatchString(strings.ReplaceAll(duration, "：", ":")) {
		return Fields{}, false
	}
	if day, err := time.Parse(dateLayout, date); err != nil || day.Year() == 0 {
		return Fields{}, false
	}
	return Fields{title, author, duration, date, id}, true
}

// ThumbnailID also accepts the legacy template whose "üb" separators
// prevent word-boundary detection. Reject conflicts with any other ID.
func ThumbnailID(name string) string {
	id, conflict := VideoID(name)
	if conflict {
		return ""
	}
	if fields, ok := Parse(name); ok {
		if id != "" && fields.ID != id {
			return ""
		}
		return fields.ID
	}
	return id
}

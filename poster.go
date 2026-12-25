package main

import (
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"regexp"
	"slices"
	"strings"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
)

const maxBlockedPosters = 2048

var (
	// Same guest userId contract as Niconico Desktop MyGo's comment_ng.go.
	publicPosterID    = regexp.MustCompile(`^[1-9][0-9]{0,19}$`)
	anonymousPosterID = regexp.MustCompile(`^(nvc:)?[A-Za-z0-9_-]{27}$`)
	validPosterToken  = regexp.MustCompile(`^[uv][0-9a-f]{64}$`)
	errPosterData     = errors.New("NGユーザーのデータを確認できません")
)

type posterKey [sha256.Size]byte
type posterToken string // empty means no identity, never a match

func newPosterKey() (key posterKey) {
	rand.Read(key[:])
	return key
}

func (key posterKey) mac(domain string, data []byte) string {
	h := hmac.New(sha256.New, key[:])
	h.Write([]byte(domain))
	h.Write([]byte{0})
	h.Write(data)
	return hex.EncodeToString(h.Sum(nil))
}

// Use only the exact, validated string from this row. Anonymous tokens are
// meaningful within a video, never across videos or across the two formats.
func (key posterKey) identify(video, id string, commands []string) (posterToken, error) {
	if id == "" {
		return "", nil
	}
	scope := "u"
	if strings.HasPrefix(id, "nvc:") || slices.Contains(commands, "184") {
		if !mediafile.ValidID(video) || !anonymousPosterID.MatchString(id) {
			return "", nil
		}
		scope = "v" + video
	} else if !publicPosterID.MatchString(id) {
		return "", nil
	}
	if key == (posterKey{}) {
		return "", errPosterData
	}
	return posterToken(scope[:1] + key.mac("poster/"+scope, []byte(id))), nil
}

func validBlockedPosters(entries []posterToken) bool {
	if len(entries) > maxBlockedPosters {
		return false
	}
	seen := make(map[posterToken]bool, len(entries))
	for _, token := range entries {
		if !validPosterToken.MatchString(string(token)) || seen[token] {
			return false
		}
		seen[token] = true
	}
	return true
}

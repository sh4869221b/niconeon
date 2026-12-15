//go:build windows && amd64

// Supplemental test-only reader for a disposable vendor copy.
// Mirrors video.Open and keeps a read-only view of this single player.
package video

import (
	"github.com/egoist/mygo/ui"
	"path/filepath"
)

type PanelProbe struct {
	Audio, Muted, Paused bool
	Volume, Rate         float64
}

func OpenForPanelProbe(path string) (*ui.VideoPlayer, func() PanelProbe, error) {
	abs, err := filepath.Abs(path)
	if err != nil {
		return nil, nil, err
	}
	e, err := newEngine(source{path: abs, url: fileURL(abs)})
	if err != nil {
		return nil, nil, err
	}
	mf := e.(*mfEngine)
	read := func() PanelProbe {
		// IMFMediaEngine declaration in the Windows SDK mfmediaengine.h.
		const getRate, getVolume, hasAudio = 23, 36, 39
		return PanelProbe{
			Audio:  call(mf.engine, hasAudio) != 0,
			Muted:  call(mf.engine, engineGetMuted) != 0,
			Paused: call(mf.engine, engineIsPaused) != 0,
			Volume: callGetDouble(mf.engine, getVolume),
			Rate:   callGetDouble(mf.engine, getRate),
		}
	}
	return ui.NewEngineVideoPlayer(e), read, nil
}

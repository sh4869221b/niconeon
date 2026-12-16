package main

import (
	"errors"
	"fmt"
	"regexp"
	"time"
)

// Only tools/package.ps1 sets these. Never infer a release from a folder
// name, arguments, the environment, a neighbouring file or Go build flags.
var (
	packageVersion, packageCommit string
	validPackageVersion           = regexp.MustCompile(`^[0-9]{1,4}\.[0-9]{1,4}\.[0-9]{1,4}$`)
	validPackageCommit            = regexp.MustCompile(`^[0-9a-f]{40}$`)
)

func packageIdentity() (version, commit, signature string) {
	if !validPackageVersion.MatchString(packageVersion) || !validPackageCommit.MatchString(packageCommit) {
		return "開発ビルド", "未設定", "未確認"
	}
	return "v" + packageVersion, packageCommit, "未署名"
}

type diagnosticSystem struct {
	major, minor, build uint32
	machine             uint16
}

func (s diagnosticSystem) label() string {
	os := "Windows"
	if s.major != 0 {
		os += fmt.Sprintf(" %d.%d.%d", s.major, s.minor, s.build)
	}
	switch s.machine {
	case 0x8664:
		os += " x64"
	case 0xaa64:
		os += " ARM64"
	}
	return os + " / アプリ x64"
}

type playbackIssue uint8

const (
	issueNone playbackIssue = iota
	issuePicker
	issueInput
	issueRead
	issueNoFrame
	issueTimeout
	issueAudio
	issueMF
	issueWindows
	issueMedia
)

// No error messages, raw HRESULTs or arbitrary numeric suffixes cross
// this boundary. Preserve just the known family and audio-endpoint case.
func mediaIssue(err error) playbackIssue {
	var failure interface{ MediaFoundationCodes() (uint32, uint32) }
	if errors.As(err, &failure) {
		_, code := failure.MediaFoundationCodes()
		switch {
		case code == 0xc00d36fa:
			return issueAudio
		case code>>16 == 0xc00d:
			return issueMF
		case code>>16 == 0x8007:
			return issueWindows
		}
	}
	return issueMedia
}

func (i playbackIssue) label() string {
	switch i {
	case issueNone:
		return "なし"
	case issuePicker:
		return "PICKER"
	case issueInput:
		return "INPUT"
	case issueRead:
		return "READ"
	case issueNoFrame:
		return "NO_FRAME"
	case issueTimeout:
		return "START_TIMEOUT"
	case issueAudio:
		return "AUDIO_OUTPUT (0xC00Dxxxx)"
	case issueMF:
		return "MEDIA (0xC00Dxxxx)"
	case issueWindows:
		return "WINDOWS (0x8007xxxx)"
	default:
		return "MEDIA"
	}
}

type playbackStage uint8

const (
	stageIdle playbackStage = iota
	stageInput
	stageOpen
	stageDecode
	stagePresent
	stagePlaying
	stagePaused
	stageEnded
	stagePlayback
)

func (s playbackStage) label() string {
	switch s {
	case stageInput:
		return "ファイルの確認"
	case stageOpen:
		return "再生の初期化"
	case stageDecode:
		return "最初の映像の読み込み"
	case stagePresent:
		return "最初の映像の表示"
	case stagePlaying:
		return "再生中"
	case stagePaused:
		return "一時停止"
	case stageEnded:
		return "再生終了"
	case stagePlayback:
		return "再生処理"
	default:
		return "待機中"
	}
}

// Set by the caller of open. Never inspect a path, arguments or metadata
// to tell how the user initiated playback.
type playbackRoute uint8

const (
	routeLocal playbackRoute = iota
	routeStartup
	routePicker
	routeDrop
	routePanel
	routeDemo
)

func (r playbackRoute) label() string {
	switch r {
	case routeStartup:
		return "起動時に指定"
	case routePicker:
		return "ファイル選択"
	case routeDrop:
		return "プレーヤーにドロップ"
	case routePanel:
		return "ファイルパネル"
	case routeDemo:
		return "同期デモ"
	default:
		return "ローカル動画"
	}
}

// The last unsuccessful attempt may already have been closed and the
// previous movie may still be playing. Retain no decoder, path or error.
type playbackSample struct {
	stage     playbackStage
	issue     playbackIssue
	route     playbackRoute
	switching bool
	elapsed   time.Duration
}

func (a *application) failedOpen(route playbackRoute, start time.Time, code playbackIssue) {
	stage := stageOpen
	if code == issuePicker || code == issueInput || code == issueRead {
		stage = stageInput
	}
	a.lastFailure = playbackSample{
		stage: stage, issue: code, route: route, elapsed: time.Since(start),
		switching: a.current != nil && a.current.stream != nil,
	}
}

func (p *playback) sample(switching bool, code playbackIssue) playbackSample {
	s := p.stream
	var stage playbackStage
	switch {
	case !s.Ready():
		stage = stageDecode
	case s.Preparing():
		stage = stagePresent
	case code != issueNone:
		stage = stagePlayback
	case s.Ended():
		stage = stageEnded
	case s.Playing():
		stage = stagePlaying
	default:
		stage = stagePaused
	}
	return playbackSample{stage: stage, issue: code, route: p.route, switching: switching, elapsed: time.Since(p.opened)}
}

func (a *application) diagnosticReport() string {
	var system diagnosticSystem
	if a.systemInfo != nil {
		system = a.systemInfo()
	}
	sample := a.lastFailure
	if p := a.candidate; p != nil {
		sample = p.sample(true, issueNone)
	} else if p := a.current; sample.issue == issueNone && p != nil && p.stream != nil {
		sample = p.sample(false, issueNone)
	}
	return sample.report(system)
}

const playbackBackend = "Windows Media Foundation / Direct3D 11"

// Both the preview and the clipboard use exactly this allowlist. Elapsed
// is real time since the open request, frozen on failure, never media time.
func (s playbackSample) report(system diagnosticSystem) string {
	version, commit, _ := packageIdentity()
	route := s.route.label()
	if s.stage == stageIdle {
		route = "未選択"
	} else if s.switching {
		route += "（切替）"
	}
	stage := s.stage.label()
	if s.issue != issueNone {
		stage += "で失敗"
	}
	elapsed := fmt.Sprintf("%d 秒", max(0, s.elapsed/time.Second))
	if s.elapsed >= 24*time.Hour {
		elapsed = "24 時間以上"
	}
	return fmt.Sprintf("Niconeon MyGo %s\nコミット　%s\nOS　%s\n再生方式　%s\n再生経路　%s\n段階　%s\n経過　%s\nエラー分類　%s",
		version, commit, system.label(), playbackBackend, route, stage, elapsed, s.issue.label())
}

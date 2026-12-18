package main

import (
	"errors"
	"fmt"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func stampTestPackage(t *testing.T) {
	t.Helper()
	v, c := packageVersion, packageCommit
	t.Cleanup(func() { packageVersion, packageCommit = v, c })
	packageVersion, packageCommit = "1.20.3", strings.Repeat("abcd", 10)
}

func TestPackageIdentityRequiresBothStamps(t *testing.T) {
	stampTestPackage(t)
	version, commit := packageVersion, packageCommit
	if v, c, s := packageIdentity(); v != "v"+version || c != commit || s != "未署名" {
		t.Fatalf("wrong stamped identity %q %q %q", v, c, s)
	}
	for _, bad := range [][2]string{
		{"", ""}, {"", commit}, {version, ""}, {"1.2.3\nprivate@example.invalid", commit},
		{"1.2.3.4", commit}, {version, commit[:39]}, {version, commit + "\n"},
		{version, strings.Repeat("g", 40)}, {version, `C:\users\test-pii-mark\clip.mp4`},
	} {
		packageVersion, packageCommit = bad[0], bad[1]
		if v, c, s := packageIdentity(); v != "開発ビルド" || c != "未設定" || s != "未確認" {
			t.Fatalf("accepted invalid package stamp %q", bad)
		}
	}
}

type diagnosticMediaError uint32

func (diagnosticMediaError) Error() string { return "Cookie=PII-TEST; filename=C:\\PII-TEST.mp4" }
func (e diagnosticMediaError) MediaFoundationCodes() (uint32, uint32) {
	return 0x1234abcd, uint32(e)
}

func TestDiagnosticMediaFamiliesAndTime(t *testing.T) {
	stampTestPackage(t)
	system := diagnosticSystem{10, 0, 26100, 0xaa64}
	for _, tc := range []struct {
		err   error
		label string
	}{
		{diagnosticMediaError(0xc00d36fa), "AUDIO_OUTPUT (0xC00Dxxxx)"},
		{diagnosticMediaError(0xc00d1234), "MEDIA (0xC00Dxxxx)"},
		{diagnosticMediaError(0x8007abcd), "WINDOWS (0x8007xxxx)"},
		{diagnosticMediaError(0x1234abcd), "MEDIA"},
		{errors.New("PII-TEST@example.invalid 0xC00D36FA"), "MEDIA"},
	} {
		code := mediaIssue(fmt.Errorf("PII-TEST %w", tc.err))
		s := playbackSample{stage: stagePresent, issue: code, route: routeDrop, switching: true, elapsed: 2999 * time.Millisecond}
		want := "Niconeon MyGo v1.20.3\nコミット　" + packageCommit + "\nOS　Windows 10.0.26100 ARM64 / アプリ x64\n" +
			"再生方式　Windows Media Foundation / Direct3D 11\n再生経路　プレーヤーにドロップ（切替）\n段階　最初の映像の表示で失敗\n経過　2 秒\nエラー分類　" + tc.label
		if got := s.report(system); got != want {
			t.Fatalf("unexpected diagnostic fields: %q", got)
		}
	}
	for _, tc := range []struct {
		sample               playbackSample
		stage, elapsed, code string
	}{
		{playbackSample{}, "待機中", "0 秒", "なし"},
		{playbackSample{stage: stageDecode, issue: issueTimeout, elapsed: 20 * time.Second}, "最初の映像の読み込みで失敗", "20 秒", "START_TIMEOUT"},
		{playbackSample{stage: stageEnded, elapsed: 31 * time.Hour}, "再生終了", "24 時間以上", "なし"},
		{playbackSample{stage: stageDecode, issue: issueNoFrame, elapsed: -time.Second}, "最初の映像の読み込みで失敗", "0 秒", "NO_FRAME"},
	} {
		want := "段階　" + tc.stage + "\n経過　" + tc.elapsed + "\nエラー分類　" + tc.code
		if !strings.HasSuffix(tc.sample.report(diagnosticSystem{}), want) {
			t.Errorf("wrong diagnostic suffix for %+v", tc.sample)
		}
	}
}

func TestDiagnosticRejectedSwitchAndRecovery(t *testing.T) {
	a := newApplication()
	defer a.close()
	p := a.replace(testStream(t), "PII-TEST.mp4", false)
	p.stream.Pause()
	a.openVideo = func(string) (*ui.VideoPlayer, error) {
		return nil, diagnosticMediaError(0xc00dea79)
	}
	for _, tc := range []struct {
		path, stage, code string
	}{
		{"PII-TEST.webm", "ファイルの確認", "INPUT"},
		{filepath.Join(t.TempDir(), "PII-TEST.mp4"), "ファイルの確認", "READ"},
		{filepath.Join("testdata", "silent.mp4"), "再生の初期化", "MEDIA (0xC00Dxxxx)"},
	} {
		a.openSelection([]string{tc.path})
		got := a.diagnosticReport()
		if strings.Contains(got, "PII-TEST") || !strings.Contains(got, "再生経路　ファイル選択（切替）\n段階　"+tc.stage+"で失敗") ||
			!strings.HasSuffix(got, "エラー分類　"+tc.code) || a.current != p || !p.stream.Paused() || got != a.diagnosticReport() {
			t.Fatalf("failed switch lost its classification or changed playback: %q", got)
		}
	}
	a.replace(testStream(t), "PII-TEST-new.mp4", true)
	if got := a.diagnosticReport(); !strings.Contains(got, "再生経路　同期デモ\n段階　再生中") || !strings.HasSuffix(got, "エラー分類　なし") {
		t.Fatalf("stale issue after successful switch: %q", got)
	}
}

func TestDiagnosticPlaybackRoutes(t *testing.T) {
	a := newApplication()
	defer a.close()
	a.openVideo = func(string) (*ui.VideoPlayer, error) { return testStream(t), nil }
	a.post = func(f func()) { f() }
	clip := filepath.Join("testdata", "silent.mp4")
	check := func(route string) {
		t.Helper()
		got := a.diagnosticReport()
		if !strings.Contains(got, "再生経路　"+route+"\n") || strings.Contains(got, "silent") {
			t.Fatalf("unexpected route for the same video: %q", got)
		}
	}
	check("未選択")
	a.openFrom([]string{clip}, routeStartup)
	check("起動時に指定")
	a.openSelection([]string{clip})
	check("ファイル選択")
	a.playListed(clip)
	check("ファイルパネル")
	a.openFrom([]string{clip}, routeDrop)
	check("プレーヤーにドロップ")
	a.open(clip, routeDemo)
	check("同期デモ")
}

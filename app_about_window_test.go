package main

import (
	"errors"
	"os"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/transfer"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

func TestAboutWindowAndBundledLicenses(t *testing.T) {
	stampTestPackage(t)
	a := newApplication()
	defer a.close()
	player := ui.NewTester(a.draw, 640, 400)
	keyboardMenu(t, player, aboutTitle, ui.KeyEnter)
	if a.about == nil || len(player.Menu()) != 0 || player.HasText("依存ライセンス") {
		t.Fatal("about window should be separate from the player")
	}
	w := a.about
	view := ui.NewTester(a.drawAboutWindow, 448, 360)
	view.SetScale(1.5)
	for _, line := range []string{"Niconeon MyGo v1.20.3", packageCommit, "github.com/sh4869221b/niconeon-mygo", "未署名", "Windows Media Foundation / Direct3D 11", "MP4 / M4V / MOV", "H.264 / AAC"} {
		if !view.HasText(line) {
			t.Fatalf("missing %q from overview: %q", line, view.Texts())
		}
	}
	tabToControl(t, view, "パッケージ情報")
	view.Key(0, ui.KeyEnd)
	if line, ok := view.Access("基準は H.264 / AAC の MP4 です。再生可否は Windows のデコーダーに依存します。"); !ok || line.Offscreen {
		t.Fatal("cannot reach format information at minimum size")
	}
	tabToControl(t, view, "依存ライセンス")
	view.Key(0, ui.KeySpace)
	if !view.HasText("NOTICES.md") || !view.HasText("third_party") {
		t.Fatal("missing bundled notices")
	}
	tabToControl(t, view, "依存関係")
	seen := make(map[string]bool)
	for i, entry := range licenses {
		if i != 0 {
			view.Key(0, ui.KeySpace)
			view.Key(0, ui.KeyDown)
			view.Key(0, ui.KeyEnter)
		}
		if w.license != entry.label || !view.HasText(entry.label) {
			t.Fatalf("selected %q instead of %q", w.license, entry.label)
		}
		for _, suffix := range []string{"-LICENSE", "-PATENTS"} {
			if suffix == "-PATENTS" && !entry.patents {
				continue
			}
			name := entry.prefix + suffix
			body, err := os.ReadFile("third_party/" + name)
			if err != nil || len(body) == 0 || !view.HasText(strings.ReplaceAll(string(body), "\r\n", "\n")) {
				t.Fatalf("missing or changed text for %s (%v)", name, err)
			}
			seen[name] = true
		}
	}
	files, err := os.ReadDir("third_party")
	if err != nil || len(files) != len(seen) {
		t.Fatalf("incomplete license list: %d files, %d shown (%v)", len(files), len(seen), err)
	}
	tabToControl(t, view, "許諾本文")
	view.Key(0, ui.KeyEnd)
	if title, ok := view.Access(w.license); !ok || !title.Offscreen {
		t.Fatal("license text did not scroll by keyboard")
	}
	chooseMenu(t, player, aboutTitle)
	if a.about != w {
		t.Fatal("opened a second about window")
	}
	view.Key(0, ui.KeyEscape)
	player.Frame()
	if a.about != nil || !controlFocused(player, "メニュー") {
		t.Fatal("Escape did not restore player focus")
	}
}

func TestAboutDiagnosticPreviewAndCopy(t *testing.T) {
	stampTestPackage(t)
	a := newApplication()
	defer a.close()
	var reads, writes int
	a.systemInfo = func() diagnosticSystem {
		reads++
		return diagnosticSystem{10, 0, 26100, 0x8664}
	}
	const mark = "PII-TEST"
	p := a.replace(testStream(t), mark+".mp4", false)
	p.folder, p.sidecar, p.fileSource = "C:\\"+mark, mark+".comments.json", mark
	p.id, p.draft, p.notice, p.savedNotice = "sm9876543210", mark, mark+"@example.invalid", mark
	p.bodies = []string{mark}
	p.allCues = makeDanmakuCues([]timedComment{{Body: mark}})
	a.message, a.title, a.settings.notice, a.filters.draft = mark, mark, mark, "Cookie="+mark
	player := ui.NewTester(a.draw, 900, 600)
	player.RightClickAt(450, 300)
	if err := player.ChooseMenuItem(aboutTitle); err != nil {
		t.Fatal(err)
	}
	w := a.about
	var copied string
	w.write = func(data transfer.Data, opts ...mygo.ClipboardOptions) error {
		writes++
		if !slices.Equal(data.Formats(), []transfer.Format{transfer.Text}) || len(opts) != 1 || !opts[0].Concealed {
			t.Fatal("expected plain text excluded from Windows history and sync")
		}
		if writes == 1 {
			return errors.New("clipboard " + mark)
		}
		body, err := data.Read(transfer.Text)
		copied = string(body)
		return err
	}
	view := ui.NewTester(a.drawAboutWindow, 448, 360)
	view.SetScale(1.5)
	private := func() {
		t.Helper()
		for _, s := range append(view.Texts(), w.report, copied) {
			for _, hidden := range []string{mark, p.id, "Cookie=", ".mp4", "C:\\", "example.invalid"} {
				if strings.Contains(s, hidden) {
					t.Fatal("private text reached about window or clipboard")
				}
			}
		}
	}
	private()
	if reads != 0 || writes != 0 || w.report != "" || view.HasText("表示内容をコピー") {
		t.Fatal("automatic diagnostic collection or copy")
	}
	click(t, view, "診断情報を表示")
	private()
	preview := w.report
	if reads != 1 || writes != 0 || !strings.Contains(preview, "段階　再生中") {
		t.Fatal("expected one preview only")
	}
	for line := range strings.SplitSeq(preview, "\n") {
		if !view.HasText(line) {
			t.Fatalf("report line not previewed: %q", line)
		}
	}
	tabToControl(t, view, "診断の内容")
	view.Key(0, ui.KeyEnd)
	if line, ok := view.Access("アプリは診断情報を保存・送信しません。コピー後はほかのアプリからも読み取れます。"); !ok || line.Offscreen {
		t.Fatal("cannot reach the clipboard notice at minimum size")
	}
	view.Key(0, ui.KeyM)
	player.Advance(time.Second)
	player.Frame()
	if a.muted || p.stream.Position() != time.Second {
		t.Fatal("opening diagnostics interrupted the player")
	}
	p.stream.Pause()
	click(t, view, "表示内容をコピー")
	private()
	if writes != 1 || !view.HasText("コピーできませんでした") {
		t.Fatal("clipboard failure was not reported")
	}
	click(t, view, "表示内容をコピー")
	private()
	if reads != 1 || writes != 2 || copied != preview || !view.HasText("診断情報をコピーしました") {
		t.Fatal("copy changed the preview or repeated system queries")
	}
	click(t, view, "更新")
	if reads != 2 || writes != 2 || !view.HasText("段階　一時停止") || w.notice != "" {
		t.Fatal("explicit refresh did not take a fresh snapshot")
	}
	click(t, view, "概要")
	if w.report != "" || view.HasText("表示内容をコピー") {
		t.Fatal("stale snapshot after leaving diagnostics")
	}
	click(t, view, "閉じる")
	if a.about != nil || a.settings.queue != nil || a.cache.queue != nil || !p.stream.Paused() {
		t.Fatal("about wrote data or changed player state")
	}
}

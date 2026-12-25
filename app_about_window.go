package main

import (
	"embed"
	"runtime/debug"
	"slices"
	"strings"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
	"github.com/sh4869221b/niconico-mygo-shared/mygo"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/transfer"
	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

const aboutTitle = "バージョン情報"

// Read the same license texts that go into the ZIP. Do not open files
// relative to the current movie, working directory or installed EXE.
//
//go:embed third_party/*-LICENSE third_party/*-PATENTS
var credits embed.FS

func sharedVersion() string {
	if info, ok := debug.ReadBuildInfo(); ok {
		for _, dep := range info.Deps {
			if dep.Path == "github.com/sh4869221b/niconico-mygo-shared" && dep.Replace == nil {
				return dep.Version
			}
		}
	}
	return "開発版"
}

var licenses = []struct {
	label, prefix string
	patents       bool
}{
	{"MyGo 改修版 (shared " + sharedVersion() + ") ・ MIT", "mygo", false},
	{"Go 1.27.5 ・ BSD-3-Clause", "go", true},
	{"purego v0.11.3 ・ Apache-2.0", "purego", false},
	{"go-text/typesetting v0.3.5 ・ Unlicense OR BSD-3-Clause", "go-text-typesetting", false},
	{"golang.org/x/image v0.49.0 ・ BSD-3-Clause", "golang-x-image", true},
	{"golang.org/x/net v0.65.0 ・ BSD-3-Clause", "golang-x-net", true},
	{"golang.org/x/text v0.45.0 ・ BSD-3-Clause", "golang-x-text", true},
	{"Unicode データ ・ Unicode License v3", "Unicode", false},
	{"Public Suffix List ・ MPL-2.0", "public-suffix-list", false},
}

type aboutPage uint8

const (
	aboutOverview aboutPage = iota
	aboutLicenses
	aboutDiagnostics
)

type aboutWindow struct {
	win     *mygo.Window
	page    aboutPage
	license string
	report  string // a snapshot, never refreshed on a timer or by copying
	notice  string
	write   func(transfer.Data, ...mygo.ClipboardOptions) error
}

func (a *application) openAboutWindow() {
	if a.closed {
		return
	}
	if a.about == nil {
		a.about = &aboutWindow{license: licenses[0].label, write: mygo.Clipboard.Write}
	}
	w := a.about
	a.showPlayerWindow(&w.win, mygo.WindowOptions{
		Title: aboutTitle + " | " + appName,
		Width: 552, Height: 500, MinWidth: 448, MinHeight: 360,
		Content: ui.View(a.drawAboutWindow),
	}, func() { a.about = nil })
}

func (a *application) drawAboutWindow(c *ui.Context) {
	w := a.about
	if a.closed || w == nil {
		return
	}
	show := func(page aboutPage) {
		w.page, w.report, w.notice = page, "", ""
		if page == aboutDiagnostics {
			w.report = a.diagnosticReport()
		}
		c.Invalidate()
	}
	ui.Column(c).Fill().Background(c.Theme().Background).Children(func() {
		ui.Row(c).FillWidth().Gap(8).Padding(12, 16).Wrap().Children(func() {
			if ui.Button(c, "概要").Disabled(w.page == aboutOverview).Clicked() {
				show(aboutOverview)
			}
			if ui.Button(c, "依存ライセンス").Disabled(w.page == aboutLicenses).Clicked() {
				show(aboutLicenses)
			}
			if ui.Button(c, "診断情報を表示").Disabled(w.page == aboutDiagnostics).Clicked() {
				show(aboutDiagnostics)
			}
		})
		ui.Divider(c)
		switch w.page {
		case aboutLicenses:
			w.drawLicenses(c)
		case aboutDiagnostics:
			ui.Scroll(c.Key(w.page)).FillWidth().Grow(1).MinHeight(0).Padding(16).Gap(6).Focusable().Label("診断の内容").Children(func() {
				ui.Text(c, "直近の再生操作").Bold().FontSize(18)
				for line := range strings.SplitSeq(w.report, "\n") {
					ui.Text(c, line).FillWidth().Wrap()
				}
				ui.Text(c, "表示時点の内容です。経過は動画を開いてから、失敗時は失敗までの時間です。").TextColor(c.Theme().TextMuted).Wrap()
				ui.Text(c, "アプリは診断情報を保存・送信しません。コピー後はほかのアプリからも読み取れます。").Wrap()
			})
		default:
			drawPackageInfo(c)
		}
		ui.Divider(c)
		if w.notice != "" {
			ui.Text(c, w.notice).Role(ui.RoleStatus).Padding(8, 16, 0, 16).Wrap()
		}
		ui.Row(c).FillWidth().Shrink(0).Gap(8).Padding(12, 16).AlignItems(ui.Center).Children(func() {
			if w.page == aboutDiagnostics {
				if ui.Button(c, "更新").Clicked() {
					show(aboutDiagnostics)
				}
				if ui.Button(c, "表示内容をコピー").Clicked() {
					w.copyReport()
					c.Invalidate()
				}
			}
			ui.Box(c).Grow(1)
			if ui.Button(c, "閉じる").Clicked() || playerToggleShortcut(c, ui.KeyEscape) {
				if w.win != nil {
					w.win.Update(w.win.Close)
				} else {
					a.about = nil
					a.menuButton.Focus()
				}
			}
		})
	})
}

func drawPackageInfo(c *ui.Context) {
	version, commit, signature := packageIdentity()
	ui.Scroll(c.Key(aboutOverview)).FillWidth().Grow(1).MinHeight(0).Padding(16).Gap(8).Focusable().Label("パッケージ情報").Children(func() {
		ui.Text(c, "Niconeon MyGo "+version).Bold().FontSize(22)
		ui.Text(c, "github.com/sh4869221b/niconeon-mygo").Wrap()
		ui.Text(c, "コミット\u3000"+commit).FillWidth().Wrap()
		ui.Text(c, "梱包時の EXE 署名\u3000"+signature).Wrap()
		ui.Text(c, "ZIP の SHA-256 と同梱の SOURCE.txt を配布元と照合してください。").Wrap().TextColor(c.Theme().TextMuted)
		ui.Divider(c)
		ui.Text(c, "ローカル再生").Bold().FontSize(18)
		ui.Text(c, playbackBackend).Wrap()
		ui.Text(c, "選択できる形式\u3000"+strings.ToUpper(strings.Join(mediafile.Extensions(), " / "))).Wrap()
		ui.Text(c, "基準は H.264 / AAC の MP4 です。再生可否は Windows のデコーダーに依存します。").Wrap()
	})
}

func (w *aboutWindow) drawLicenses(c *ui.Context) {
	labels := make([]string, len(licenses))
	for i, entry := range licenses {
		labels[i] = entry.label
	}
	ui.Column(c).FillWidth().Padding(12, 16).Gap(8).Children(func() {
		ui.Text(c, "出典と改修範囲は同梱の NOTICES.md、許諾本文は third_party にあります。").Wrap()
		ui.Select(c, &w.license, labels).Label("依存関係").FillWidth().MinWidth(0)
	})
	entry := licenses[slices.Index(labels, w.license)]
	body := ui.Scroll(c.Key(entry.prefix)).FillWidth().Grow(1).MinHeight(0).Padding(0, 16, 16, 16).Gap(12).Focusable().Label("許諾本文")
	body.Children(func() {
		ui.Text(c, entry.label).Bold().FillWidth().Wrap()
		show := func(suffix string) {
			path := "third_party/" + entry.prefix + suffix
			text := ui.Local(body, suffix, func() string {
				data, err := credits.ReadFile(path)
				if err != nil {
					return "本文を表示できません。"
				}
				return strings.ReplaceAll(string(data), "\r\n", "\n")
			})
			ui.Text(c, *text).FillWidth().Wrap()
		}
		show("-LICENSE")
		if entry.patents {
			show("-PATENTS")
		}
	})
}

func (w *aboutWindow) copyReport() {
	// Ask Windows to exclude this explicit copy from history and cloud
	// sync. Do not read the clipboard or reflect a native error string.
	if err := w.write(transfer.TextData(w.report), mygo.ClipboardOptions{Concealed: true}); err != nil {
		w.notice = "コピーできませんでした。もう一度お試しください。"
		return
	}
	w.notice = "診断情報をコピーしました。"
}

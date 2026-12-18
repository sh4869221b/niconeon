package main

import (
	"slices"
	"strconv"

	"github.com/sh4869221b/niconico-mygo-shared/mygo/ui"
)

type rateEditor struct {
	field                  ui.Handle
	draft, remove, message string
}

func rateLabel(rate float64) string {
	return strconv.FormatFloat(rate, 'f', -1, 64) + "×"
}

// Selecting a rate always checks the current source, including a retry
// after it refused the saved speed. A list-only edit keeps both the actual
// rate and any different preference for the next file.
func (a *application) commitRates(next playerSettings, selectRate bool) bool {
	if selectRate || next.PlaybackRatePercent != a.settings.values.PlaybackRatePercent {
		if !a.current.setRate(next.rate()) {
			if a.win != nil {
				a.win.Invalidate() // show the refusal even on a paused player
			}
			return false
		}
		if a.candidate != nil {
			a.candidate.pendingRate = next.rate()
		}
	}
	a.settings.values = next
	a.saveSettings(next)
	return true
}

func (a *application) selectRate(rate float64) {
	next := a.settings.values
	for _, percent := range next.RatePresets {
		if float64(percent)/100 == rate {
			next.PlaybackRatePercent = percent
			a.commitRates(next, true)
			return
		}
	}
	a.current.rateNotice = "選択肢にない速度です。現在は " + rateLabel(a.current.stream.Rate()) + " です。"
}

func (values playerSettings) rateLabels() []string {
	labels := make([]string, len(values.RatePresets))
	for i, percent := range values.RatePresets {
		labels[i] = rateLabel(float64(percent) / 100)
	}
	return labels
}

func (a *application) drawRate(c *ui.Context, name string) ui.Element {
	p, values := a.current, a.settings.values
	labels := values.rateLabels()
	// The source may have refused the preference. Show its actual rate
	// even when it isn't in the user's list.
	label := rateLabel(p.stream.Rate())
	// Override the select's default minimum as well as its preferred
	// width, leaving room for the full clock and seek range in narrow windows.
	selector := ui.Select(c, &label, labels).Width(88).MinWidth(88).Label(name)
	if selector.Changed() {
		if i := slices.Index(labels, label); i >= 0 {
			a.selectRate(float64(values.RatePresets[i]) / 100)
			c.Invalidate()
		}
	}
	return selector
}

func (a *application) drawRateEditor(c *ui.Context, e *rateEditor) {
	values := a.settings.values
	labels := values.rateLabels()
	finish := func(next playerSettings, err error) {
		switch {
		case err != nil:
			e.message = err.Error()
		case a.commitRates(next, false):
			e.remove, e.draft, e.message = rateLabel(next.rate()), "", ""
		default:
			e.message = "" // the player owns the source-specific refusal
		}
		c.Invalidate()
	}
	ui.Text(c, "0.5～2 の範囲で、小数第2位まで指定できます。").TextColor(c.Theme().TextMuted).Wrap()
	ui.Row(c).Gap(8).AlignItems(ui.Center).Children(func() {
		input := ui.TextInput(c, &e.draft).Bind(&e.field).Width(120).Label("追加する速度").Placeholder("例  1.15")
		if input.Changed() {
			e.message = ""
		}
		ui.Text(c, "×")
		if ui.PrimaryButton(c, "追加して適用").Clicked() || input.Submitted() {
			finish(values.addRate(e.draft))
		}
	})
	var hint string
	ui.Row(c).Gap(8).AlignItems(ui.Center).Children(func() {
		if ui.Select(c, &e.remove, labels).Width(120).Label("削除する速度").Changed() {
			e.message = ""
		}
		i := slices.Index(labels, e.remove)
		if i < 0 {
			return
		}
		next, err := values.removeRate(values.RatePresets[i])
		if err != nil {
			hint = err.Error()
		} else if next.PlaybackRatePercent != values.PlaybackRatePercent {
			hint = "削除後の速度は " + rateLabel(next.rate()) + " です。"
		}
		if ui.Button(c, "削除").Disabled(err != nil).Clicked() {
			finish(next, err)
		}
	})
	ui.Text(c, hint).TextColor(c.Theme().TextMuted).Hidden(hint == "")
	message := e.message
	if message == "" {
		message = a.current.rateNotice
	}
	ui.Text(c, message).Role(ui.RoleStatus).Wrap().Hidden(message == "")
	standard := values.withPresets(defaultRatePresets())
	if standard.PlaybackRatePercent != values.PlaybackRatePercent {
		ui.Text(c, "標準に戻すと 1× になります。").TextColor(c.Theme().TextMuted)
	}
	if ui.Button(c, "標準に戻す").Disabled(slices.Equal(values.RatePresets, standard.RatePresets)).Clicked() {
		finish(standard, nil)
	}
}

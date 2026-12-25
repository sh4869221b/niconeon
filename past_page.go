package main

import (
	"context"
	"crypto/rand"
	_ "embed"
	"fmt"
	"strings"
	"time"

	"github.com/sh4869221b/niconeon-mygo/internal/mediafile"
)

//go:embed past_page.js
var pastPageScript string

type pastEval func(context.Context, string) (any, error)

func (eval pastEval) request(ctx context.Context, id string, before int64, key posterKey) (fetchedComments, error) {
	if id != "" && (!mediafile.ValidID(id) || before <= 0) {
		return fetchedComments{}, errInvalidID
	}
	if err := ctx.Err(); err != nil {
		return fetchedComments{}, err
	}
	job := "niconeon_" + rand.Text()
	code := fmt.Sprintf("%s(%q,%d,%q)", pastPageScript, id, before, job)
	value, err := eval(ctx, code)
	if ctx.Err() != nil {
		// EvalContext stops waiting. Abort the browser's actual fetch too.
		timeout, stop := context.WithTimeout(context.Background(), time.Second)
		defer stop()
		_, _ = eval(timeout, fmt.Sprintf("window[%q]?.abort()", job))
		return fetchedComments{}, ctx.Err()
	}
	if err != nil {
		return fetchedComments{}, errStreamRead
	}
	switch value {
	case "ready":
		if id == "" {
			return fetchedComments{}, nil
		}
	case "login":
		return fetchedComments{}, errPastLogin
	case "limit":
		return fetchedComments{}, errPastLimit
	case "refused":
		return fetchedComments{}, errPastRefused
	case "timeout":
		return fetchedComments{}, context.DeadlineExceeded
	case "network":
		return fetchedComments{}, errStreamRead
	}
	v, _ := value.(map[string]any)
	targets, _ := v["targets"].(string)
	page, _ := v["page"].(string)
	if id == "" || len(targets) > 64<<10 || len(page) == 0 || len(page) > streamResponseLimit {
		return fetchedComments{}, errInvalidStreamJSON
	}
	expected, err := threadTargets([]byte(targets))
	if err != nil {
		return fetchedComments{}, err
	}
	blocks, err := readCommentBlocks(strings.NewReader(page), int64(len(page)))
	if err != nil {
		return fetchedComments{}, err
	}
	return blocks.decode(expected, id, key)
}

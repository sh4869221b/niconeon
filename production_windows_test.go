//go:build windows && amd64 && niconeon_production_test

package main

import (
	"testing"

	"github.com/egoist/mygo"
)

// A stale -X path is silently ignored by the Go linker. Exercise the
// production flags from package.ps1 without an environment override.
func TestWindowsProduction(t *testing.T) {
	t.Setenv("MYGO_ENV", "")
	if mygo.IsDev() {
		t.Fatal("MyGo production flag did not take effect")
	}
}

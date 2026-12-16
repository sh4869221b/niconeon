//go:build windows && amd64

package main

import (
	"syscall"
	"unsafe"
)

// Ask for the native machine separately from the x64 process. Older
// systems can omit it. Never format the OS description or machine name.
func windowsDiagnosticSystem() diagnosticSystem {
	var system diagnosticSystem
	var version struct { // RTL_OSVERSIONINFOW
		size, major, minor, build, platform uint32
		description                         [128]uint16
	}
	version.size = uint32(unsafe.Sizeof(version))
	getVersion := syscall.NewLazyDLL("ntdll.dll").NewProc("RtlGetVersion")
	if getVersion.Find() == nil {
		if status, _, _ := getVersion.Call(uintptr(unsafe.Pointer(&version))); status == 0 {
			system.major, system.minor, system.build = version.major, version.minor, version.build
		}
	}
	isWow64 := syscall.NewLazyDLL("kernel32.dll").NewProc("IsWow64Process2")
	if process, err := syscall.GetCurrentProcess(); err == nil && isWow64.Find() == nil {
		var app, native uint16
		if ok, _, _ := isWow64.Call(uintptr(process), uintptr(unsafe.Pointer(&app)), uintptr(unsafe.Pointer(&native))); ok != 0 {
			system.machine = native
		}
	}
	return system
}

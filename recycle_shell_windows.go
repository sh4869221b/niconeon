//go:build windows && amd64

package main

import (
	"fmt"
	"runtime"
	"syscall"
	"unsafe"
)

var (
	ole32          = syscall.NewLazyDLL("ole32.dll")
	shell32        = syscall.NewLazyDLL("shell32.dll")
	coInitializeEx = ole32.NewProc("CoInitializeEx")
	coUninitialize = ole32.NewProc("CoUninitialize")
	coTaskMemFree  = ole32.NewProc("CoTaskMemFree")
	shCreateItem   = shell32.NewProc("SHCreateItemFromParsingName")

	iidShellItem      = syscall.GUID{Data1: 0x43826d1e, Data2: 0xe718, Data3: 0x42ee, Data4: [8]byte{0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}}
	bhidTransfer      = syscall.GUID{Data1: 0xd5e346a1, Data2: 0xf753, Data3: 0x4932, Data4: [8]byte{0xb4, 3, 0x45, 0x74, 0x80, 0x0e, 0x24, 0x98}}
	iidTransferSource = syscall.GUID{Data1: 0x00adb003, Data2: 0xbde9, Data3: 0x45c6, Data4: [8]byte{0x8e, 0x29, 0xd0, 0x9f, 0x93, 0x53, 0xe1, 0x08}}
)

// The vtables stop at the last method we use (ShObjIdl_core.h).
type shellItem struct {
	vt *struct {
		query, addRef, release, bindToHandler, getParent, getDisplayName uintptr
	}
}

type transferSource struct {
	vt *struct {
		query, addRef, release, advise, unadvise, setProperties, openItem, moveItem, recycleItem uintptr
	}
}

func (s *shellItem) release() {
	syscall.SyscallN(s.vt.release, uintptr(unsafe.Pointer(s)))
}

func parseShellItem(name string) (*shellItem, error) {
	p, err := syscall.UTF16PtrFromString(name)
	if err != nil {
		return nil, err
	}
	var item *shellItem
	hr, _, _ := shCreateItem.Call(uintptr(unsafe.Pointer(p)), 0, uintptr(unsafe.Pointer(&iidShellItem)), uintptr(unsafe.Pointer(&item)))
	if uint32(hr) != 0 || item == nil {
		return nil, fmt.Errorf("SHCreateItemFromParsingName 0x%08X", uint32(hr))
	}
	return item, nil
}

func (s *shellItem) path() string {
	const sigdnFileSysPath = 0x80058000
	var p *uint16
	hr, _, _ := syscall.SyscallN(s.vt.getDisplayName, uintptr(unsafe.Pointer(s)), sigdnFileSysPath, uintptr(unsafe.Pointer(&p)))
	if uint32(hr) != 0 || p == nil {
		return ""
	}
	defer coTaskMemFree.Call(uintptr(unsafe.Pointer(p)))
	var n int
	for *(*uint16)(unsafe.Add(unsafe.Pointer(p), n*2)) != 0 {
		n++
	}
	return syscall.UTF16ToString(unsafe.Slice(p, n))
}

// Use the filesystem folder's recycle-only operation. There is no delete
// request, confirm/continue response or alternative operation on failure.
func recycleShell(path string, verify func() bool) (string, error) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()
	const apartmentThreaded = 2
	hr, _, _ := coInitializeEx.Call(0, apartmentThreaded)
	if uint32(hr) > 1 {
		return "", fmt.Errorf("CoInitializeEx 0x%08X", uint32(hr))
	}
	defer coUninitialize.Call()
	bin, err := parseShellItem("::{645FF040-5081-101B-9F08-00AA002F954E}")
	if err != nil {
		return "", err
	}
	defer bin.release()
	item, err := parseShellItem(path)
	if err != nil {
		return "", err
	}
	defer item.release()
	if item.path() != path {
		return "", fmt.Errorf("unexpected Shell path")
	}
	var parent *shellItem
	hr, _, _ = syscall.SyscallN(item.vt.getParent, uintptr(unsafe.Pointer(item)), uintptr(unsafe.Pointer(&parent)))
	if uint32(hr) != 0 || parent == nil {
		return "", fmt.Errorf("GetParent 0x%08X", uint32(hr))
	}
	defer parent.release()
	var source *transferSource
	hr, _, _ = syscall.SyscallN(parent.vt.bindToHandler, uintptr(unsafe.Pointer(parent)), 0,
		uintptr(unsafe.Pointer(&bhidTransfer)), uintptr(unsafe.Pointer(&iidTransferSource)), uintptr(unsafe.Pointer(&source)))
	if uint32(hr) != 0 || source == nil {
		return "", fmt.Errorf("BindToHandler 0x%08X", uint32(hr))
	}
	defer syscall.SyscallN(source.vt.release, uintptr(unsafe.Pointer(source)))

	var moved *shellItem
	if !verify() {
		return "", fmt.Errorf("source changed")
	}
	hr, _, _ = syscall.SyscallN(source.vt.recycleItem, uintptr(unsafe.Pointer(source)),
		uintptr(unsafe.Pointer(item)), uintptr(unsafe.Pointer(bin)), 0, uintptr(unsafe.Pointer(&moved)))
	if moved != nil {
		defer moved.release()
	}
	if uint32(hr) != 0 && uint32(hr) != 0x00270008 || moved == nil {
		return "", fmt.Errorf("RecycleItem 0x%08X, destination=%t", uint32(hr), moved != nil)
	}
	return moved.path(), nil
}

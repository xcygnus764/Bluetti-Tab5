//go:build windows

package main

import (
	"errors"
	"sort"
	"strings"
	"syscall"
	"time"
	"unsafe"
)

var (
	k32                 = syscall.NewLazyDLL("kernel32.dll")
	pGetCommState       = k32.NewProc("GetCommState")
	pSetCommState       = k32.NewProc("SetCommState")
	pSetCommTimeouts    = k32.NewProc("SetCommTimeouts")
	pEscapeCommFunction = k32.NewProc("EscapeCommFunction")
	pPurgeComm          = k32.NewProc("PurgeComm")
	adv                 = syscall.NewLazyDLL("advapi32.dll")
	pRegOpenKeyExW      = adv.NewProc("RegOpenKeyExW")
	pRegEnumValueW      = adv.NewProc("RegEnumValueW")
	pRegCloseKey        = adv.NewProc("RegCloseKey")
)

type dcb struct {
	DCBlength  uint32
	BaudRate   uint32
	Flags      uint32
	wReserved  uint16
	XonLim     uint16
	XoffLim    uint16
	ByteSize   byte
	Parity     byte
	StopBits   byte
	XonChar    byte
	XoffChar   byte
	ErrorChar  byte
	EofChar    byte
	EvtChar    byte
	wReserved1 uint16
}

type commTimeouts struct {
	ReadIntervalTimeout         uint32
	ReadTotalTimeoutMultiplier  uint32
	ReadTotalTimeoutConstant    uint32
	WriteTotalTimeoutMultiplier uint32
	WriteTotalTimeoutConstant   uint32
}

type winPort struct {
	h        syscall.Handle
	dtr, rts bool
}

func openPort(name string) (serialPort, error) {
	p, err := syscall.UTF16PtrFromString(`\\.\` + name)
	if err != nil {
		return nil, err
	}
	h, err := syscall.CreateFile(p, syscall.GENERIC_READ|syscall.GENERIC_WRITE, 0, nil, syscall.OPEN_EXISTING, 0, 0)
	if err != nil {
		return nil, errors.New(name + " を開けません（ほかのアプリが使っていませんか）: " + err.Error())
	}
	var d dcb
	d.DCBlength = uint32(unsafe.Sizeof(d))
	pGetCommState.Call(uintptr(h), uintptr(unsafe.Pointer(&d)))
	d.BaudRate = 115200
	d.Flags = 1 // fBinary; DTR / RTS controlled by hand
	d.ByteSize = 8
	d.Parity = 0
	d.StopBits = 0
	if r, _, e := pSetCommState.Call(uintptr(h), uintptr(unsafe.Pointer(&d))); r == 0 {
		syscall.CloseHandle(h)
		return nil, errors.New("ポートの設定に失敗: " + e.Error())
	}
	// a read returns at once with what is there, or after 50 ms with nothing
	t := commTimeouts{ReadIntervalTimeout: 0xFFFFFFFF, ReadTotalTimeoutMultiplier: 0xFFFFFFFF, ReadTotalTimeoutConstant: 50,
		WriteTotalTimeoutConstant: 5000}
	pSetCommTimeouts.Call(uintptr(h), uintptr(unsafe.Pointer(&t)))
	return &winPort{h: h}, nil
}

func (w *winPort) Read(b []byte) (int, error) {
	var n uint32
	err := syscall.ReadFile(w.h, b, &n, nil)
	return int(n), err
}

func (w *winPort) Write(b []byte) (int, error) {
	var n uint32
	err := syscall.WriteFile(w.h, b, &n, nil)
	return int(n), err
}

func (w *winPort) esc(f uintptr) { pEscapeCommFunction.Call(uintptr(w.h), f) }

// SetDTR / SetRTS: like esptool on Windows, setting RTS sends DTR again so
// the USB-serial driver passes the new line state on.
func (w *winPort) SetDTR(on bool) {
	w.dtr = on
	if on {
		w.esc(5)
	} else {
		w.esc(6)
	}
}
func (w *winPort) SetRTS(on bool) {
	w.rts = on
	if on {
		w.esc(3)
	} else {
		w.esc(4)
	}
	w.SetDTR(w.dtr)
}
func (w *winPort) Flush() { pPurgeComm.Call(uintptr(w.h), 0x0008|0x0004) }
func (w *winPort) Close() error {
	return syscall.CloseHandle(w.h)
}

// listPorts: the COM ports Windows knows now (HKLM\HARDWARE\DEVICEMAP\SERIALCOMM).
// A USB one (the Tab5 / CoreS3 show up as USB serial) is marked.
func listPorts() []portInfo {
	var key syscall.Handle
	path, _ := syscall.UTF16PtrFromString(`HARDWARE\DEVICEMAP\SERIALCOMM`)
	const hklm = 0x80000002
	if r, _, _ := pRegOpenKeyExW.Call(hklm, uintptr(unsafe.Pointer(path)), 0, 0x20019, uintptr(unsafe.Pointer(&key))); r != 0 {
		return nil
	}
	defer pRegCloseKey.Call(uintptr(key))
	var out []portInfo
	for i := 0; i < 256; i++ {
		name := make([]uint16, 256)
		nlen := uint32(len(name))
		data := make([]uint16, 64)
		dlen := uint32(len(data) * 2)
		var typ uint32
		r, _, _ := pRegEnumValueW.Call(uintptr(key), uintptr(i), uintptr(unsafe.Pointer(&name[0])), uintptr(unsafe.Pointer(&nlen)),
			0, uintptr(unsafe.Pointer(&typ)), uintptr(unsafe.Pointer(&data[0])), uintptr(unsafe.Pointer(&dlen)))
		if r != 0 {
			break
		}
		dev := syscall.UTF16ToString(name[:nlen])
		com := syscall.UTF16ToString(data)
		out = append(out, portInfo{Name: com, USB: strings.Contains(strings.ToUpper(dev), "USB")})
	}
	sort.Slice(out, func(a, b int) bool { return comNum(out[a].Name) < comNum(out[b].Name) })
	return out
}

var _ = time.Second

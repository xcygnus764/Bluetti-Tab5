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
	pQueryDosDeviceW    = k32.NewProc("QueryDosDeviceW")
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

// listPorts: the COM ports Windows knows now. Two ways, joined: the registry
// (HKLM\HARDWARE\DEVICEMAP\SERIALCOMM, which also says which are USB) and the
// device name list (QueryDosDevice). What failed goes to the page's log.
func listPorts() []portInfo {
	seen := map[string]*portInfo{}
	var out []*portInfo
	add := func(name string, usb bool) {
		name = strings.ToUpper(strings.TrimSpace(name))
		if !strings.HasPrefix(name, "COM") || comNum(name) <= 0 {
			return
		}
		if p := seen[name]; p != nil {
			p.USB = p.USB || usb
			return
		}
		p := &portInfo{Name: name, USB: usb}
		seen[name] = p
		out = append(out, p)
	}
	var key syscall.Handle
	path, _ := syscall.UTF16PtrFromString(`HARDWARE\DEVICEMAP\SERIALCOMM`)
	r, _, _ := pRegOpenKeyExW.Call(uintptr(0x80000002), uintptr(unsafe.Pointer(path)), 0, 0x20019, uintptr(unsafe.Pointer(&key)))
	if r != 0 {
		if r != 2 { // 2 = no key: no serial port at all
			logf("COM ポートの一覧（レジストリ）が読めません: コード %d", r)
		}
	} else {
		for i := 0; i < 256; i++ {
			name := make([]uint16, 512)
			nlen := uint32(len(name))
			data := make([]uint16, 128)
			dlen := uint32(len(data) * 2)
			var typ uint32
			e, _, _ := pRegEnumValueW.Call(uintptr(key), uintptr(i), uintptr(unsafe.Pointer(&name[0])), uintptr(unsafe.Pointer(&nlen)),
				0, uintptr(unsafe.Pointer(&typ)), uintptr(unsafe.Pointer(&data[0])), uintptr(unsafe.Pointer(&dlen)))
			if e == 259 { // no more items
				break
			}
			if e != 0 {
				logf("COM ポートの一覧（レジストリ %d 番目）: コード %d", i, e)
				continue
			}
			dev := syscall.UTF16ToString(name[:nlen])
			add(syscall.UTF16ToString(data[:dlen/2]), strings.Contains(strings.ToUpper(dev), "USB"))
		}
		pRegCloseKey.Call(uintptr(key))
	}
	// all device names: "COM3", "COM12", ...
	buf := make([]uint16, 65536)
	n, _, e := pQueryDosDeviceW.Call(0, uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)))
	if n == 0 {
		logf("COM ポートの一覧（デバイス名）が読めません: %v", e)
	} else {
		start := 0
		for i := 0; i < int(n); i++ {
			if buf[i] == 0 {
				if i > start {
					add(syscall.UTF16ToString(buf[start:i]), false)
				}
				start = i + 1
			}
		}
	}
	res := make([]portInfo, 0, len(out))
	for _, p := range out {
		res = append(res, *p)
	}
	sort.Slice(res, func(a, b int) bool { return comNum(res[a].Name) < comNum(res[b].Name) })
	if len(res) == 0 {
		logf("COM ポートが見つかりません。Tab5 を USB でつなぎ、デバイスマネージャーの「ポート（COM と LPT）」に出ているか確かめてください")
	}
	return res
}

var _ = time.Second

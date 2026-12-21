//go:build !windows

package main

// Not for use: only so the app builds and can be tested on Linux against a
// pretend chip on a pseudo-terminal.

import (
	"os"
	"syscall"
	"unsafe"
)

type unixPort struct{ f *os.File }

func openPort(name string) (serialPort, error) {
	f, err := os.OpenFile(name, os.O_RDWR|syscall.O_NOCTTY, 0)
	if err != nil {
		return nil, err
	}
	// raw mode
	var t syscall.Termios
	syscall.Syscall(syscall.SYS_IOCTL, f.Fd(), syscall.TCGETS, uintptr(unsafe.Pointer(&t)))
	t.Iflag = 0
	t.Oflag = 0
	t.Lflag = 0
	t.Cflag |= syscall.CS8 | syscall.CREAD | syscall.CLOCAL
	t.Cc[syscall.VMIN] = 0
	t.Cc[syscall.VTIME] = 1
	syscall.Syscall(syscall.SYS_IOCTL, f.Fd(), syscall.TCSETS, uintptr(unsafe.Pointer(&t)))
	return &unixPort{f}, nil
}
func (u *unixPort) Read(b []byte) (int, error) {
	n, err := u.f.Read(b)
	if n == 0 && err != nil && err.Error() == "EOF" {
		return 0, nil
	}
	return n, err
}
func (u *unixPort) Write(b []byte) (int, error) { return u.f.Write(b) }
func (u *unixPort) SetDTR(bool)                 {}
func (u *unixPort) SetRTS(bool)                 {}
func (u *unixPort) Flush()                      {}
func (u *unixPort) Close() error                { return u.f.Close() }
func listPorts() []portInfo                     { return nil }

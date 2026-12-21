package main

// Writes firmware over USB with the chip's own ROM loader (the same protocol
// as esptool / the web flasher), so nothing else needs installing.
//   Tab5   (ESP32-P4): release channel, or the beta channel with the password
//   CoreS3 sub unit (ESP32-S3): the latest sub unit firmware
// Files come from the GitHub repository. Settings on the device are kept
// (the settings area is never written).

import (
	"bytes"
	"compress/zlib"
	"crypto/md5"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"net/http"
	"strconv"
	"strings"
	"time"
)

const repoBase = "https://raw.githubusercontent.com/xcygnus764/Bluetti-Tab5/main/"

// sha256 of the beta password (the text itself is not kept in the app)
const betaHash = "5647fffc40526646be32918474d9c2effd2e8ea4df50bce505ca3a92ef181679"

type serialPort interface {
	Read([]byte) (int, error)
	Write([]byte) (int, error)
	SetDTR(bool)
	SetRTS(bool)
	Flush()
	Close() error
}

type portInfo struct {
	Name string `json:"name"`
	USB  bool   `json:"usb"`
}

func comNum(s string) int {
	n, _ := strconv.Atoi(strings.TrimPrefix(strings.ToUpper(s), "COM"))
	return n
}

func betaOK(pw string) bool {
	h := sha256.Sum256([]byte(pw))
	return hex.EncodeToString(h[:]) == betaHash
}

// ---- progress shown on the page ----
type flashState struct {
	Busy  bool   `json:"busy"`
	Pct   int    `json:"pct"`
	Step  string `json:"step"`
	Done  bool   `json:"done"`
	Error string `json:"error"`
}

var fl flashState

func flashSet(f func(s *flashState)) {
	mu.Lock()
	f(&fl)
	mu.Unlock()
}

type part struct {
	off  uint32
	data []byte
	name string
}

func download(path string) ([]byte, error) {
	c := &http.Client{Timeout: 120 * time.Second}
	r, err := c.Get(repoBase + path + "?cb=" + strconv.FormatInt(time.Now().Unix(), 10))
	if err != nil {
		return nil, fmt.Errorf("ダウンロードできません（インターネットにつながっていますか）: %v", err)
	}
	defer r.Body.Close()
	if r.StatusCode != 200 {
		return nil, fmt.Errorf("%s: %s", path, r.Status)
	}
	return io.ReadAll(r.Body)
}

// what to write: target "tab5" (beta when the password is right) or "cores3"
func fetchParts(target string, beta bool) ([]part, string, uint32, error) {
	if target == "tab5" {
		ch := "release"
		if beta {
			ch = "beta"
		}
		v, err := download("ota/" + ch + "/latest.txt")
		if err != nil {
			return nil, "", 0, err
		}
		list := []struct {
			off  uint32
			name string
		}{{0x2000, "bootloader.bin"}, {0x8000, "partition-table.bin"}, {0xF000, "ota_data_initial.bin"}, {0x20000, "bluetti-tab5.bin"}}
		var ps []part
		for _, l := range list {
			flashSet(func(s *flashState) { s.Step = "ダウンロード中: " + l.name })
			b, err := download("ota/" + ch + "/" + l.name)
			if err != nil {
				return nil, "", 0, err
			}
			ps = append(ps, part{l.off, b, l.name})
		}
		if len(ps[3].data) < 1024 || ps[3].data[0] != 0xE9 {
			return nil, "", 0, errors.New("ダウンロードしたファームが正しくありません")
		}
		return ps, ch + " " + strings.TrimSpace(string(v)), 18, nil // ESP32-P4
	}
	// CoreS3 sub unit: latest.txt = "<number> <size> <md5>"
	lt, err := download("ota/cores3/latest.txt")
	if err != nil {
		return nil, "", 0, err
	}
	f := strings.Fields(string(lt))
	if len(f) < 3 {
		return nil, "", 0, errors.New("子機ファームの情報が読めません")
	}
	app, err := download("ota/cores3/sub_unit_v" + f[0] + ".bin")
	if err != nil {
		return nil, "", 0, err
	}
	sum := md5.Sum(app)
	if hex.EncodeToString(sum[:]) != strings.ToLower(f[2]) || len(app) < 16 || app[0] != 0xE9 || app[12] != 9 {
		return nil, "", 0, errors.New("ダウンロードした子機ファームが正しくありません")
	}
	// sub_unit_vN.bin is the whole flash image (bootloader, partition table,
	// app), written at 0x0 - the same as the Tab5 does
	ps := []part{{0x0, app, "sub_unit_v" + f[0] + ".bin"}}
	return ps, "sub unit v" + f[0], 9, nil // ESP32-S3
}

// ---- ROM loader protocol ----
type rom struct {
	p   serialPort
	buf []byte
}

func slip(b []byte) []byte {
	o := []byte{0xC0}
	for _, c := range b {
		switch c {
		case 0xC0:
			o = append(o, 0xDB, 0xDC)
		case 0xDB:
			o = append(o, 0xDB, 0xDD)
		default:
			o = append(o, c)
		}
	}
	return append(o, 0xC0)
}

// readFrame: one SLIP frame, or an error after the timeout
func (r *rom) readFrame(timeout time.Duration) ([]byte, error) {
	end := time.Now().Add(timeout)
	tmp := make([]byte, 4096)
	for {
		// a frame already in the buffer?
		if s := bytes.IndexByte(r.buf, 0xC0); s >= 0 {
			if e := bytes.IndexByte(r.buf[s+1:], 0xC0); e >= 0 {
				raw := r.buf[s+1 : s+1+e]
				r.buf = r.buf[s+1+e:] // keep the end marker: it may start the next frame
				if len(raw) == 0 {
					continue
				}
				var f []byte
				for i := 0; i < len(raw); i++ {
					if raw[i] == 0xDB && i+1 < len(raw) {
						i++
						if raw[i] == 0xDC {
							f = append(f, 0xC0)
						} else {
							f = append(f, 0xDB)
						}
					} else {
						f = append(f, raw[i])
					}
				}
				return f, nil
			}
		} else {
			r.buf = r.buf[:0]
		}
		if time.Now().After(end) {
			return nil, errors.New("timeout")
		}
		n, err := r.p.Read(tmp)
		if err != nil {
			return nil, err
		}
		r.buf = append(r.buf, tmp[:n]...)
	}
}

func checksum(d []byte) uint32 {
	c := uint32(0xEF)
	for _, b := range d {
		c ^= uint32(b)
	}
	return c
}

// command: sends one command and returns the reply's data (status checked)
func (r *rom) command(op byte, data []byte, chk uint32, timeout time.Duration) (uint32, []byte, error) {
	pkt := make([]byte, 8, 8+len(data))
	pkt[0] = 0
	pkt[1] = op
	binary.LittleEndian.PutUint16(pkt[2:], uint16(len(data)))
	binary.LittleEndian.PutUint32(pkt[4:], chk)
	pkt = append(pkt, data...)
	if _, err := r.p.Write(slip(pkt)); err != nil {
		return 0, nil, err
	}
	end := time.Now().Add(timeout)
	for {
		left := time.Until(end)
		if left <= 0 {
			return 0, nil, fmt.Errorf("応答がありません（命令 %#x）", op)
		}
		f, err := r.readFrame(left)
		if err != nil {
			return 0, nil, fmt.Errorf("応答がありません（命令 %#x）", op)
		}
		if len(f) < 8 || f[0] != 1 || f[1] != op {
			continue // not ours (an earlier sync answer, boot text...)
		}
		val := binary.LittleEndian.Uint32(f[4:])
		d := f[8:]
		// status: 2 bytes (some loaders) or 4 bytes (ESP32-S3 / P4 ROM) after the data
		sl := 4
		switch op {
		case 0x13: // SPI_FLASH_MD5: 32 hex characters
			sl = len(d) - 32
		case 0x14: // GET_SECURITY_INFO: 20 bytes
			sl = len(d) - 20
		default:
			if len(d) < 4 {
				sl = len(d)
			}
		}
		if sl < 2 || sl > len(d) {
			return 0, nil, fmt.Errorf("おかしな応答（命令 %#x）", op)
		}
		st := d[len(d)-sl:]
		if st[0] != 0 {
			return 0, nil, fmt.Errorf("書き込み側がエラーを返しました（命令 %#x、コード %#x）", op, st[1])
		}
		return val, d[:len(d)-sl], nil
	}
}

func le(v ...uint32) []byte {
	b := make([]byte, 4*len(v))
	for i, x := range v {
		binary.LittleEndian.PutUint32(b[4*i:], x)
	}
	return b
}

// USB Serial/JTAG reset into the download mode (esptool's usb_reset)
func (r *rom) enterLoader() {
	p := r.p
	p.SetRTS(false)
	p.SetDTR(false)
	time.Sleep(100 * time.Millisecond)
	p.SetDTR(true)
	p.SetRTS(false)
	time.Sleep(100 * time.Millisecond)
	p.SetRTS(true)
	p.SetDTR(false)
	p.SetRTS(true)
	time.Sleep(100 * time.Millisecond)
	p.SetDTR(false)
	p.SetRTS(false)
}

func (r *rom) hardReset() {
	r.p.SetDTR(false)
	r.p.SetRTS(true)
	time.Sleep(200 * time.Millisecond)
	r.p.SetRTS(false)
}

func (r *rom) sync() error {
	payload := append([]byte{0x07, 0x07, 0x12, 0x20}, bytes.Repeat([]byte{0x55}, 32)...)
	for try := 0; try < 7; try++ {
		if try > 0 && try%3 == 0 {
			r.enterLoader()
			time.Sleep(500 * time.Millisecond)
		}
		r.p.Flush()
		r.buf = r.buf[:0]
		if _, _, err := r.command(0x08, payload, 0, 300*time.Millisecond); err == nil {
			// the ROM answers a sync several times: let the rest go by
			time.Sleep(100 * time.Millisecond)
			r.p.Flush()
			r.buf = r.buf[:0]
			return nil
		}
	}
	return errors.New("書き込みモードに入れません。USB ケーブルを挿し直すか、本体の BOOT（G0）を押しながらリセットしてから、もう一度試してください")
}

func flashRun(port, target, pw string) {
	beta := target == "tab5" && pw != ""
	if beta && !betaOK(pw) {
		flashSet(func(s *flashState) { *s = flashState{Error: "合言葉が違います"} })
		return
	}
	flashSet(func(s *flashState) { *s = flashState{Busy: true, Step: "ファームをダウンロード中"} })
	fail := func(e error) {
		logf("書き込み失敗: %v", e)
		flashSet(func(s *flashState) { s.Busy = false; s.Error = e.Error() })
	}
	parts, label, wantChip, err := fetchParts(target, beta)
	if err != nil {
		fail(err)
		return
	}
	flashSet(func(s *flashState) { s.Step = port + " を開いています" })
	p, err := openPort(port)
	if err != nil {
		fail(err)
		return
	}
	defer p.Close()
	r := &rom{p: p}
	flashSet(func(s *flashState) { s.Step = "書き込みモードに切り替え中" })
	r.enterLoader()
	time.Sleep(600 * time.Millisecond)
	if err := r.sync(); err != nil {
		fail(err)
		return
	}
	// which chip is it?
	if _, d, err := r.command(0x14, nil, 0, 3*time.Second); err == nil && len(d) >= 16 {
		chip := binary.LittleEndian.Uint32(d[12:])
		if chip != wantChip {
			names := map[uint32]string{18: "Tab5（ESP32-P4）", 9: "CoreS3（ESP32-S3）"}
			n := names[chip]
			if n == "" {
				n = fmt.Sprintf("別の機器（チップ %d）", chip)
			}
			fail(fmt.Errorf("つながっているのは %s です。書き込む先の選択を確かめてください", n))
			return
		}
	}
	if wantChip == 9 {
		// ESP32-S3 reset into the loader over its own USB: the RTC watchdog and
		// the super watchdog keep running and restart it a few seconds into a
		// long write (the CoreS3 vanished while its firmware was being written).
		// Turn them off for the loader, as esptool does.
		const rtc = 0x60008000
		wr := func(a, v uint32) { r.command(0x09, le(a, v, 0xFFFFFFFF, 0), 0, 2*time.Second) }
		wr(rtc+0xB0, 0x50D83AA1) // WDT write protect off
		wr(rtc+0x98, 0)          // RTC WDT off
		wr(rtc+0xB0, 0)
		wr(rtc+0xB8, 0x8F1D312A) // SWD write protect off
		if v, _, err := r.command(0x0A, le(rtc+0xB4), 0, 2*time.Second); err == nil {
			wr(rtc+0xB4, v|1<<31) // SWD feeds itself
		}
		wr(rtc+0xB8, 0)
	}
	if _, _, err := r.command(0x0D, le(0, 0), 0, 3*time.Second); err != nil { // SPI_ATTACH
		fail(err)
		return
	}
	if _, _, err := r.command(0x0B, le(0, 16<<20, 64<<10, 4<<10, 256, 0xFFFF), 0, 3*time.Second); err != nil { // 16 MB
		fail(err)
		return
	}
	total := 0
	for _, pt := range parts {
		total += len(pt.data)
	}
	doneBytes := 0
	const blk = 0x400
	for _, pt := range parts {
		var zb bytes.Buffer
		zw, _ := zlib.NewWriterLevel(&zb, zlib.BestCompression)
		zw.Write(pt.data)
		zw.Close()
		z := zb.Bytes()
		nblk := (len(z) + blk - 1) / blk
		eraseBlocks := (len(pt.data) + blk - 1) / blk
		want := md5.Sum(pt.data)
		ok := false
		for attempt := 1; attempt <= 2 && !ok; attempt++ {
			flashSet(func(s *flashState) { s.Step = "書き込み中: " + pt.name })
			eraseT := time.Duration(10+len(pt.data)*40/(1<<20)) * time.Second
			if wantChip == 9 {
				// CoreS3: plain (not compressed) writing, exactly as the Tab5
				// does when it updates the sub unit - that way is proven
				nb := (len(pt.data) + blk - 1) / blk
				if _, _, err := r.command(0x02, le(uint32(len(pt.data)), uint32(nb), blk, pt.off, 0), 0, eraseT+15*time.Second); err != nil {
					fail(err)
					return
				}
				for i := 0; i < nb; i++ {
					chunk := make([]byte, blk)
					for k := range chunk {
						chunk[k] = 0xFF
					}
					copy(chunk, pt.data[i*blk:])
					pl := append(le(blk, uint32(i), 0, 0), chunk...)
					var err error
					for t := 0; t < 3; t++ {
						if _, _, err = r.command(0x03, pl, checksum(chunk), 5*time.Second); err == nil {
							break
						}
					}
					if err != nil {
						fail(fmt.Errorf("%s の %d / %d 番目: %v", pt.name, i+1, nb, err))
						return
					}
					approx := doneBytes + len(pt.data)*(i+1)/nb
					flashSet(func(s *flashState) { s.Pct = approx * 100 / total })
				}
			} else {
				if _, _, err := r.command(0x10, le(uint32(eraseBlocks*blk), uint32(nblk), blk, pt.off, 0), 0, eraseT); err != nil {
					fail(err)
					return
				}
				for i := 0; i < nblk; i++ {
					chunk := z[i*blk:]
					if len(chunk) > blk {
						chunk = chunk[:blk]
					}
					pl := append(le(uint32(len(chunk)), uint32(i), 0, 0), chunk...)
					if _, _, err := r.command(0x11, pl, checksum(chunk), 15*time.Second); err != nil {
						fail(fmt.Errorf("%s の %d / %d 番目: %v", pt.name, i+1, nblk, err))
						return
					}
					approx := doneBytes + len(pt.data)*(i+1)/nblk
					flashSet(func(s *flashState) { s.Pct = approx * 100 / total })
				}
			}
			// check what was written
			flashSet(func(s *flashState) { s.Step = "確認中: " + pt.name })
			_, d, err := r.command(0x13, le(pt.off, uint32(len(pt.data)), 0, 0), 0, time.Duration(15+len(pt.data)*20/(1<<20))*time.Second)
			if err != nil {
				logf("%s の確認: %v", pt.name, err)
				continue
			}
			got := strings.ToLower(string(d))
			if len(d) == 16 {
				got = hex.EncodeToString(d)
			}
			ok = got == hex.EncodeToString(want[:])
			if !ok {
				logf("%s の確認（%d 回目）: 書いた中身 %s / 期待 %s（%d バイト、圧縮 %d ブロック）", pt.name, attempt, got,
					hex.EncodeToString(want[:]), len(pt.data), nblk)
			}
		}
		if !ok {
			fail(fmt.Errorf("%s の確認で一致しませんでした（2回試しました）。下の「動作の記録」を開発者に送ってください", pt.name))
			return
		}
		doneBytes += len(pt.data)
	}
	if wantChip != 9 {
		r.command(0x12, le(1), 0, 2*time.Second) // FLASH_DEFL_END, stay in the loader; then reset
	}
	if wantChip == 9 {
		// the USB reset left "boot into the loader" set: clear it, or the
		// CoreS3 comes straight back to the loader instead of starting
		r.command(0x09, le(0x6000812C, 0, 1, 0), 0, 2*time.Second)
	}
	r.hardReset()
	logf("書き込み完了: %s（%s）", label, port)
	flashSet(func(s *flashState) {
		*s = flashState{Done: true, Pct: 100, Step: "完了: " + label + "。自動で再起動します"}
	})
}

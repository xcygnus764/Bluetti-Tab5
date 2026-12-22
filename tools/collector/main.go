// Display Plus Collector — a Windows app that collects the Tab5's 1-minute
// records over Wi-Fi into a folder on the PC (DATA\YYYY\MM\YYYYMMDD.CSV, the
// same layout as the SD card) and shows a daily summary.
// CoreS3 children keep their own records; the Tab5 lists those on this Wi-Fi
// (/api/info "children") and they go to CHILD<n>\DATA\..., shown as 子機<n>-<unit>.
//
// One .exe, no install. It runs a small page on this PC only (127.0.0.1) and
// opens it in the browser; closing that page leaves it running in the
// background for automatic collection, "終了" on the page quits it.
//
// Build (from any OS):  GOOS=windows GOARCH=amd64 go build -ldflags "-H windowsgui -s -w" -o DisplayPlusCollector.exe
package main

import (
	"bufio"
	_ "embed"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

const appVersion = "2026-12-22a"

//go:embed page.html
var page []byte

type Config struct {
	Host     string `json:"host"`     // Tab5 address: bluetti.local or an IP
	Folder   string `json:"folder"`   // where DATA\ goes
	Interval int    `json:"interval"` // minutes between automatic collections, 0 = off
}

var (
	mu       sync.Mutex
	cfg      Config
	cfgPath  string
	logLines []string
	lastRun  time.Time
	lastOK   bool
	busy     bool
	units    []map[string]any
	tab5Ver  string
	quit     = make(chan struct{})
	client   = &http.Client{Timeout: 90 * time.Second}
)

func logf(f string, a ...any) {
	mu.Lock()
	defer mu.Unlock()
	line := time.Now().Format("15:04:05 ") + fmt.Sprintf(f, a...)
	logLines = append(logLines, line)
	if len(logLines) > 200 {
		logLines = logLines[len(logLines)-200:]
	}
}

func exeDir() string {
	p, err := os.Executable()
	if err != nil {
		return "."
	}
	return filepath.Dir(p)
}

func loadCfg() {
	cfgPath = filepath.Join(exeDir(), "DisplayPlusCollector.json")
	cfg = Config{Host: "bluetti.local", Folder: filepath.Join(exeDir(), "DisplayPlusData"), Interval: 15}
	if b, err := os.ReadFile(cfgPath); err == nil {
		_ = json.Unmarshal(b, &cfg)
	}
}

func saveCfg() {
	b, _ := json.MarshalIndent(cfg, "", "  ")
	_ = os.WriteFile(cfgPath, b, 0644)
}

func get(host, path string) (*http.Response, error) {
	r, err := client.Get("http://" + host + path)
	if err != nil {
		return nil, err
	}
	if r.StatusCode != 200 {
		r.Body.Close()
		return nil, fmt.Errorf("%s: %s", path, r.Status)
	}
	return r, nil
}

// collect fetches what was added since the last time, day by day.
func collect() {
	mu.Lock()
	if busy {
		mu.Unlock()
		return
	}
	busy = true
	c := cfg
	mu.Unlock()
	ok := false
	defer func() {
		mu.Lock()
		busy = false
		lastRun = time.Now()
		lastOK = ok
		mu.Unlock()
	}()

	r, err := get(c.Host, "/api/info")
	if err != nil {
		logf("Tab5 につながりません（%s）: %v", c.Host, err)
		return
	}
	var info struct {
		Version  string           `json:"version"`
		Units    []map[string]any `json:"units"`
		Children []struct {
			Num int    `json:"num"`
			ID  string `json:"id"`
			IP  string `json:"ip"`
		} `json:"children"`
	}
	err = json.NewDecoder(r.Body).Decode(&info)
	r.Body.Close()
	if err != nil {
		logf("Tab5 の返事が読めません: %v（ファームが古い場合は更新してください）", err)
		return
	}
	mu.Lock()
	units, tab5Ver = info.Units, info.Version
	mu.Unlock()

	got, files, okT := collectDays(c.Host, filepath.Join(c.Folder, "DATA"), "Tab5")
	if !okT {
		return
	}
	for _, ch := range info.Children {
		if ch.Num < 1 || ch.Num > 9 || net.ParseIP(ch.IP) == nil {
			continue
		}
		g, f, okC := collectDays(ch.IP, filepath.Join(c.Folder, fmt.Sprintf("CHILD%d", ch.Num), "DATA"), fmt.Sprintf("子機%d", ch.Num))
		got += g
		files += f
		if !okC {
			logf("子機%d（%s）からは取れませんでした（次回また試します）", ch.Num, ch.IP)
		}
	}
	ok = true
	if files == 0 {
		logf("新しい記録はありません")
	} else {
		logf("%d 日分を更新しました（%.1f KB）", files, float64(got)/1024)
	}
}

// collectDays fetches one device's day files (Tab5 or a CoreS3 child) into root.
func collectDays(host, root, who string) (int64, int, bool) {
	r, err := get(host, "/api/days")
	if err != nil {
		logf("%s: 日付の一覧が取れません: %v", who, err)
		return 0, 0, false
	}
	var dl struct {
		Days []struct {
			D    string `json:"d"`
			Size int64  `json:"size"`
		} `json:"days"`
	}
	err = json.NewDecoder(r.Body).Decode(&dl)
	r.Body.Close()
	if err != nil {
		logf("%s: 日付の一覧が読めません: %v", who, err)
		return 0, 0, false
	}
	got, files := int64(0), 0
	for _, d := range dl.Days {
		if !digits8(d.D) { // a name from the Tab5 becomes a path: digits only
			continue
		}
		dir := filepath.Join(root, d.D[:4], d.D[4:6])
		if err := os.MkdirAll(dir, 0755); err != nil {
			logf("フォルダを作れません: %v", err)
			return got, files, false
		}
		path := filepath.Join(dir, d.D+".CSV")
		var have int64
		if st, err := os.Stat(path); err == nil {
			have = st.Size()
		}
		if have > d.Size { // the Tab5's file is shorter than ours: take it again
			have = 0
		}
		if have == d.Size {
			continue
		}
		r, err := get(host, fmt.Sprintf("/api/csv?d=%s&from=%d", d.D, have))
		if err != nil {
			logf("%s: %v", d.D, err)
			return got, files, false
		}
		flag := os.O_CREATE | os.O_WRONLY | os.O_APPEND
		if have == 0 {
			flag = os.O_CREATE | os.O_WRONLY | os.O_TRUNC
		}
		f, err := os.OpenFile(path, flag, 0644)
		if err != nil {
			r.Body.Close()
			logf("書き込めません: %v", err)
			return got, files, false
		}
		n, err := io.Copy(f, r.Body)
		f.Close()
		r.Body.Close()
		if err != nil {
			logf("%s: 途中で切れました（次回続きから取ります）: %v", d.D, err)
			return got, files, false
		}
		got += n
		files++
	}
	return got, files, true
}

// ---- daily summary from the collected CSVs ----
type DayUnit struct {
	Day    string  `json:"day"`
	Unit   string  `json:"unit"`
	Model  string  `json:"model"`
	InWh   float64 `json:"inWh"`
	OutWh  float64 `json:"outWh"`
	SocMin int     `json:"socMin"`
	SocMax int     `json:"socMax"`
	Rows   int     `json:"rows"`
}

func summary(days int) []DayUnit {
	all := dayPaths()
	// the newest days (any device), newest first
	seen := map[string]bool{}
	var dl []string
	for i := len(all) - 1; i >= 0; i-- {
		d := dayOf(all[i])
		if !seen[d] {
			seen[d] = true
			dl = append(dl, d)
		}
	}
	sort.Sort(sort.Reverse(sort.StringSlice(dl)))
	if days > 0 && len(dl) > days {
		dl = dl[:days]
	}
	var out []DayUnit
	for _, day := range dl {
		per := map[string]*DayUnit{}
		for _, p := range all {
			if dayOf(p) != day {
				continue
			}
			f, err := os.Open(p)
			if err != nil {
				continue
			}
			sc := bufio.NewScanner(f)
			for sc.Scan() {
				c := strings.Split(sc.Text(), ",")
				if len(c) < 8 || c[0] == "time" {
					continue
				}
				if _, e1 := strconv.Atoi(c[1]); e1 != nil {
					continue
				}
				u := unitKey(p, c[1])
				soc, _ := strconv.Atoi(c[3])
				ai, _ := strconv.ParseFloat(c[4], 64)
				di, _ := strconv.ParseFloat(c[5], 64)
				ao, _ := strconv.ParseFloat(c[6], 64)
				do, _ := strconv.ParseFloat(c[7], 64)
				d := per[u]
				if d == nil {
					d = &DayUnit{Day: day, Unit: u, Model: c[2], SocMin: 1000, SocMax: -1000}
					per[u] = d
				}
				d.InWh += (ai + di) / 60
				d.OutWh += (ao + do) / 60
				if soc >= 0 && soc <= 100 {
					if soc < d.SocMin {
						d.SocMin = soc
					}
					if soc > d.SocMax {
						d.SocMax = soc
					}
				}
				d.Rows++
			}
			f.Close()
		}
		var keys []string
		for k := range per {
			keys = append(keys, k)
		}
		sort.Slice(keys, func(i, j int) bool { return unitLess(keys[i], keys[j]) })
		for _, k := range keys {
			d := per[k]
			if d.SocMax < 0 {
				d.SocMin, d.SocMax = -1, -1
			}
			out = append(out, *d)
		}
	}
	return out
}

// ---- where the records are: DATA (the Tab5) and CHILD<n>\DATA (CoreS3 children) ----
// Units are keyed "1", "2" ... for the Tab5's and "C1-1" ... for a child's.
func dataRoots() []string {
	mu.Lock()
	f := cfg.Folder
	mu.Unlock()
	roots := []string{filepath.Join(f, "DATA")}
	m, _ := filepath.Glob(filepath.Join(f, "CHILD*"))
	sort.Strings(m)
	for _, d := range m {
		if n, err := strconv.Atoi(strings.TrimPrefix(filepath.Base(d), "CHILD")); err == nil && n >= 1 && n <= 9 {
			roots = append(roots, filepath.Join(d, "DATA"))
		}
	}
	return roots
}
func childOfPath(p string) int { // 0 = the Tab5's
	mu.Lock()
	f := cfg.Folder
	mu.Unlock()
	rel, err := filepath.Rel(f, p)
	if err != nil {
		return 0
	}
	first := strings.Split(filepath.ToSlash(rel), "/")[0]
	if !strings.HasPrefix(first, "CHILD") {
		return 0
	}
	n, _ := strconv.Atoi(strings.TrimPrefix(first, "CHILD"))
	return n
}
func unitKey(p, unit string) string {
	if n := childOfPath(p); n > 0 {
		return fmt.Sprintf("C%d-%s", n, unit)
	}
	return unit
}
func dayOf(p string) string { return strings.TrimSuffix(filepath.Base(p), filepath.Ext(p)) }
func unitLess(a, b string) bool { // the Tab5's units first (by number), then the children's
	ca, cb := strings.HasPrefix(a, "C"), strings.HasPrefix(b, "C")
	if ca != cb {
		return !ca
	}
	if !ca {
		x, _ := strconv.Atoi(a)
		y, _ := strconv.Atoi(b)
		return x < y
	}
	return a < b
}

func digits8(s string) bool {
	if len(s) != 8 {
		return false
	}
	for _, c := range s {
		if c < '0' || c > '9' {
			return false
		}
	}
	return true
}

// guard: only this PC's own page may use the app (no other web site, no DNS
// tricks): the Host must be ours, and changes need a header a web page from
// elsewhere cannot send without being refused.
func guard(h http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Host != "127.0.0.1:47321" {
			http.Error(w, "forbidden", 403)
			return
		}
		if r.URL.Path != "/" && r.URL.Path != "/state" && r.URL.Path != "/summary" && r.URL.Path != "/ports" &&
			r.URL.Path != "/days" && r.URL.Path != "/day" && r.URL.Path != "/agg" &&
			r.Header.Get("X-DP") != "1" {
			http.Error(w, "forbidden", 403)
			return
		}
		h.ServeHTTP(w, r)
	})
}

// ---- one day's records for the graphs ----
// /days -> ["20261221", ...] newest first
// /day?d=YYYYMMDD -> {"units":{"1":{"model":..,"rows":[[minute,soc,acIn,dcIn,acOut,dcOut,packV,packA,tempC,remWh],...]}}}
func dayPaths() []string { // every device's day files, oldest day first
	var paths []string
	for _, root := range dataRoots() {
		_ = filepath.Walk(root, func(p string, fi os.FileInfo, err error) error {
			if err == nil && !fi.IsDir() && strings.EqualFold(filepath.Ext(p), ".csv") && digits8(strings.TrimSuffix(fi.Name(), filepath.Ext(fi.Name()))) {
				paths = append(paths, p)
			}
			return nil
		})
	}
	sort.SliceStable(paths, func(i, j int) bool { return dayOf(paths[i]) < dayOf(paths[j]) })
	return paths
}

type dayUnit struct {
	Model string       `json:"model"`
	Rows  [][]*float64 `json:"rows"`
}

func dayData(d string) map[string]*dayUnit {
	out := map[string]*dayUnit{}
	if !digits8(d) {
		return out
	}
	num := func(s string, bad float64) *float64 {
		v, err := strconv.ParseFloat(strings.TrimSpace(s), 64)
		if err != nil || v == bad {
			return nil
		}
		return &v
	}
	for _, root := range dataRoots() {
		p := filepath.Join(root, d[:4], d[4:6], d+".CSV")
		f, err := os.Open(p)
		if err != nil {
			continue
		}
		sc := bufio.NewScanner(f)
		for sc.Scan() {
			c := strings.Split(sc.Text(), ",")
			if len(c) < 12 || c[0] == "time" || len(c[0]) < 16 {
				continue
			}
			hh, e1 := strconv.Atoi(c[0][11:13])
			mm, e2 := strconv.Atoi(c[0][14:16])
			if e1 != nil || e2 != nil {
				continue
			}
			key := unitKey(p, c[1])
			u := out[key]
			if u == nil {
				u = &dayUnit{Model: c[2]}
				out[key] = u
			}
			m := float64(hh*60 + mm)
			row := []*float64{&m, num(c[3], -1), num(c[4], -99999), num(c[5], -99999), num(c[6], -99999), num(c[7], -99999),
				num(c[8], -99999), num(c[9], -99999), num(c[10], -100), num(c[11], -99999)}
			u.Rows = append(u.Rows, row)
		}
		f.Close()
	}
	return out
}

// ---- month / year totals for the bar graphs ----
// /agg?p=m&k=YYYYMM -> one bucket per day; /agg?p=y&k=YYYY -> one per month
type aggB struct {
	In, Out  float64
	SocMin   int
	SocMax   int
	TSum, TN float64
	Minutes  int
}

func aggData(period, key string) (map[string]map[string]any, int) {
	nb := 12
	if period == "m" {
		if len(key) != 6 {
			return nil, 0
		}
		y, _ := strconv.Atoi(key[:4])
		m, _ := strconv.Atoi(key[4:])
		nb = time.Date(y, time.Month(m)+1, 0, 0, 0, 0, 0, time.UTC).Day()
	} else if len(key) != 4 {
		return nil, 0
	}
	units := map[string][]*aggB{}
	models := map[string]string{}
	for _, p := range dayPaths() {
		d := strings.TrimSuffix(filepath.Base(p), filepath.Ext(p))
		if !strings.HasPrefix(d, key) {
			continue
		}
		var bi int
		if period == "m" {
			bi, _ = strconv.Atoi(d[6:8])
		} else {
			bi, _ = strconv.Atoi(d[4:6])
		}
		bi--
		if bi < 0 || bi >= nb {
			continue
		}
		f, err := os.Open(p)
		if err != nil {
			continue
		}
		sc := bufio.NewScanner(f)
		for sc.Scan() {
			c := strings.Split(sc.Text(), ",")
			if len(c) < 11 || c[0] == "time" {
				continue
			}
			u := unitKey(p, c[1])
			if units[u] == nil {
				units[u] = make([]*aggB, nb)
				for i := range units[u] {
					units[u][i] = &aggB{SocMin: -1, SocMax: -1}
				}
			}
			models[u] = c[2]
			b := units[u][bi]
			ai, _ := strconv.ParseFloat(c[4], 64)
			di, _ := strconv.ParseFloat(c[5], 64)
			ao, _ := strconv.ParseFloat(c[6], 64)
			do, _ := strconv.ParseFloat(c[7], 64)
			b.In += (ai + di) / 60
			b.Out += (ao + do) / 60
			if soc, err := strconv.Atoi(c[3]); err == nil && soc >= 0 && soc <= 100 {
				if b.SocMin < 0 || soc < b.SocMin {
					b.SocMin = soc
				}
				if soc > b.SocMax {
					b.SocMax = soc
				}
			}
			if t, err := strconv.ParseFloat(c[10], 64); err == nil && t != -100 {
				b.TSum += t
				b.TN++
			}
			b.Minutes++
		}
		f.Close()
	}
	out := map[string]map[string]any{}
	for u, bs := range units {
		var rows [][]any
		for _, b := range bs {
			var t any
			if b.TN > 0 {
				t = b.TSum / b.TN
			}
			var smin, smax any
			if b.SocMin >= 0 {
				smin, smax = b.SocMin, b.SocMax
			}
			rows = append(rows, []any{b.In, b.Out, smin, smax, t, b.Minutes})
		}
		out[u] = map[string]any{"model": models[u], "b": rows}
	}
	return out, nb
}

func openBrowser(url string) {
	if runtime.GOOS == "windows" {
		_ = exec.Command("rundll32", "url.dll,FileProtocolHandler", url).Start()
	} else {
		_ = exec.Command("xdg-open", url).Start()
	}
}

func jsonOut(w http.ResponseWriter, v any) {
	w.Header().Set("Content-Type", "application/json")
	_ = json.NewEncoder(w).Encode(v)
}

func main() {
	loadCfg()
	// one copy only: a newer start asks the running copy to quit and takes over
	// (so a downloaded new version is the one that runs)
	ln, err := net.Listen("tcp", "127.0.0.1:47321")
	if err != nil {
		req, _ := http.NewRequest("POST", "http://127.0.0.1:47321/quit", nil)
		req.Header.Set("X-DP", "1")
		if r, e := (&http.Client{Timeout: 3 * time.Second}).Do(req); e == nil {
			r.Body.Close()
		}
		for i := 0; i < 30 && err != nil; i++ {
			time.Sleep(200 * time.Millisecond)
			ln, err = net.Listen("tcp", "127.0.0.1:47321")
		}
		if err != nil {
			openBrowser("http://127.0.0.1:47321/")
			return
		}
	}
	mux := http.NewServeMux()
	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Write(page)
	})
	mux.HandleFunc("/state", func(w http.ResponseWriter, r *http.Request) {
		mu.Lock()
		defer mu.Unlock()
		lr := ""
		if !lastRun.IsZero() {
			lr = lastRun.Format("2006-01-02 15:04:05")
		}
		jsonOut(w, map[string]any{"cfg": cfg, "log": logLines, "lastRun": lr, "lastOK": lastOK, "busy": busy,
			"units": units, "tab5": tab5Ver, "flash": fl, "app": appVersion})
	})
	mux.HandleFunc("/config", func(w http.ResponseWriter, r *http.Request) {
		if r.Method != http.MethodPost {
			http.Error(w, "POST", 405)
			return
		}
		var c Config
		if err := json.NewDecoder(r.Body).Decode(&c); err != nil {
			http.Error(w, err.Error(), 400)
			return
		}
		c.Host = strings.TrimSpace(strings.TrimPrefix(strings.TrimPrefix(c.Host, "http://"), "https://"))
		c.Host = strings.TrimSuffix(c.Host, "/")
		if c.Host == "" || strings.TrimSpace(c.Folder) == "" || c.Interval < 0 {
			http.Error(w, "bad config", 400)
			return
		}
		mu.Lock()
		cfg = c
		saveCfg()
		mu.Unlock()
		logf("設定を保存しました")
		jsonOut(w, map[string]bool{"ok": true})
	})
	mux.HandleFunc("/collect", func(w http.ResponseWriter, r *http.Request) {
		go collect()
		jsonOut(w, map[string]bool{"ok": true})
	})
	mux.HandleFunc("/summary", func(w http.ResponseWriter, r *http.Request) {
		n, _ := strconv.Atoi(r.URL.Query().Get("days"))
		if n <= 0 {
			n = 31
		}
		jsonOut(w, summary(n))
	})
	mux.HandleFunc("/openfolder", func(w http.ResponseWriter, r *http.Request) {
		mu.Lock()
		dir := filepath.Join(cfg.Folder, "DATA")
		mu.Unlock()
		_ = os.MkdirAll(dir, 0755)
		if runtime.GOOS == "windows" {
			_ = exec.Command("explorer", dir).Start()
		}
		jsonOut(w, map[string]bool{"ok": true})
	})
	mux.HandleFunc("/days", func(w http.ResponseWriter, r *http.Request) {
		ps := dayPaths()
		out := []string{}
		seen := map[string]bool{}
		for i := len(ps) - 1; i >= 0; i-- {
			if d := dayOf(ps[i]); !seen[d] {
				seen[d] = true
				out = append(out, d)
			}
		}
		jsonOut(w, out)
	})
	mux.HandleFunc("/day", func(w http.ResponseWriter, r *http.Request) {
		jsonOut(w, map[string]any{"units": dayData(r.URL.Query().Get("d"))})
	})
	mux.HandleFunc("/agg", func(w http.ResponseWriter, r *http.Request) {
		u, n := aggData(r.URL.Query().Get("p"), r.URL.Query().Get("k"))
		if u == nil {
			u = map[string]map[string]any{}
		}
		jsonOut(w, map[string]any{"units": u, "n": n})
	})
	mux.HandleFunc("/ports", func(w http.ResponseWriter, r *http.Request) {
		ps := listPorts()
		if ps == nil {
			ps = []portInfo{}
		}
		jsonOut(w, ps)
	})
	mux.HandleFunc("/flash", func(w http.ResponseWriter, r *http.Request) {
		var q struct{ Port, Target, Pw string }
		if json.NewDecoder(r.Body).Decode(&q) != nil || q.Port == "" || q.Target != "tab5" /* CoreS3: from the Tab5 for now */ {
			http.Error(w, "bad request", 400)
			return
		}
		mu.Lock()
		if fl.Busy {
			mu.Unlock()
			http.Error(w, "busy", 409)
			return
		}
		fl = flashState{Busy: true, Step: "準備中"}
		mu.Unlock()
		go flashRun(q.Port, q.Target, q.Pw)
		jsonOut(w, map[string]bool{"ok": true})
	})
	mux.HandleFunc("/quit", func(w http.ResponseWriter, r *http.Request) {
		jsonOut(w, map[string]bool{"ok": true})
		go func() { time.Sleep(300 * time.Millisecond); close(quit) }()
	})
	srv := &http.Server{Handler: guard(mux)}
	go srv.Serve(ln)

	// automatic collection
	go func() {
		next := time.Now().Add(3 * time.Second)
		for {
			select {
			case <-quit:
				return
			case <-time.After(5 * time.Second):
			}
			mu.Lock()
			iv := cfg.Interval
			mu.Unlock()
			if iv > 0 && time.Now().After(next) {
				collect()
				next = time.Now().Add(time.Duration(iv) * time.Minute)
			} else if iv == 0 {
				next = time.Now()
			}
		}
	}()

	logf("起動しました")
	openBrowser("http://127.0.0.1:47321/")
	<-quit
	srv.Close()
}

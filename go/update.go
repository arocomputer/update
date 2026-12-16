// Package update reads .update and .release files, checks release
// signatures, and decides whether a release should be installed now.
//
// It is the Go implementation of the format in SPEC.md, held to the same
// conformance/ cases as the C core. Import it as github.com/arocomputer/update/go. Parsing and deciding do no I/O; Check and
// Download (fetch.go) add the downloading for programs that update themselves.
//
//	p, err := update.ParsePolicy(dotUpdate)
//	r, err := p.Open(dotRelease, dotReleaseSig)
//	action, after := p.Decide(r, installedVersion, time.Now())
package update

import (
	"bytes"
	"crypto/ed25519"
	"encoding/base64"
	"encoding/hex"
	"errors"
	"fmt"
	"strconv"
	"strings"
	"time"
)

// Format is the version of SPEC.md this package implements.
const Format = 3

// Limits shared with the C core.
const (
	MaxKeys    = 8
	MaxFiles   = 64
	MaxFile    = 65535 // largest .update or .release file, in bytes
	maxName    = 63
	maxLine    = 1023
	maxWait    = 3650 * 24 * time.Hour
	githubHost = "github.com/"
)

// Policy is a parsed .update file: how one program wants to be updated.
type Policy struct {
	Name    string              // "update NAME"
	Source  string              // https URL or absolute directory, ending in "/"
	Keys    []ed25519.PublicKey // any one may sign a release
	Wait    time.Duration       // how old a release must be first; 0 = no wait
	Window  *Window             // when installing may happen; nil = any time
	Every   time.Duration       // how often a long-running updater looks; default 1h
	Pin     string              // install only versions starting with these parts; "" = any
	Before  string              // shell command run before installing; failing means "not now"
	Restart string              // shell command to run after installing; "" = none
	// HealthCheck is the "check" directive: a shell command run after
	// restart; failing means roll back. (Policy.Check is the release lookup.)
	HealthCheck string
	Path        string // where the program lives; "" = find it on PATH
	// Request is a file the program writes to ask for its update now: a
	// long-running updater looks right away, ignoring the schedule; "" = none.
	Request string
}

// Window is a daily span of local wall-clock time, in minutes after
// midnight. End may be before Start, when the window wraps past midnight.
type Window struct{ Start, End int }

// Contains reports whether minute-of-day m falls in the window.
func (w Window) Contains(m int) bool {
	if w.Start < w.End {
		return m >= w.Start && m < w.End
	}
	return m >= w.Start || m < w.End
}

func (w Window) String() string {
	return fmt.Sprintf("%02d:%02d-%02d:%02d", w.Start/60, w.Start%60, w.End/60, w.End%60)
}

// Release is a parsed .release file: what one published release contains.
type Release struct {
	Name      string
	Version   string
	Published time.Time
	Files     []File
}

// File is one downloadable file in a release, for one platform.
type File struct {
	Platform string // "linux/amd64", "darwin/arm64", ...
	Name     string // a plain file name next to the .release file
	SHA256   [32]byte
}

// FileFor returns the release's file for platform, as in Platform().
func (r *Release) FileFor(platform string) (File, bool) {
	for _, f := range r.Files {
		if f.Platform == platform {
			return f, true
		}
	}
	return File{}, false
}

// Error is a problem in a .update or .release file. Line is 0 when the
// problem is something missing rather than one line.
type Error struct {
	Line int
	Msg  string
}

func (e *Error) Error() string {
	if e.Line > 0 {
		return fmt.Sprintf("line %d: %s", e.Line, e.Msg)
	}
	return e.Msg
}

var (
	// ErrSignature means a release isn't signed by any of the policy's keys.
	ErrSignature = errors.New("not signed by any key in the .update file")
	// ErrWrongName means a validly signed release is for another program.
	ErrWrongName = errors.New("a release of another program")
)

// walk calls fn once per directive of the shared go.mod-like syntax; inside
// a "key (" block each line stands for "key <line>".
func walk(text []byte, fn func(key, value string) error) error {
	block, blockLine := "", 0
	lines := bytes.Split(text, []byte("\n"))
	if len(lines) > 0 && len(lines[len(lines)-1]) == 0 {
		lines = lines[:len(lines)-1]
	}
	for i, raw := range lines {
		n := i + 1
		if len(raw) > maxLine {
			return &Error{n, "line is too long"}
		}
		if bytes.IndexByte(raw, 0) >= 0 {
			return &Error{n, "contains a NUL byte"}
		}
		s := trim(stripComment(string(raw)))
		if s == "" {
			continue
		}
		var key, value string
		if block != "" {
			if s == ")" {
				block = ""
				continue
			}
			key, value = block, s
		} else {
			key, value = split(s)
			if value == "(" {
				if len(key) > maxName {
					return &Error{n, fmt.Sprintf("%q is too long", key)}
				}
				block, blockLine = key, n
				continue
			}
			if key == ")" {
				return &Error{n, "\")\" without a block to close"}
			}
		}
		if err := fn(key, value); err != nil {
			return &Error{n, err.Error()}
		}
	}
	if block != "" {
		return &Error{blockLine, fmt.Sprintf("%q is never closed", block+" (")}
	}
	return nil
}

func isSpace(c byte) bool { return c == ' ' || c == '\t' }

// stripComment cuts a "//" that starts a word, so https:// survives.
func stripComment(s string) string {
	for i := 0; i+1 < len(s); i++ {
		if s[i] == '/' && s[i+1] == '/' && (i == 0 || isSpace(s[i-1])) {
			return s[:i]
		}
	}
	return s
}

func trim(s string) string {
	s = strings.TrimLeft(s, " \t")
	return strings.TrimRight(s, " \t\r")
}

func split(s string) (key, value string) {
	i := strings.IndexAny(s, " \t")
	if i < 0 {
		return s, ""
	}
	return s[:i], trim(s[i+1:])
}

// plainName: letters, digits, ".", "_", "-", "+"; never "." or "..".
func plainName(s string) bool {
	if s == "" || s == "." || s == ".." {
		return false
	}
	for i := 0; i < len(s); i++ {
		c := s[i]
		if !(c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9' || strings.IndexByte("._-+", c) >= 0) {
			return false
		}
	}
	return true
}

func parseDuration(s string) (time.Duration, bool) {
	if len(s) < 2 || s[0] < '0' || s[0] > '9' {
		return 0, false
	}
	units := map[byte]time.Duration{'s': time.Second, 'm': time.Minute, 'h': time.Hour, 'd': 24 * time.Hour}
	unit, ok := units[s[len(s)-1]]
	n, err := strconv.ParseInt(s[:len(s)-1], 10, 64)
	if !ok || err != nil || n > int64(maxWait/unit) {
		return 0, false
	}
	return time.Duration(n) * unit, true
}

func parseClock(s string) (int, bool) {
	if len(s) != 5 || s[2] != ':' || !digits(s[:2]) || !digits(s[3:]) {
		return 0, false
	}
	h, m := int(s[0]-'0')*10+int(s[1]-'0'), int(s[3]-'0')*10+int(s[4]-'0')
	return h*60 + m, h < 24 && m < 60
}

func digits(s string) bool {
	for i := 0; i < len(s); i++ {
		if s[i] < '0' || s[i] > '9' {
			return false
		}
	}
	return s != ""
}

// ParsePolicy parses a .update file.
func ParsePolicy(text []byte) (*Policy, error) {
	p := &Policy{Every: time.Hour}
	seen := map[string]bool{}
	once := func(what string) error {
		if seen[what] {
			return fmt.Errorf("%q is given twice", what)
		}
		seen[what] = true
		return nil
	}
	err := walk(text, func(key, v string) error {
		if !seen["update"] && key != "update" {
			return errors.New("a .update file starts with \"update NAME\"")
		}
		switch key {
		case "update":
			if err := once(key); err != nil {
				return err
			}
			if !plainName(v) || len(v) > maxName {
				return fmt.Errorf("%q isn't a program name", v)
			}
			p.Name = v
		case "source":
			if err := once(key); err != nil {
				return err
			}
			return p.setSource(v)
		case "key":
			if len(p.Keys) == MaxKeys {
				return fmt.Errorf("at most %d keys", MaxKeys)
			}
			k, ok := strings.CutPrefix(v, "ed25519:")
			b, err := base64.StdEncoding.DecodeString(k)
			if !ok || err != nil || len(b) != ed25519.PublicKeySize || strings.ContainsAny(k, "\r\n") {
				return errors.New("key must be ed25519:<base64 public key>")
			}
			p.Keys = append(p.Keys, ed25519.PublicKey(b))
		case "schedule":
			setting, arg := split(v)
			switch setting {
			case "wait":
				if err := once("schedule wait"); err != nil {
					return err
				}
				d, ok := parseDuration(arg)
				if !ok {
					return fmt.Errorf("wait %q isn't a duration like 30m, 24h or 2d", arg)
				}
				p.Wait = d
			case "window":
				if err := once("schedule window"); err != nil {
					return err
				}
				start, ok1 := parseClock(arg[:min(5, len(arg))])
				end, ok2 := 0, false
				if len(arg) == 11 && arg[5] == '-' {
					end, ok2 = parseClock(arg[6:])
				}
				if !ok1 || !ok2 || start == end {
					return fmt.Errorf("window %q isn't a range like 04:00-05:00", arg)
				}
				p.Window = &Window{start, end}
			case "every":
				if err := once("schedule every"); err != nil {
					return err
				}
				d, ok := parseDuration(arg)
				if !ok || d < time.Minute {
					return fmt.Errorf("every %q isn't a duration of at least 1m", arg)
				}
				p.Every = d
			default:
				return fmt.Errorf("unknown schedule setting %q (wait, window or every)", setting)
			}
		case "pin":
			if err := once(key); err != nil {
				return err
			}
			if !ValidVersion(v) || len(v) > 63 {
				return fmt.Errorf("pin %q isn't a version like 1 or 1.4", v)
			}
			p.Pin = v
		case "before", "restart", "check":
			if err := once(key); err != nil {
				return err
			}
			if v == "" {
				return fmt.Errorf("%s needs a value", key)
			}
			*map[string]*string{"before": &p.Before, "restart": &p.Restart, "check": &p.HealthCheck}[key] = v
		case "path":
			if err := once(key); err != nil {
				return err
			}
			if !strings.HasPrefix(v, "/") {
				return errors.New("path must be absolute")
			}
			p.Path = v
		case "request":
			if err := once(key); err != nil {
				return err
			}
			if !strings.HasPrefix(v, "/") {
				return errors.New("request must be absolute")
			}
			p.Request = v
		default:
			return fmt.Errorf("unknown directive %q (this file may need a newer update)", key)
		}
		return nil
	})
	switch {
	case err != nil:
		return nil, err
	case !seen["update"]:
		return nil, &Error{0, "missing \"update NAME\""}
	case !seen["source"]:
		return nil, &Error{0, "missing \"source\""}
	case len(p.Keys) == 0:
		return nil, &Error{0, "missing \"key\": releases must be signed"}
	}
	return p, nil
}

func (p *Policy) setSource(v string) error {
	if repo, ok := strings.CutPrefix(v, githubHost); ok {
		owner, name, ok := strings.Cut(repo, "/")
		if !ok || !plainName(owner) || !plainName(name) || strings.Contains(name, "/") || len(owner) > 255 {
			return fmt.Errorf("source %q isn't github.com/OWNER/REPO", v)
		}
		p.Source = "https://github.com/" + repo + "/releases/latest/download/"
		if len(p.Source) > maxLine {
			return errors.New("source is too long")
		}
		return nil
	}
	if !strings.HasPrefix(v, "https://") && !strings.HasPrefix(v, "/") {
		return errors.New("source must be github.com/OWNER/REPO, an https:// URL or an absolute directory")
	}
	if strings.ContainsAny(v, " \t") {
		return errors.New("source can't contain spaces")
	}
	if !strings.HasSuffix(v, "/") {
		v += "/"
	}
	if len(v) > maxLine {
		return errors.New("source is too long")
	}
	p.Source = v
	return nil
}

// ParseRelease parses a .release file without checking its signature.
// Programs that install releases want Policy.Open instead.
func ParseRelease(text []byte) (*Release, error) {
	r := &Release{}
	seen := map[string]bool{}
	err := walk(text, func(key, v string) error {
		if !seen["release"] && key != "release" {
			return errors.New("a .release file starts with \"release NAME VERSION\"")
		}
		switch key {
		case "release":
			if seen[key] {
				return errors.New("\"release\" is given twice")
			}
			seen[key] = true
			name, version := split(v)
			if !plainName(name) || len(name) > maxName {
				return fmt.Errorf("%q isn't a program name", name)
			}
			if !ValidVersion(version) || len(version) > 63 {
				return fmt.Errorf("%q isn't a version like 1.4.2", version)
			}
			r.Name, r.Version = name, version
		case "published":
			if seen[key] {
				return errors.New("\"published\" is given twice")
			}
			seen[key] = true
			t, ok := parseTime(v)
			if !ok {
				return fmt.Errorf("published %q isn't a time like 2026-12-01T10:00:00Z", v)
			}
			r.Published = t
		case "files":
			platform, rest := split(v)
			name, sum := split(rest)
			if len(r.Files) == MaxFiles {
				return fmt.Errorf("at most %d files", MaxFiles)
			}
			if !strings.Contains(platform, "/") || len(platform) > 31 {
				return fmt.Errorf("%q isn't a platform like linux/amd64", platform)
			}
			if !plainName(name) || len(name) > 255 {
				return fmt.Errorf("%q isn't a plain file name", name)
			}
			h, ok := strings.CutPrefix(sum, "sha256:")
			if !ok || len(h) != 64 {
				return errors.New("file hash must be sha256:<64 hex digits>")
			}
			if strings.ToLower(h) != h {
				return errors.New("file hash must be lowercase hex")
			}
			b, err := hex.DecodeString(h)
			if err != nil {
				return errors.New("file hash must be lowercase hex")
			}
			if _, dup := r.FileFor(platform); dup {
				return fmt.Errorf("%s is listed twice", platform)
			}
			f := File{Platform: platform, Name: name}
			copy(f.SHA256[:], b)
			r.Files = append(r.Files, f)
		default:
			return fmt.Errorf("unknown directive %q (this release may need a newer update)", key)
		}
		return nil
	})
	switch {
	case err != nil:
		return nil, err
	case !seen["release"]:
		return nil, &Error{0, "missing \"release NAME VERSION\""}
	case !seen["published"]:
		return nil, &Error{0, "missing \"published\""}
	case len(r.Files) == 0:
		return nil, &Error{0, "missing \"files\""}
	}
	return r, nil
}

func parseTime(s string) (time.Time, bool) {
	if len(s) != 20 || s[19] != 'Z' {
		return time.Time{}, false
	}
	for i := 0; i < 19; i++ {
		if strings.IndexByte("-T:", s[i]) < 0 && (s[i] < '0' || s[i] > '9') {
			return time.Time{}, false
		}
	}
	t, err := time.Parse("2006-01-02T15:04:05Z", s)
	return t, err == nil && t.Year() >= 1970
}

// Open checks that release (a .release file) is signed by one of the
// policy's keys, and only then parses it and checks it belongs to this
// program. sig is the .release.sig file. Errors are ErrSignature,
// ErrWrongName, or an *Error for a signed but malformed release.
func (p *Policy) Open(release, sig []byte) (*Release, error) {
	if !p.signed(release, sig) {
		return nil, ErrSignature
	}
	r, err := ParseRelease(release)
	if err != nil {
		return nil, err
	}
	if r.Name != p.Name {
		return nil, fmt.Errorf("%w: %s, not %s", ErrWrongName, r.Name, p.Name)
	}
	return r, nil
}

func (p *Policy) signed(msg, sig []byte) bool {
	s := strings.TrimSpace(string(sig))
	if len(s) >= 128 || strings.ContainsAny(s, " \t\r\n\v\f") {
		return false
	}
	b, err := base64.StdEncoding.DecodeString(s)
	if err != nil || len(b) != ed25519.SignatureSize {
		return false
	}
	for _, k := range p.Keys {
		if ed25519.Verify(k, msg, b) {
			return true
		}
	}
	return false
}

// Action is what to do with an opened release.
type Action int

const (
	Install       Action = iota // install it now
	Current                     // the installed version is the same or newer
	Wait                        // too new for the policy's wait
	OutsideWindow               // outside the policy's window
	Pinned                      // newer, but outside the policy's pin
)

func (a Action) String() string {
	return [...]string{"install", "current", "wait", "window", "pinned"}[a]
}

// Decide says what to do with r now. installed is the installed version, or
// "" when the program isn't installed (an unparseable version counts as "").
// The window is checked against now's wall clock in now's location. For
// Wait, the returned time is when the wait ends.
func (p *Policy) Decide(r *Release, installed string, now time.Time) (Action, time.Time) {
	if ValidVersion(installed) && CompareVersions(r.Version, installed) <= 0 {
		return Current, time.Time{}
	}
	if p.Pin != "" && !pinMatches(p.Pin, r.Version) {
		return Pinned, time.Time{}
	}
	if after := r.Published.Add(p.Wait); now.Before(after) {
		return Wait, after
	}
	if p.Window != nil && !p.Window.Contains(now.Hour()*60+now.Minute()) {
		return OutsideWindow, time.Time{}
	}
	return Install, time.Time{}
}

// pinMatches reports whether version starts with pin's parts: pin "1.4"
// takes 1.4 and 1.4.x. A missing part counts as 0, as in CompareVersions.
func pinMatches(pin, version string) bool {
	want := strings.Split(strings.TrimPrefix(pin, "v"), ".")
	got := strings.Split(strings.TrimPrefix(version, "v"), ".")
	for i, w := range want {
		g := "0"
		if i < len(got) {
			g = got[i]
		}
		m, _ := strconv.Atoi(w)
		n, _ := strconv.Atoi(g)
		if m != n {
			return false
		}
	}
	return true
}

// ValidVersion reports whether v is dotted numbers ("1.4.2"), optionally
// with a leading "v", each part at most nine digits.
func ValidVersion(v string) bool {
	v = strings.TrimPrefix(v, "v")
	if v == "" {
		return false
	}
	for _, part := range strings.Split(v, ".") {
		if !digits(part) || len(part) > 9 {
			return false
		}
	}
	return true
}

// CompareVersions compares two valid versions: <0, 0 or >0. Missing parts
// count as 0, so "1.4" equals "1.4.0". Invalid versions compare as equal.
func CompareVersions(a, b string) int {
	if !ValidVersion(a) || !ValidVersion(b) {
		return 0
	}
	x, y := strings.Split(strings.TrimPrefix(a, "v"), "."), strings.Split(strings.TrimPrefix(b, "v"), ".")
	for i := 0; i < max(len(x), len(y)); i++ {
		var m, n int
		if i < len(x) {
			m, _ = strconv.Atoi(x[i])
		}
		if i < len(y) {
			n, _ = strconv.Atoi(y[i])
		}
		if m != n {
			if m < n {
				return -1
			}
			return 1
		}
	}
	return 0
}

package update

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// TestConformance runs every case in ../conformance; see its README.md.
func TestConformance(t *testing.T) {
	for _, kind := range []string{"policy", "release"} {
		ext := map[string]string{"policy": ".update", "release": ".release"}[kind]
		files, _ := filepath.Glob(filepath.Join("..", "conformance", kind, "*"+ext))
		if len(files) == 0 {
			t.Fatalf("no %s cases", kind)
		}
		for _, file := range files {
			text := read(t, file)
			want := string(read(t, strings.TrimSuffix(file, ext)+".expect"))
			var got string
			if kind == "policy" {
				p, err := ParsePolicy(text)
				got = describe(err, func() string { return describePolicy(p) })
			} else {
				r, err := ParseRelease(text)
				got = describe(err, func() string { return describeRelease(r) })
			}
			if got != want {
				t.Errorf("%s:\n--- got\n%s--- want\n%s", file, got, want)
			}
		}
	}

	p := mustPolicy(t, "../conformance/open/mux.update")
	for _, c := range cases(t, "../conformance/open/cases") {
		base := filepath.Join("../conformance/open", c[0])
		_, err := p.Open(read(t, base+".release"), read(t, base+".release.sig"))
		got := "ok"
		var perr *Error
		switch {
		case errors.Is(err, ErrSignature):
			got = "signature"
		case errors.Is(err, ErrWrongName):
			got = "name"
		case errors.As(err, &perr):
			got = "invalid"
		case err != nil:
			got = err.Error()
		}
		if got != c[1] {
			t.Errorf("open/%s: got %s, want %s", c[0], got, c[1])
		}
	}

	r, err := ParseRelease(read(t, "../conformance/decide/mux.release"))
	if err != nil {
		t.Fatal(err)
	}
	for _, c := range cases(t, "../conformance/decide/cases") {
		p := mustPolicy(t, "../conformance/decide/"+c[0]+".update")
		utc, _ := time.Parse("2006-01-02T15:04:05Z", c[2])
		local, _ := time.Parse("15:04", c[3])
		// A zone whose wall clock reads c[3] at that instant.
		offset := (local.Hour()*60+local.Minute()-utc.Hour()*60-utc.Minute()+36*60)%(24*60) - 12*60
		now := utc.In(time.FixedZone("local", offset*60))
		installed := c[1]
		if installed == "-" {
			installed = ""
		}
		action, after := p.Decide(r, installed, now)
		got := action.String()
		if action == Wait {
			got += " " + after.UTC().Format("2006-01-02T15:04:05Z")
		}
		if want := strings.Join(c[4:], " "); got != want {
			t.Errorf("decide %v: got %s, want %s", c, got, want)
		}
	}
}

func describe(err error, ok func() string) string {
	if err == nil {
		return ok()
	}
	var perr *Error
	if errors.As(err, &perr) && perr.Line > 0 {
		return fmt.Sprintf("error line %d\n", perr.Line)
	}
	return "error\n"
}

func describePolicy(p *Policy) string {
	or := func(s string) string {
		if s == "" {
			return "-"
		}
		return s
	}
	window := "-"
	if p.Window != nil {
		window = p.Window.String()
	}
	return fmt.Sprintf("name %s\nsource %s\nkeys %d\nwait %d\nwindow %s\nevery %d\npin %s\nbefore %s\nrestart %s\ncheck %s\npath %s\nrequest %s\n",
		p.Name, p.Source, len(p.Keys), int64(p.Wait/time.Second), window, int64(p.Every/time.Second),
		or(p.Pin), or(p.Before), or(p.Restart), or(p.HealthCheck), or(p.Path), or(p.Request))
}

func describeRelease(r *Release) string {
	s := fmt.Sprintf("name %s\nversion %s\npublished %d\n", r.Name, r.Version, r.Published.Unix())
	for _, f := range r.Files {
		s += fmt.Sprintf("file %s %s %x\n", f.Platform, f.Name, f.SHA256)
	}
	return s
}

func read(t testing.TB, path string) []byte {
	t.Helper()
	b, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	return b
}

func mustPolicy(t *testing.T, path string) *Policy {
	t.Helper()
	p, err := ParsePolicy(read(t, path))
	if err != nil {
		t.Fatalf("%s: %v", path, err)
	}
	return p
}

// cases splits a cases file into the words of each non-comment line.
func cases(t *testing.T, path string) [][]string {
	var out [][]string
	for _, line := range strings.Split(string(read(t, path)), "\n") {
		if words := strings.Fields(stripComment(line)); len(words) > 0 {
			out = append(out, words)
		}
	}
	return out
}

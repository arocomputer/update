//go:build fuzz

package update

import (
	"errors"
	"fmt"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/arocomputer/update/go/internal/core"
)

// The fuzz tests give the C core and this package the same input and fail
// when they disagree, or when the C core breaks a memory rule. Run them with
// "make fuzz". Turn anything they find into a conformance/ case.

// seed adds every conformance file matching pattern to f.
func seed(f *testing.F, pattern string) {
	files, _ := filepath.Glob(filepath.Join("..", "conformance", pattern))
	if len(files) == 0 {
		f.Fatalf("no %s files", pattern)
	}
	for _, file := range files {
		f.Add(read(f, file))
	}
}

func FuzzPolicy(f *testing.F) {
	seed(f, "*/*.update")
	f.Fuzz(func(t *testing.T, text []byte) {
		p, err := ParsePolicy(text)
		if c, g := core.Policy(text), describe(err, func() string { return describePolicy(p) }); c != g {
			t.Errorf("the implementations disagree\n--- C\n%s--- Go (%v)\n%s", c, err, g)
		}
	})
}

func FuzzRelease(f *testing.F) {
	seed(f, "*/*.release")
	f.Fuzz(func(t *testing.T, text []byte) {
		r, err := ParseRelease(text)
		if c, g := core.Release(text), describe(err, func() string { return describeRelease(r) }); c != g {
			t.Errorf("the implementations disagree\n--- C\n%s--- Go (%v)\n%s", c, err, g)
		}
	})
}

// FuzzOpen varies the signature file too: it's the first thing read from a
// download, before anything is trusted.
func FuzzOpen(f *testing.F) {
	policy := read(f, "../conformance/open/mux.update")
	releases, _ := filepath.Glob("../conformance/open/*.release")
	for _, file := range releases {
		f.Add(read(f, file), string(read(f, file+".sig")))
	}
	f.Fuzz(func(t *testing.T, release []byte, sig string) {
		if strings.Contains(sig, "\x00") {
			t.Skip("the C core takes the signature as a C string")
		}
		p, err := ParsePolicy(policy)
		if err != nil {
			t.Fatal(err)
		}
		_, err = p.Open(release, []byte(sig))
		g := "invalid"
		switch {
		case err == nil:
			g = "ok"
		case errors.Is(err, ErrSignature):
			g = "signature"
		case errors.Is(err, ErrWrongName):
			g = "name"
		}
		if c := core.Open(policy, release, sig); c != g {
			t.Errorf("C says %s, Go says %s (%v)", c, g, err)
		}
	})
}

func FuzzDecide(f *testing.F) {
	const published = 1796119200 // 2026-12-01T10:00:00Z
	f.Add("1.4", "1.4.2", "1.4.1", uint16(0), uint16(0), uint16(0), int64(published))
	f.Add("v2", "1.4.2", "unknown", uint16(24), uint16(1380), uint16(300), int64(published+3600))
	f.Add("1.4.0", "v1.4", "1.4.0.0", uint16(1), uint16(240), uint16(300), int64(published+7200))
	f.Fuzz(func(t *testing.T, pin, version, installed string, wait, start, end uint16, now int64) {
		start, end = start%1440, end%1440
		if strings.Contains(installed, "\x00") || now < 0 || now > 1<<40 {
			t.Skip("outside what a host can pass")
		}
		policy := fmt.Sprintf("update mux\nsource /srv/\nkey ed25519:%s=\nschedule wait %dh\n", strings.Repeat("A", 43), wait)
		if pin != "" {
			policy += "pin " + pin + "\n"
		}
		if start != end {
			policy += fmt.Sprintf("schedule window %s\n", Window{int(start), int(end)})
		}
		release := fmt.Sprintf("release mux %s\npublished 2026-12-01T10:00:00Z\nfiles linux/amd64 mux sha256:%s\n", version, strings.Repeat("0", 64))
		p, err := ParsePolicy([]byte(policy))
		if err != nil {
			t.Skip("not a policy")
		}
		r, err := ParseRelease([]byte(release))
		if err != nil {
			t.Skip("not a release")
		}
		at := time.Unix(now, 0).UTC()
		action, after := p.Decide(r, installed, at)
		g := fmt.Sprint(int(action), " ", 0)
		if action == Wait {
			g = fmt.Sprint(int(action), " ", after.Unix())
		}
		a, until := core.Decide([]byte(policy), []byte(release), installed, now, at.Hour()*60+at.Minute())
		if c := fmt.Sprint(a, " ", until); c != g {
			t.Errorf("pin %q, version %q, installed %q, now %s: C says %s, Go says %s", pin, version, installed, at, c, g)
		}
	})
}

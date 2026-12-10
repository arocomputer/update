package update

import (
	"context"
	"crypto/ed25519"
	"crypto/sha256"
	"encoding/base64"
	"fmt"
	"os"
	"path/filepath"
	"testing"
	"time"
)

// Check and Download against a local directory source: a signed release
// installs, and a file that doesn't match its signed hash never reaches dest.
func TestCheckAndDownload(t *testing.T) {
	dir := t.TempDir()
	pub, priv, _ := ed25519.GenerateKey(nil)
	program := []byte("new program")
	sum := sha256.Sum256(program)
	release := fmt.Sprintf("release demo 2.0.0\npublished 2026-01-01T00:00:00Z\nfiles %s demo sha256:%x\n", Platform(), sum)
	write(t, filepath.Join(dir, "demo.release"), release)
	write(t, filepath.Join(dir, "demo.release.sig"), base64.StdEncoding.EncodeToString(ed25519.Sign(priv, []byte(release))))
	write(t, filepath.Join(dir, "demo"), string(program))

	p, err := ParsePolicy([]byte(fmt.Sprintf("update demo\nsource %s\nkey ed25519:%s\n", dir, base64.StdEncoding.EncodeToString(pub))))
	if err != nil {
		t.Fatal(err)
	}
	r, action, _, err := p.Check(context.Background(), nil, "1.0.0", time.Now())
	if err != nil || action != Install {
		t.Fatalf("Check: %v, %v", action, err)
	}
	f, ok := r.FileFor(Platform())
	if !ok {
		t.Fatal("no file for this platform")
	}
	dest := filepath.Join(t.TempDir(), "demo")
	if err := p.Download(context.Background(), nil, f, dest); err != nil {
		t.Fatal(err)
	}
	if got, _ := os.ReadFile(dest); string(got) != string(program) {
		t.Fatalf("dest holds %q", got)
	}

	write(t, filepath.Join(dir, "demo"), "swapped program")
	other := filepath.Join(t.TempDir(), "demo")
	if err := p.Download(context.Background(), nil, f, other); err == nil {
		t.Fatal("downloaded a file that doesn't match its hash")
	}
	if _, err := os.Stat(other); !os.IsNotExist(err) {
		t.Fatal("unverified bytes reached dest")
	}
}

func write(t *testing.T, path, s string) {
	t.Helper()
	if err := os.WriteFile(path, []byte(s), 0o644); err != nil {
		t.Fatal(err)
	}
}

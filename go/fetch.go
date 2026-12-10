package update

import (
	"context"
	"crypto/sha256"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"time"
)

// Platform is this program's platform as release files name it, like
// "linux/amd64" or "darwin/arm64".
func Platform() string { return runtime.GOOS + "/" + runtime.GOARCH }

// Check fetches the policy's newest release and its signature, opens it,
// and decides what to do given the installed version (see Decide). Use
// http.DefaultClient unless you need your own.
func (p *Policy) Check(ctx context.Context, client *http.Client, installed string, now time.Time) (*Release, Action, time.Time, error) {
	release, err := p.get(ctx, client, p.Name+".release", MaxFile)
	if err != nil {
		return nil, 0, time.Time{}, err
	}
	sig, err := p.get(ctx, client, p.Name+".release.sig", 1024)
	if err != nil {
		return nil, 0, time.Time{}, err
	}
	r, err := p.Open(release, sig)
	if err != nil {
		return nil, 0, time.Time{}, fmt.Errorf("%s.release: %w", p.Name, err)
	}
	action, after := p.Decide(r, installed, now)
	return r, action, after, nil
}

// Download fetches f and writes it to dest only if its SHA-256 matches the
// signed release: dest never holds unverified bytes.
func (p *Policy) Download(ctx context.Context, client *http.Client, f File, dest string) error {
	body, err := p.open(ctx, client, f.Name)
	if err != nil {
		return err
	}
	defer body.Close()
	tmp, err := os.CreateTemp(filepath.Dir(dest), ".update-*")
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	h := sha256.New()
	if _, err := io.Copy(io.MultiWriter(tmp, h), body); err != nil {
		tmp.Close()
		return err
	}
	if err := tmp.Close(); err != nil {
		return err
	}
	if [32]byte(h.Sum(nil)) != f.SHA256 {
		return fmt.Errorf("%s doesn't match its signed hash", f.Name)
	}
	return os.Rename(tmp.Name(), dest)
}

func (p *Policy) get(ctx context.Context, client *http.Client, name string, limit int64) ([]byte, error) {
	body, err := p.open(ctx, client, name)
	if err != nil {
		return nil, err
	}
	defer body.Close()
	b, err := io.ReadAll(io.LimitReader(body, limit+1))
	if err == nil && int64(len(b)) > limit {
		err = fmt.Errorf("%s is larger than %d bytes", name, limit)
	}
	return b, err
}

// open reads name from the source: a local directory or an https URL.
func (p *Policy) open(ctx context.Context, client *http.Client, name string) (io.ReadCloser, error) {
	if strings.HasPrefix(p.Source, "/") {
		return os.Open(p.Source + name)
	}
	if !strings.HasPrefix(p.Source, "https://") {
		return nil, errors.New("source must be https")
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, p.Source+name, nil)
	if err != nil {
		return nil, err
	}
	if client == nil {
		client = http.DefaultClient
	}
	c := *client
	next := c.CheckRedirect
	c.CheckRedirect = func(req *http.Request, via []*http.Request) error {
		if req.URL.Scheme != "https" {
			return errors.New("redirected away from https")
		}
		if next != nil {
			return next(req, via)
		}
		if len(via) >= 10 {
			return errors.New("too many redirects")
		}
		return nil
	}
	resp, err := c.Do(req)
	if err != nil {
		return nil, err
	}
	if resp.StatusCode != http.StatusOK {
		resp.Body.Close()
		return nil, fmt.Errorf("%s: %s", p.Source+name, resp.Status)
	}
	return resp.Body, nil
}

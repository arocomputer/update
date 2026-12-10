# update

Give your program a `<program>.update` file, and `update` keeps it current: it finds the
newest **signed** release, waits until your schedule allows, installs it and restarts it.

```
update mux

source github.com/fschrhunt/mux
key    ed25519:Rk9PYmFyQmF6UXV4UXV1eENvcmdlR3JhdWx0R2FycGx5MDA=

schedule (
    wait   24h
    window 04:00-05:00
)

restart systemctl restart mux
```

That file is the whole setup. It says where releases come from, who signs them, how long a
release must be out before it's trusted, when a restart is welcome, and how to restart.
[SPEC.md](SPEC.md) defines the format.

## Install

```sh
curl -fsSL https://github.com/arocomputer/update/releases/latest/download/install.sh | sh
```

This installs one static binary (Linux and macOS, amd64 and arm64) and nothing else.
`update self` updates it later.

## Use

```sh
update mux.update          # install a newer release, if the schedule allows
update /etc/update         # every .update file in a directory
update --now mux.update    # ignore the schedule
update self                # update update
update check mux.update    # report mistakes, with line numbers
```

Run it from cron or a systemd timer. When the schedule says not yet, it says when and
exits 0; the next run installs it.

## Keys: only publishers have one

A release is signed so that `update` can tell it really came from the program's
publisher. Without that, anyone who broke into a GitHub account or a download server
could push their own code to every machine that updates automatically.

- **People who use a program never handle a key.** Its `.update` file has a `key` line:
  a *public* key, safe to share, that `update` checks signatures against.
- **The publisher has one secret**, made once with `update keygen`, kept as a CI secret and
  in a password manager. It signs every release.

## Publish releases for update

Make a key once:

```sh
update keygen              # writes update.key and prints the "key" line for your .update file
```

Store `update.key` as a secret named `UPDATE_KEY`. Then sign each release in GitHub Actions:

```yaml
- uses: arocomputer/update@v0.2.0
  with:
    key: ${{ secrets.UPDATE_KEY }}
    files: dist/*.tar.gz       # names like app_1.4.2_linux_amd64.tar.gz
- run: gh release upload "$GITHUB_REF_NAME" app.release app.release.sig
```

Or anywhere else, with the CLI:

```sh
update release update.key app 1.4.2 dist/*.tar.gz
```

Either way you get `app.release` and `app.release.sig`; publish them next to the archives.
An archive holds the program, named like the `.update` file says, at its top. Platforms
come from file names (`linux_amd64`, `darwin_arm64`, ...), or write `linux/amd64=FILE`.

## Embed it

The core reads the files, checks signatures and decides; it does no I/O, so it fits inside
any program that updates itself.

**Go**:

```go
import update "github.com/arocomputer/update/go"

p, _ := update.ParsePolicy(dotUpdate)
r, action, after, err := p.Check(ctx, nil, currentVersion, time.Now())
if err == nil && action == update.Install {
	f, _ := r.FileFor(update.Platform())
	err = p.Download(ctx, nil, f, "/tmp/app.tar.gz") // only ever holds verified bytes
}
```

**C** (also C++, Zig, Swift, ...): copy `c/lib/` and `c/vendor/`, or link `libupdate.a`
from `make`, and include `c/lib/update.h`. It never allocates.

Another language: implement [SPEC.md](SPEC.md) and pass every case in
[conformance/](conformance/). That suite is what keeps implementations in agreement.

## Guarantees

- Every release is signed with ed25519. A `.update` file without a `key` is rejected.
- The signature is checked before any downloaded text is parsed.
- Each file's SHA-256 is in the signed release, so a swapped archive is refused.
- An older release is never installed, even when it's signed.
- The program is replaced with one atomic rename, never left half-written.

The installer is the exception: it has no `update` yet to check signatures with, so it
trusts HTTPS and checks the archive against `update.release`. Every update after that is
verified.

## Develop

```sh
make                         # ./update and libupdate.a
make test                    # C unit, conformance and end-to-end tests under ASan and UBSan, then Go
make release VERSION=0.2.0   # after adding "## v0.2.0" notes to CHANGELOG.md
```

`make release` checks that main is clean, pushed and green, then pushes the tag. The
Release workflow builds static archives, signs them, installs the signed release with
`update` itself to prove it, and publishes.

Layout: `c/` the C core (`lib/`), the command (`cli/`), its tests and ed25519 from
[Monocypher](https://monocypher.org) 4.0.2 (`vendor/`, BSD-2-Clause or CC0); `go/` the Go
package; `conformance/` the cases both must pass; `.github/` CI, releases and `install.sh`.

MIT licensed.

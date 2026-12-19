# update

Give your program a `<program>.update` file, and `update` keeps it current: it finds the
newest **signed** release, waits until your schedule allows, installs it, restarts it,
checks it's healthy, and puts the old version back if it isn't.

```
update mux

source github.com/fschrhunt/mux
key    ed25519:Rk9PYmFyQmF6UXV4UXV1eENvcmdlR3JhdWx0R2FycGx5MDA=

schedule (
    wait   24h
    window 04:00-05:00
)

restart systemctl restart mux
check   curl -fsS --retry 10 --retry-connrefused http://localhost:8080/health
```

That file is the whole setup. It says where releases come from, who signs them, how long a
release must be out before it's trusted, when a restart is welcome, how to restart, and how
to tell the new version works.
[SPEC.md](SPEC.md) defines the format.

## Install

```sh
curl -fsSL https://github.com/arocomputer/update/releases/latest/download/install.sh | sh
```

This installs one static binary (Linux and macOS, amd64 and arm64) and nothing else.
`update self` updates it later.

## Run it as a service

```sh
sudo update service install     # starts "update watch /etc/update" at boot
sudo cp mux.update /etc/update/ # that's it: mux is looked after from now on
```

`update watch` is one small long-running process, not a timer. It looks at every
`.update` file in the directory once an hour (`schedule every` changes that), at the exact
moment a release's wait ends or its window opens, and right away when a file is added or
edited. A released `update` keeps itself current too.

`update service install` writes a systemd unit on Linux or a launchd job on macOS, for the
whole machine as root (`/etc/update`) or for you otherwise (`~/.config/update`).
`update service` prints the file without installing it, and `update service uninstall`
removes it. On anything else, start `update watch DIR` with your init system.

## Use it by hand

```sh
update mux.update            # install a newer release, if the schedule allows
update /etc/update           # every .update file in a directory
update --now mux.update      # ignore the schedule
update status /etc/update    # what would happen, without doing it
update rollback mux.update   # put back the version before the last update
update self                  # update update
update check mux.update      # report mistakes, with line numbers
```

## Make it yours

Everything `update` does is in plain files you can read and edit, and every step can run
your own command:

```
update mux
source github.com/fschrhunt/mux
key    ed25519:Rk9PYmFyQmF6UXV4UXV1eENvcmdlR3JhdWx0R2FycGx5MDA=

schedule (
    every  15m            // how often update watch looks (default 1h)
    wait   24h            // let others find a bad release first
    window 04:00-05:00    // restarts only at night
)
pin 1.4                   // stay on 1.4.x until you change this

before  /usr/local/bin/mux-idle       // exit non-zero to say "not now"
restart systemctl restart mux
check   curl -fsS --retry 10 --retry-connrefused http://localhost:8080/health
path    /usr/local/bin/mux
request /var/lib/mux/update-now       // mux writes this to ask for its update now
```

- **`before`** runs before anything changes. Fail it to put the update off: nobody's
  watching, the backup finished, the disk has room. `update` tries again later.
- **`check`** runs after `restart`. If it (or `restart`) fails, `update` puts the old
  binary back, runs `restart` again, and won't retry that release.
- Commands run with `sh -c` and get `UPDATE_NAME`, `UPDATE_PATH`, `UPDATE_VERSION` (being
  installed) and `UPDATE_PREVIOUS` (being replaced) in their environment, so one script
  can serve every program: post to a chat, snapshot a database, drain a load balancer.
- **`request`** lets the program ask for its own update, say from an "Update now" button,
  without any privilege: it writes the file (one only its own user can write), and
  `update watch` looks within a minute, skipping the schedule as `--now` does. The
  signature, `pin`, `before` and `check` still decide, and the file is never read, so the
  most a program can do is bring forward an install you already allow. If `before` says
  not now, `update` tries again every five minutes until it doesn't.
- The previous binary stays next to the program as `PATH.previous`; `update rollback`
  swaps it back.
- `kill -HUP` (`systemctl reload update`) makes `update watch` look at everything now.
- The service file is yours to edit too: add hardening, change the user, set a proxy.

As root, `update` only runs `.update` files owned and writable by root alone, since
their commands run as root.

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
- uses: arocomputer/update@v0.3.0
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
- A release that fails `restart` or `check` is rolled back and not tried again.

The installer is the exception: it has no `update` yet to check signatures with, so it
trusts HTTPS and checks the archive against `update.release`. Every update after that is
verified.

## Develop

```sh
make                         # ./update and libupdate.a
make test                    # C unit, conformance and end-to-end tests under ASan and UBSan, then Go
make fuzz FUZZTIME=5m        # the C core and Go package on the same random input (Linux, GCC)
make release VERSION=0.5.0   # write the notes, then release
bunx husky@9.1.7             # once per clone: the pre-commit hook
```

`make release` checks that main is clean, pushed and green, runs `make test`, and opens the
notes in your editor, drafted from the pull requests since the last release. The Release
workflow adds them to `CHANGELOG.md` in a release commit, tags it, and opens a pull request
bringing the notes to main; merge it once the release is out. Then it builds static archives,
signs them, installs the signed release with `update` itself to prove it, and publishes. The
tag is pushed as thearobot, Aro's machine account, with `BOT_TOKEN`: its fine-grained token,
with Contents and Pull requests read and write on this repository, kept in the `Automations`
environment, which only `main` can use (`gh secret set BOT_TOKEN --env Automations`). The
signing key stays in the `Release` environment, which only `v*` tags can use and which waits for the
owner's approval before publishing. `make token` checks the token without
changing anything, and each release does too.

Layout: `c/` the C core (`lib/`), the command (`cli/`), its tests and ed25519 from
[Monocypher](https://monocypher.org) 4.0.2 (`vendor/`, BSD-2-Clause or CC0); `go/` the Go
package; `conformance/` the cases both must pass; `.github/` CI, releases and `install.sh`.

MIT licensed.

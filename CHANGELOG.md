# Changelog

Newest first. Changes land under `## Unreleased` until the release's pull request names the
version; that section becomes the GitHub release's notes.

## Unreleased

## v0.5.0 - 2026-12-18

- fix: sign update's releases with a new key
- ci: release as thearobot with BOT_TOKEN, now that RELEASE_TOKEN is gone (#13)
- ci: group every dependency update in one pull request (#12)
- ci: pin Aro's actions to v1.1.0 (#11)
- ci: capitalize the environment's name (#10)
- ci: label issues and pull requests with Aro's shared set (#9)
- ci: lint workflows, scan for secrets, and report failures on main (#8)
- ci: describe Dependabot's pull requests by what they update (#7)
- Check RELEASE_TOKEN with make token, and before every release tags
- Release from reviewed notes, the way Mux does
- Releases are now signed with a new key. Installs of v0.4.0 or earlier can't verify them; reinstall once with install.sh.

## v0.4.0

- Format version 3: `request /ABSOLUTE/PATH` lets a program ask for its own update now, say
  from an "Update now" button, without a privilege of its own. When it writes the file,
  `update watch` looks within a minute, skipping `schedule wait` and `schedule window` as
  `--now` does; the signature, `pin`, `before`, `check` and rollback still decide. If `before`
  puts it off, watch tries again every five minutes. The file is never read. Older updaters
  reject a file that uses it.

## v0.3.0

- `update watch [DIR]` keeps programs current as one long-running process, no timer:
  it looks every hour (`schedule every`), exactly when a wait ends or a window opens,
  when a `.update` file changes, and on SIGHUP. A released `update` keeps itself current.
- `update service [install|uninstall]` runs `update watch` at boot with systemd or launchd,
  for the machine (`/etc/update`) or one user (`~/.config/update`).
- Format version 2: `before` (fail it to put an update off), `check` (fail it to roll
  back), `pin` (stay on a version line) and `schedule every`.
- A failed `restart` or `check` puts the previous binary back; `update rollback` does it by
  hand. The previous binary is kept as `PATH.previous`.
- `update status` says what would happen without doing it.
- Commands get `UPDATE_NAME`, `UPDATE_PATH`, `UPDATE_VERSION` and `UPDATE_PREVIOUS`.
- As root, `update` refuses `.update` files that anyone but root can write.
- Go: `Policy` gains `Every`, `Pin`, `Before` and `HealthCheck`; `Decide` can return `Pinned`.

## v0.2.0

- `update self` updates update. Its `.update` file is built in, so the installer installs
  the binary and nothing else; `~/.config/update` and `update.update` are gone.
- The repository is split by language: `c/` and `go/`, with `conformance/` shared.
  The Go package moved to `github.com/arocomputer/update/go`.

## v0.1.0

The first release.

- The `.update` format, version 1: where releases come from, the keys that sign them, a
  `schedule` with `wait` and `window`, `restart`, and `path`.
- The signed `.release` format that publishers write with `update release`.
- The `update` command for Linux and macOS: install newer signed releases from GitHub, any
  HTTPS host or a local directory, for one `.update` file or a directory of them.
- The C core (`lib/`) and a Go package, both held to the shared `conformance/` cases.
- A GitHub Action that signs releases: `uses: arocomputer/update@v0.1.0`.

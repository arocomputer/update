# Changelog

Each release's notes live under its tag. "make release" refuses a version without them.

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

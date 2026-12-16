# The .update format, version 3

A `<program>.update` file says where a program's releases come from, who signs them,
and when it's fine to install one. A `<program>.release` file, signed by the publisher,
says what a release contains. Both use the same small syntax.

## Syntax

Modeled on `go.mod`:

- One directive per line: a keyword, whitespace, then the rest of the line as its value.
- `//` starts a comment when it begins a word (so `https://` is untouched).
- Blank lines and indentation don't matter.
- A block groups directives that share a keyword. Each line inside `keyword (` … `)`
  means `keyword <line>`, so these are the same:

  ```
  schedule (
      wait 24h
  )

  schedule wait 24h
  ```

- Files are UTF-8 text of at most 64 KiB, with lines of at most 1023 bytes.
- An unknown keyword is an error, never ignored, so a typo or a newer file is caught
  rather than misread. New versions of the format add keywords; old readers reject them.

## `<program>.update`

```
update mux

source github.com/fschrhunt/mux
key    ed25519:54WbSAUZuobIRMN4G5uIytTNbN/jfXL3k51mok4C0Fk=

schedule (
    wait   24h
    window 04:00-05:00
)

restart systemctl restart mux
check   curl -fsS --retry 10 --retry-connrefused http://localhost:8080/health
```

| Directive | Required | Meaning |
|---|---|---|
| `update NAME` | yes, first | The program's name: letters, digits, `.`, `_`, `-`, `+`. |
| `source WHERE` | yes | `github.com/OWNER/REPO` (its latest GitHub release), an `https://` URL, or an absolute local directory. Plain `http` is not allowed. |
| `key ed25519:BASE64` | yes, up to 8 | A publisher's public key. A release signed by any listed key is trusted; list two while rotating keys. |
| `schedule wait DURATION` | no | Don't install a release until it is this old: `90s`, `30m`, `24h`, `2d`, at most ten years. Measured from the release's signed `published` time. |
| `schedule window HH:MM-HH:MM` | no | Only install during this local-time window. It may wrap past midnight (`23:00-05:00`). |
| `schedule every DURATION` | no | How often a long-running updater looks for a release; at least `1m`, default `1h`. |
| `pin VERSION` | no | Only install versions that start with these parts: `pin 1.4` takes `1.4.7`, not `1.5.0`. |
| `before COMMAND` | no | A shell command run before installing. If it fails, don't install now; try again later. |
| `restart COMMAND` | no | A shell command run after installing. |
| `check COMMAND` | no | A shell command run after `restart`. If it fails, roll back. |
| `path /ABSOLUTE/PATH` | no | Where the program lives. Default: `NAME` found on `PATH`. |
| `request /ABSOLUTE/PATH` | no | A file the program may write to ask for its update now (see below). Usually one only the program's own user can write. |

Each directive except `key` may appear once.

## `<program>.release` and `<program>.release.sig`

Published at `source`, next to the files they list. `update release` writes both.

```
release mux 1.4.2
published 2026-12-01T10:00:00Z

files (
    linux/amd64    mux_1.4.2_linux_amd64.tar.gz  sha256:9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08
    darwin/arm64   mux_1.4.2_darwin_arm64.tar.gz sha256:60303ae22b998861bce3b28f33eec1be758a213c86c93c076dbe9f558c11c752
)
```

| Directive | Meaning |
|---|---|
| `release NAME VERSION` | First line. `NAME` must equal the `.update` file's name. `VERSION` is dotted numbers, optionally with a leading `v`. |
| `published TIME` | UTC, exactly `YYYY-MM-DDTHH:MM:SSZ`. |
| `files PLATFORM FILE sha256:HEX` | One per platform (`os/arch`, as in `linux/amd64`, `darwin/arm64`). `FILE` is a plain name next to the release file. |

`<program>.release.sig` holds one line: the base64 ed25519 signature of the exact bytes of
`<program>.release`.

A `FILE` ending in `.tar.gz` or `.tgz` must contain the program, named `NAME`, at its
top level. Any other file is the program itself.

## What an updater does

1. Read `<program>.update`. Stop on any error.
2. Download `NAME.release` and `NAME.release.sig` from `source`.
3. **Check the signature against the listed keys before reading anything in the release.**
   Stop if no key matches.
4. Stop unless the release's name matches and its version is **newer** than the installed
   one, which the CLI reads from `PROGRAM --version` (the first dotted number it prints).
   Older signed releases are never installed (no rollbacks).
5. Stop if the version is outside `pin`.
6. Wait, without installing, while the release is younger than `schedule wait` or the time
   is outside `schedule window`. The next look tries again.
7. Run `before`; if it fails, don't install now.
8. Download this platform's file and stop unless its SHA-256 matches.
9. Keep the installed program, replace it in one atomic rename, then run `restart` and
   `check`. If either fails, put the kept program back, run `restart` again, and don't
   install that release again.

A long-running updater watches `request`, at least once a minute. When the file's
modification time is newer than the last request it acted on (or than its own start, at
first), it looks at the program right away, and for that look ignores `schedule wait` and
`schedule window`, as `update --now` does. Everything else holds: the signature, `pin`,
`before`, `check` and rollback, and a version that failed its restart or check is not
tried again. If `before` puts the update off, the request stands and the updater looks
again five minutes later; any other outcome ends it. The file is never read, so writing it
can only bring forward an install the policy already allows.

Commands run with `/bin/sh -c`, with `UPDATE_NAME`, `UPDATE_PATH`, `UPDATE_VERSION` (the
version being installed) and `UPDATE_PREVIOUS` (the version being replaced, or empty) in
their environment. During a rollback, `UPDATE_VERSION` is the version being put back.

## Conformance

`conformance/` holds files with expected results for parsing, opening and deciding. An
implementation of this spec passes all of them.

## Versioning this format

This is version 3. It adds `request` to version 2, which added `schedule every`, `pin`,
`before` and `check` to version 1, which had the rest. A later version keeps every keyword meaning the same thing and only adds new
ones, so an older reader rejects a newer file rather than misreading it.

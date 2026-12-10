# The .update format, version 1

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
```

| Directive | Required | Meaning |
|---|---|---|
| `update NAME` | yes, first | The program's name: letters, digits, `.`, `_`, `-`, `+`. |
| `source WHERE` | yes | `github.com/OWNER/REPO` (its latest GitHub release), an `https://` URL, or an absolute local directory. Plain `http` is not allowed. |
| `key ed25519:BASE64` | yes, up to 8 | A publisher's public key. A release signed by any listed key is trusted; list two while rotating keys. |
| `schedule wait DURATION` | no | Don't install a release until it is this old: `90s`, `30m`, `24h`, `2d`, at most ten years. Measured from the release's signed `published` time. |
| `schedule window HH:MM-HH:MM` | no | Only install during this local-time window. It may wrap past midnight (`23:00-05:00`). |
| `restart COMMAND` | no | A shell command run after installing. |
| `path /ABSOLUTE/PATH` | no | Where the program lives. Default: `NAME` found on `PATH`. |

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
5. Wait, without installing, while the release is younger than `schedule wait` or the time
   is outside `schedule window`. The next run tries again.
6. Download this platform's file and stop unless its SHA-256 matches.
7. Replace the program in one atomic rename, then run `restart`.

## Conformance

`conformance/` holds files with expected results for parsing, opening and deciding. An
implementation of this spec passes all of them.

## Versioning this format

This is version 1. A later version keeps every version-1 keyword meaning the same thing
and only adds new ones, so a version-1 reader rejects a newer file rather than misreading it.

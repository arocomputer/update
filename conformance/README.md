# Conformance

Plain files that pin down how any implementation of `update` must behave. The C core
(`c/tests/conformance.c`) and the Go package (`go/conformance_test.go`) both run every case
here; a new implementation should too. When behavior changes, the cases change first.

All files use the format's own syntax: whitespace-separated words, `//` comments, blank
lines ignored.

## `policy/` and `release/`

Each `NAME.update` (or `NAME.release`) has a `NAME.expect`. A file that must be rejected
expects `error line N` (the line at fault) or `error` (something is missing). Messages
are up to each implementation; line numbers are not.

A file that must parse expects its fields, one per line, in this order:

```
name mux                                  name tool
source https://example.com/mux/           version 1.4.2
keys 1                                    published 1796119200      (Unix seconds)
wait 86400            (seconds)           file PLATFORM NAME SHA256-HEX   (one per file, in order)
window 23:00-05:00    (or -)
every 3600            (seconds)
pin 1.4               (or -)
before COMMAND        (or -)
restart COMMAND       (or -)
check COMMAND         (or -)
path /usr/local/bin/mux   (or -)
request /var/lib/mux/update-now   (or -)
```

## `open/`

Each line of `cases` names a release `NAME`: open `NAME.release` with the signature in
`NAME.release.sig` under the policy `mux.update`, and expect `ok`, `signature` (not
signed by a listed key), `invalid` (signed but malformed) or `name` (a release of
another program).

The cases are signed with a **test key that must never be trusted for anything**: its
32-byte ed25519 seed is the bytes 0x00 through 0x1f.

## `decide/`

Each line of `cases` gives a policy (`POLICY.update`), the installed version, the time
in UTC, the local wall-clock time then, and the expected action for `mux.release`:
`install`, `current`, `window`, `pinned`, or `wait UNTIL` with the time the wait ends.
An installed version that isn't a version (`unknown`) counts as not installed.

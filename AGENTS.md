# Working on update

- `SPEC.md` is the contract. Change behavior by changing it and `conformance/` first, then
  every implementation (`c/lib/` in C, `go/` in Go) until all of them pass.
- The C core never allocates and does no I/O; keep it that way. I/O belongs in `c/cli/`.
- Unknown directives are errors in every implementation. Never make a reader lenient.
- Run `make test` (C under sanitizers, then Go) before pushing.
- Don't hand-edit `c/vendor/`.
- Releases: add a `## vX.Y.Z` section to `CHANGELOG.md`, then `make release VERSION=X.Y.Z`.

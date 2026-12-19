# Working on update

- `SPEC.md` is the contract. Change behavior by changing it and `conformance/` first, then
  every implementation (`c/lib/` in C, `go/` in Go) until all of them pass.
- The C core never allocates and does no I/O; keep it that way. I/O belongs in `c/cli/`.
- Unknown directives are errors in every implementation. Never make a reader lenient.
- Run `make test` (C under sanitizers, then Go) before pushing, and `make fuzz` after changing
  a parser. It fails when C and Go disagree; turn what it finds into a `conformance/` case.
- Don't hand-edit `c/vendor/`.
- Releases: `make release VERSION=X.Y.Z` asks for the notes; the Release workflow writes them
  to `CHANGELOG.md`. Never edit `CHANGELOG.md` by hand.
- Main's ruleset is `.github/rulesets/main.json`: pull requests, the CI checks, and merge commits
  allowed because a release merges its tagged commit. Change it on GitHub too, then run
  `sh .github/rulesets/check.sh`.

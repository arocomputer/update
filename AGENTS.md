# Working on update

- `SPEC.md` is the contract. Change behavior by changing it and `conformance/` first, then
  every implementation (`c/lib/` in C, `go/` in Go) until all of them pass.
- The C core never allocates and does no I/O; keep it that way. I/O belongs in `c/cli/`.
- Unknown directives are errors in every implementation. Never make a reader lenient.
- Run `make test` (C under sanitizers, then Go) before pushing, and `make fuzz` after changing
  a parser. It fails when C and Go disagree; turn what it finds into a `conformance/` case.
- Don't hand-edit `c/vendor/`.
- A change people will notice gets a line under `## Unreleased` in `CHANGELOG.md`.
- Releases: the release workflow opens a pull request for a version, and merging it is the
  release. Never choose a version, run that workflow or merge its pull request without the
  owner's go-ahead.
- Main's ruleset is `.github/rulesets/main.json`: pull requests and the CI checks. Change it on GitHub too, then run
  `sh .github/rulesets/check.sh`.

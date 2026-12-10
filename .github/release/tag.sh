#!/bin/sh
# tag.sh VERSION: release update. Checks that main is clean, pushed, green in
# CI and has CHANGELOG notes for vVERSION, then pushes the tag. The Release
# workflow builds, signs and publishes from there. Run as "make release VERSION=X.Y.Z".
set -eu
[ -n "${1:-}" ] || { echo 'usage: make release VERSION=X.Y.Z' >&2; exit 2; }
tag=v${1#v}
[ "$(git branch --show-current)" = main ] || { echo 'release: switch to main first' >&2; exit 1; }
[ -z "$(git status --porcelain)" ] || { echo 'release: commit or stash your changes first' >&2; exit 1; }
git fetch --quiet origin main --tags
[ "$(git rev-parse HEAD)" = "$(git rev-parse origin/main)" ] || { echo 'release: main and origin/main differ; push or pull first' >&2; exit 1; }
git rev-parse -q --verify "refs/tags/$tag" >/dev/null && { echo "release: $tag already exists" >&2; exit 1; }
.github/release/check.sh "$tag"
if command -v gh >/dev/null 2>&1; then
	ci=$(gh run list --workflow ci.yml --branch main --commit "$(git rev-parse HEAD)" --json conclusion -q '.[0].conclusion')
	[ "$ci" = success ] || { echo "release: CI on this commit is '${ci:-not run}'; wait for it to pass" >&2; exit 1; }
fi
git tag -a "$tag" -m "$tag"
git push origin "$tag"
echo "Pushed $tag. The Release workflow takes it from here: https://github.com/arocomputer/update/actions/workflows/release.yml"

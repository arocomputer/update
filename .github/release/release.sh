#!/bin/sh
# release.sh VERSION: write the notes for vVERSION, then ask the Release workflow to release
# the current main commit. Run as "make release VERSION=X.Y.Z" from a clean main whose CI
# passed. The notes start as the pull requests merged since the last release and open in your
# editor; what you save becomes the CHANGELOG.md entry and the GitHub release.
set -eu
fail() { printf 'release: %s\n' "$*" >&2; exit 1; }
[ -n "${1:-}" ] || { echo 'usage: make release VERSION=X.Y.Z' >&2; exit 2; }
tag=v${1#v}
echo "$tag" | grep -Eq '^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$' || fail "$tag isn't vX.Y.Z"
command -v gh >/dev/null 2>&1 || fail 'install the GitHub CLI (gh)'
[ "$(git branch --show-current)" = main ] || fail 'switch to main first'
[ -z "$(git status --porcelain)" ] || fail 'commit or stash your changes first'
git fetch --quiet origin main --tags
commit=$(git rev-parse HEAD)
[ "$commit" = "$(git rev-parse origin/main)" ] || fail 'main and origin/main differ; push or pull first'
git rev-parse -q --verify "refs/tags/$tag" >/dev/null && fail "$tag already exists"
ci=$(gh run list --workflow ci.yml --branch main --event push --commit "$commit" --json conclusion -q '.[0].conclusion')
[ "$ci" = success ] || fail "CI on $commit is '${ci:-not run}'; wait for it to pass"
make test

# The draft: each pull request's title (a merge's first body line) since the last release.
# Release tags sit on their own commit beside main, so count from where it branched.
notes=$(mktemp "${TMPDIR:-/tmp}/release-notes.XXXXXX")
trap 'rm -f "$notes"' EXIT
last=$(git tag --list 'v*' --sort=-v:refname | head -n 1)
range=HEAD
[ -z "$last" ] || range="$(git merge-base "$last" HEAD)..HEAD"
git log --first-parent --format=%H "$range" | while read -r c; do
	if git rev-parse -q --verify "$c^2" >/dev/null; then
		title=$(git log -1 --format=%b "$c" | sed -n 1p)
	else
		title=$(git log -1 --format=%s "$c")
	fi
	case $title in '' | 'release: '*) ;; *) printf '%s\n' "- $title" ;; esac
done > "$notes"
${VISUAL:-${EDITOR:-vi}} "$notes"
grep -q '[^[:space:]]' "$notes" || fail 'the release notes are empty'

gh workflow run release.yml --ref main -f "tag=$tag" -f "commit=$commit" -f "notes=$(cat "$notes")"
echo "Requested $tag for $commit: https://github.com/arocomputer/update/actions/workflows/release.yml"
echo "Merge the release/$tag pull request it opens to bring the notes to main."

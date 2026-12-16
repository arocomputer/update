#!/bin/sh
# check.sh TAG: TAG is vX.Y.Z on a release commit: one commit on top of a main commit whose CI
# passed, changing only CHANGELOG.md, with notes for TAG. The Release workflow runs it on each
# tag before building anything.
set -eu
tag=$1
echo "$tag" | grep -Eq '^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$' ||
	{ echo "release: $tag isn't vX.Y.Z" >&2; exit 1; }
git merge-base --is-ancestor HEAD^ origin/main ||
	{ echo "release: $tag isn't a release commit on top of main" >&2; exit 1; }
[ "$(git diff --name-only HEAD^ HEAD)" = CHANGELOG.md ] ||
	{ echo "release: the $tag release commit may only change CHANGELOG.md" >&2; exit 1; }
.github/release/notes.sh "$tag" | grep -q '[^[:space:]]' ||
	{ echo "release: CHANGELOG.md has no notes under \"## $tag\"" >&2; exit 1; }
ci=$(gh run list --workflow ci.yml --branch main --event push --commit "$(git rev-parse HEAD^)" --json conclusion -q '.[0].conclusion')
[ "$ci" = success ] || { echo "release: CI on the commit under $tag is '${ci:-not run}'" >&2; exit 1; }

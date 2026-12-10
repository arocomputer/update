#!/bin/sh
# check.sh TAG: the tag is vX.Y.Z, it's on main, and CHANGELOG.md has notes for it.
# Release jobs run it; so does "make release" before tagging.
set -eu
tag=$1
echo "$tag" | grep -Eq '^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$' ||
	{ echo "release: $tag isn't vX.Y.Z" >&2; exit 1; }
git merge-base --is-ancestor HEAD origin/main ||
	{ echo "release: $tag isn't on main" >&2; exit 1; }
.github/release/notes.sh "$tag" | grep -q '[^[:space:]]' ||
	{ echo "release: CHANGELOG.md has no notes under \"## $tag\"" >&2; exit 1; }

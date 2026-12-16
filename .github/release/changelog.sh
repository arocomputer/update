#!/bin/sh
# changelog.sh TAG NOTES_FILE: add a release's notes at the top of CHANGELOG.md, above the
# newest entry. The Release workflow runs it in the release commit, so only releases write
# the changelog.
set -eu
[ "$#" -eq 2 ] || { echo 'usage: changelog.sh vX.Y.Z NOTES_FILE' >&2; exit 2; }
awk -v entry="## $1 - $(date -u +%Y-%m-%d)" -v notes="$2" '
	function emit() {
		print entry; print ""
		while ((getline line < notes) > 0) print line
		print ""; done = 1
	}
	/^## / && !done { emit() }
	{ print }
	END { if (!done) { print ""; emit() } }
' CHANGELOG.md > CHANGELOG.md.new
mv CHANGELOG.md.new CHANGELOG.md

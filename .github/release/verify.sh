#!/bin/sh
# verify.sh DIST VERSION: install the signed release in DIST with update itself,
# using the key in update.update, over a stand-in for an older install.
set -eu
dist=$(cd "$1" && pwd) version=$2
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
printf '#!/bin/sh\necho "update 0.0.0"\n' > "$work/update"
chmod 755 "$work/update"
{
	echo 'update update'
	echo "source $dist"
	grep '^key ' update.update
	echo "path $work/update"
} > "$work/update.update"
./update --now "$work/update.update"
"$work/update" --version | grep -qx "update $version" ||
	{ echo "verify: the installed release isn't $version" >&2; exit 1; }

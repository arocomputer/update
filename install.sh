#!/bin/sh
# Install update from its GitHub releases.
#
#   curl -fsSL https://github.com/arocomputer/update/releases/latest/download/install.sh | sh
#
# Options: --dir DIR (default /usr/local/bin as root, else ~/.local/bin),
#          --version X.Y.Z (default: latest).
# It also puts update.update, which keeps update itself current, in
# /etc/update as root or ~/.config/update otherwise, unless one is there.
# The archive is checked against its SHA-256 in update.release, fetched over
# HTTPS. After this first install, update checks its own releases' signatures.
set -eu
umask 022

releases=${UPDATE_RELEASES:-https://github.com/arocomputer/update/releases}
version=
if [ "$(id -u)" = 0 ]; then
	dir=/usr/local/bin conf=/etc/update
else
	dir=${HOME:?}/.local/bin conf=${XDG_CONFIG_HOME:-$HOME/.config}/update
fi

fail() { printf 'update install: %s\n' "$*" >&2; exit 1; }

while [ "$#" -gt 0 ]; do
	case $1 in
		--dir) [ "$#" -ge 2 ] || fail '--dir needs a directory'; dir=$2; shift 2 ;;
		--version) [ "$#" -ge 2 ] || fail '--version needs a version'; version=${2#v}; shift 2 ;;
		-h|--help) sed -n '2,10p' "$0" 2>/dev/null || true; exit 0 ;;
		*) fail "unknown option $1" ;;
	esac
done

for tool in curl tar uname; do
	command -v "$tool" >/dev/null 2>&1 || fail "$tool is required"
done
if command -v sha256sum >/dev/null 2>&1; then sha() { sha256sum "$1" | cut -d' ' -f1; }
elif command -v shasum >/dev/null 2>&1; then sha() { shasum -a 256 "$1" | cut -d' ' -f1; }
else fail 'sha256sum or shasum is required'; fi

os=$(uname -s | tr '[:upper:]' '[:lower:]')
case $(uname -m) in
	x86_64|amd64) arch=amd64 ;;
	aarch64|arm64) arch=arm64 ;;
	*) fail "no release for $(uname -m)" ;;
esac

if [ -n "$version" ]; then base=$releases/download/v$version; else base=$releases/latest/download; fi
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
get() { curl --fail --silent --show-error --location --proto '=https' --tlsv1.2 -o "$work/$1" "$base/$1"; }

get update.release || fail "can't download $base/update.release"
line=$(grep -E "^[[:space:]]*(files[[:space:]]+)?${os}/${arch}[[:space:]]" "$work/update.release" | head -n 1)
[ -n "$line" ] || fail "no release for $os/$arch"
# Splitting the line into words is the point here.
# shellcheck disable=SC2086
set -- $line
[ "$1" = files ] && shift
name=$2 sum=${3#sha256:}
case $name in */*|..*) fail "unexpected file name $name" ;; esac

get "$name" || fail "can't download $base/$name"
[ "$(sha "$work/$name")" = "$sum" ] || fail "$name doesn't match its SHA-256 in update.release"
tar -xzf "$work/$name" -C "$work" update
mkdir -p "$dir"
cp "$work/update" "$dir/update.new"
chmod 755 "$dir/update.new"
mv -f "$dir/update.new" "$dir/update"

dir=$(cd "$dir" && pwd)
printf 'Installed %s at %s/update.\n' "$("$dir/update" --version)" "$dir"

if [ ! -e "$conf/update.update" ] && get update.update; then
	mkdir -p "$conf"
	{ cat "$work/update.update"; printf 'path    %s/update\n' "$dir"; } > "$conf/update.update"
	"$dir/update" check "$conf/update.update" >/dev/null
	printf 'Wrote %s/update.update. Keep every program there current with: update %s\n' "$conf" "$conf"
fi
case :$PATH: in *:"$dir":*) ;; *) printf 'Add %s to your PATH.\n' "$dir" ;; esac

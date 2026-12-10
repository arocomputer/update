#!/bin/sh
# End-to-end: publish signed releases to a local directory and let
# update install, refuse and wait on them. Usage: end-to-end.sh ./update
set -eu
update=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir pub bin stage

os=$(uname -s | tr '[:upper:]' '[:lower:]')
case $(uname -m) in
	x86_64|amd64) arch=amd64 ;;
	aarch64|arm64) arch=arm64 ;;
	*) arch=$(uname -m) ;;
esac

fail() { echo "end-to-end: $*" >&2; exit 1; }

program() { printf '#!/bin/sh\necho "demo version %s"\n' "$1" > stage/demo; chmod 755 stage/demo; }

# Archives are named so "update release" can tell their platform.
publish() {
	program "$1"
	archive="demo_$1_${os}_$arch.tar.gz"
	tar -czf "stage/$archive" -C stage demo
	(cd pub && "$update" release ../signing.key demo "$1" "../stage/$archive" > /dev/null)
	cp "stage/$archive" pub/
}

key=$("$update" keygen signing.key | grep '^key ')
program 1.0.0 && cp stage/demo bin/demo
cat > demo.update <<EOF
update demo   // a test program

source $work/pub
$key

restart touch $work/restarted
path    $work/bin/demo
EOF
"$update" check demo.update > /dev/null
"$update" --version | grep -q '^update [0-9]' || fail "--version doesn't print a version"

publish 1.1.0
mkdir conf && cp demo.update conf/
"$update" conf | grep -q 'Updated' || fail "didn't install 1.1.0 from a directory of .update files"
bin/demo | grep -q 1.1.0 || fail "bin/demo isn't 1.1.0"
[ -f restarted ] || fail "restart didn't run"
"$update" demo.update | grep -q 'up to date' || fail "reinstalled the same version"

publish 1.0.5
"$update" demo.update | grep -q 'up to date' || fail "rolled back to 1.0.5"

publish 1.2.0
echo "files ( )" >> pub/demo.release
if "$update" demo.update 2> err; then fail "installed a tampered release"; fi
grep -q "not signed" err || fail "wrong error for a tampered release"

publish 1.2.0
printf 'schedule wait 2d\n' >> demo.update
"$update" demo.update | grep -q 'installs after' || fail "ignored the wait"
"$update" --now demo.update | grep -q 'Updated' || fail "--now didn't skip the wait"
bin/demo | grep -q 1.2.0 || fail "bin/demo isn't 1.2.0"

echo "end-to-end: ok"

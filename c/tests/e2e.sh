#!/bin/sh
# End-to-end: publish signed releases to a local directory and let update
# install, refuse, wait, hold, roll back and watch them. Usage: e2e.sh ./update
set -eu
update=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
work=$(mktemp -d)
watcher=
trap '[ -z "$watcher" ] || kill "$watcher" 2>/dev/null; rm -rf "$work"' EXIT
cd "$work"
mkdir pub bin stage conf

os=$(uname -s | tr '[:upper:]' '[:lower:]')
case $(uname -m) in
	x86_64|amd64) arch=amd64 ;;
	aarch64|arm64) arch=arm64 ;;
	*) arch=$(uname -m) ;;
esac

fail() { echo "e2e: $*" >&2; exit 1; }

# says PATTERN ARGS...: run update with ARGS; true if its output has PATTERN.
says() { pattern=$1; shift; "$update" "$@" > out 2>&1 || true; grep -q -- "$pattern" out; }

program() { printf '#!/bin/sh\necho "demo version %s"\n' "$1" > stage/demo; chmod 755 stage/demo; }

# Archives are named so "update release" can tell their platform.
publish() {
	program "$1"
	archive="demo_$1_${os}_$arch.tar.gz"
	tar -czf "stage/$archive" -C stage demo
	(cd pub && "$update" release ../signing.key demo "$1" "../stage/$archive" > /dev/null)
	cp "stage/$archive" pub/
}

installed() { bin/demo | grep -q "version $1\$" || fail "$2 (bin/demo is $(bin/demo))"; }

# demo.update with any extra lines given. restart logs what the environment
# says changed, as PREVIOUS>VERSION.
key=$("$update" keygen signing.key | grep '^key ')
policy() {
	cat > demo.update <<EOF
update demo   // a test program

source $work/pub
$key

restart echo "\$UPDATE_PREVIOUS>\$UPDATE_VERSION" >> $work/restarts
path    $work/bin/demo
EOF
	for line in "$@"; do echo "$line" >> demo.update; done
}
restarted() { [ "$(tail -n 1 restarts)" = "$1" ] || fail "$2 (last restart: $(tail -n 1 restarts))"; }

policy
program 1.0.0 && cp stage/demo bin/demo
"$update" check demo.update > /dev/null
says '^update [0-9]' --version || fail "--version doesn't print a version"

publish 1.1.0
cp demo.update conf/
says 'Updated' conf || fail "didn't install 1.1.0 from a directory of .update files"
installed 1.1.0 "didn't install 1.1.0"
restarted "1.0.0>1.1.0" "restart didn't run with UPDATE_PREVIOUS and UPDATE_VERSION"
says 'up to date' demo.update || fail "reinstalled the same version"

publish 1.0.5
says 'up to date' demo.update || fail "went back to the older 1.0.5"

publish 1.2.0
echo "files ( )" >> pub/demo.release
if "$update" demo.update 2> err; then fail "installed a tampered release"; fi
grep -q "not signed" err || fail "wrong error for a tampered release"

publish 1.2.0
policy "schedule wait 2d"
says 'installs after' demo.update || fail "ignored the wait"
says 'Updated' --now demo.update || fail "--now didn't skip the wait"
installed 1.2.0 "--now didn't install 1.2.0"

publish 1.3.0
policy
says '1.3.0 is ready' status demo.update || fail "status didn't say 1.3.0 is ready"
installed 1.2.0 "status installed something"

policy "before test -e $work/go"
says 'not now' demo.update || fail "a failing before didn't hold the update"
installed 1.2.0 "installed despite before"
touch go
says 'Updated' demo.update || fail "didn't install once before passed"
installed 1.3.0 "didn't install 1.3.0"

publish 1.4.0
policy "check test ! -e $work/broken"
touch broken
if "$update" demo.update > out 2> err; then fail "a failing check didn't fail the update"; fi
grep -q 'rolled back to 1.3.0' err || fail "a failing check didn't roll back"
installed 1.3.0 "isn't back on 1.3.0 after a failed check"
restarted "1.4.0>1.3.0" "the rollback didn't restart the old version"

rm broken
says 'Updated' demo.update || fail "didn't install 1.4.0 once check passed"
installed 1.4.0 "didn't install 1.4.0"
says 'pin 1.3.0' rollback demo.update || fail "rollback didn't suggest a pin"
installed 1.3.0 "rollback didn't put 1.3.0 back"
restarted "1.4.0>1.3.0" "rollback didn't restart"
if "$update" rollback demo.update 2> /dev/null; then fail "rolled back with nothing kept"; fi

policy "pin 1.3"
says 'outside "pin 1.3"' demo.update || fail "pin didn't hold 1.3"
installed 1.3.0 "installed past the pin"

# watch: looks at once, again on SIGHUP, and stops cleanly on SIGTERM.
policy "check test ! -e $work/broken"
cp demo.update conf/demo.update
"$update" watch conf > watch.log 2>&1 &
watcher=$!
waitfor() {
	i=0
	until grep -q "$1 passed its check" watch.log; do
		i=$((i + 1)); [ $i -lt 100 ] || fail "watch didn't install $1: $(cat watch.log)"
		sleep 0.1
	done
}
waitfor 1.4.0
publish 1.5.0
kill -HUP "$watcher"
waitfor 1.5.0
touch broken
publish 1.6.0
kill -HUP "$watcher"
i=0
until grep -q 'rolled back to 1.5.0' watch.log; do
	i=$((i + 1)); [ $i -lt 100 ] || fail "watch didn't roll back 1.6.0: $(cat watch.log)"
	sleep 0.1
done
kill -HUP "$watcher"
i=0
until grep -q '1.6.0 failed its restart or check; waiting' watch.log; do
	i=$((i + 1)); [ $i -lt 100 ] || fail "watch tried the failed 1.6.0 again: $(cat watch.log)"
	sleep 0.1
done
installed 1.5.0 "watch left a failed version installed"
kill "$watcher"
wait "$watcher" || fail "watch didn't stop cleanly on SIGTERM"
watcher=

# request: writing the file has watch look ignoring the schedule; without it, the wait
# holds. (watch notices the file within a minute; SIGHUP just wakes it sooner here.)
rm -f broken
policy "schedule wait 2d" "request $work/ask"
cp demo.update conf/demo.update
publish 1.7.0
: > watch.log
"$update" watch conf > watch.log 2>&1 &
watcher=$!
i=0
until grep -q '1.7.0 is newer than the schedule' watch.log; do
	i=$((i + 1)); [ $i -lt 100 ] || fail "watch didn't hold 1.7.0 for its wait: $(cat watch.log)"
	sleep 0.1
done
sleep 1
touch ask
kill -HUP "$watcher"
i=0
until grep -q 'Updated .* to 1.7.0' watch.log; do
	i=$((i + 1)); [ $i -lt 100 ] || fail "a request didn't skip the wait: $(cat watch.log)"
	sleep 0.1
done
grep -q "$work/ask asks for its update now" watch.log || fail "watch didn't say who asked: $(cat watch.log)"
installed 1.7.0 "a request didn't skip the wait"
kill "$watcher"
wait "$watcher" || fail "watch didn't stop cleanly on SIGTERM"
watcher=

echo "e2e: ok"

#!/bin/sh
# The boot service, for real: install it, see "update watch" running, remove
# it. Needs root and systemd or launchd, so CI runs it. Usage: sudo service.sh ./update
set -eu
update=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
fail() { echo "service: $*" >&2; exit 1; }

"$update" service install "$dir"
i=0
case $(uname -s) in
Darwin)
	until grep -q "watching $dir" /var/log/update.log 2>/dev/null; do
		i=$((i + 1)); [ $i -lt 50 ] || fail "launchd isn't running update watch: $(launchctl print system/io.github.arocomputer.update)"
		sleep 0.2
	done
	"$update" service uninstall "$dir"
	if launchctl print system/io.github.arocomputer.update > /dev/null 2>&1; then fail "the job is still loaded"; fi
	[ ! -e /Library/LaunchDaemons/io.github.arocomputer.update.plist ] || fail "the plist is still there"
	;;
*)
	until journalctl -u update --no-pager | grep -q "watching $dir"; do
		i=$((i + 1)); [ $i -lt 50 ] || fail "systemd isn't running update watch: $(systemctl status update --no-pager)"
		sleep 0.2
	done
	systemctl reload update
	"$update" service uninstall "$dir"
	if systemctl is-active --quiet update; then fail "the service is still running"; fi
	[ ! -e /etc/systemd/system/update.service ] || fail "the unit is still there"
	;;
esac
echo "service: ok"

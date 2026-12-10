#!/bin/sh
# The "Sign releases for update" action (action.yml): install update, then
# run "update release" on the given files. Upload NAME.release and
# NAME.release.sig with your release files.
set -eu
bin=${RUNNER_TEMP:?}/update-bin
key=$RUNNER_TEMP/update-signing.key
case ${ACTION_REF:-} in
	v[0-9]*.*.*) sh "$GITHUB_ACTION_PATH/.github/install.sh" --dir "$bin" --version "$ACTION_REF" ;;
	*) sh "$GITHUB_ACTION_PATH/.github/install.sh" --dir "$bin" ;;
esac
(umask 077 && printf '%s\n' "$UPDATE_KEY" > "$key")
trap 'rm -f "$key"' EXIT
# Word splitting and globbing of the file list are wanted here.
# shellcheck disable=SC2086
"$bin/update" release "$key" "$UPDATE_NAME" "${UPDATE_VERSION#v}" $UPDATE_FILES
echo "release=$PWD/$UPDATE_NAME.release" >> "$GITHUB_OUTPUT"

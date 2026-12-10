#!/bin/sh
# notes.sh TAG: print CHANGELOG.md's section for TAG.
set -eu
awk -v tag="$1" '/^## / { on = ($2 == tag); next } on' CHANGELOG.md

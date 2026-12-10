#!/bin/sh
# Build one release archive: build.sh VERSION PLATFORM (like linux_amd64)
# writes dist/update_VERSION_PLATFORM.tar.gz with the update binary at its top.
# Linux builds are static (musl), so they run on any distribution.
set -eu
version=$1 platform=$2
case $platform in
	linux_*) make update CC=musl-gcc VERSION="$version" CFLAGS=-O2 LDFLAGS=-static ;;
	darwin_amd64) make update VERSION="$version" CFLAGS='-O2 -arch x86_64 -mmacosx-version-min=11.0' ;;
	darwin_arm64) make update VERSION="$version" CFLAGS='-O2 -arch arm64 -mmacosx-version-min=11.0' ;;
	*) echo "build.sh: unknown platform $platform" >&2; exit 1 ;;
esac
mkdir -p dist
tar -czf "dist/update_${version}_$platform.tar.gz" update
rm update

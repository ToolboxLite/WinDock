#!/bin/sh
# Build WinDock. Run in MSYS2 UCRT64 (gcc, windres and make on PATH).
#   ./build.sh               build build/WinDock.exe and copy the release file to dist/
#   ./build.sh --tag v1.2.3  also fail if the tag does not match src/version.h
set -eu
cd "$(dirname "$0")"

die() { echo "build.sh: $*" >&2; exit 1; }

tag=""
while [ $# -gt 0 ]; do
    case "$1" in
        --tag) [ $# -ge 2 ] || die "--tag needs a value"; tag=$2; shift 2 ;;
        -h|--help) sed -n '2,4s/^# \{0,1\}//p' "$0"; exit 0 ;;
        *) die "unknown option: $1" ;;
    esac
done

version=$(sed -n 's/^#define[[:space:]]\{1,\}APP_VERSION[[:space:]]\{1,\}"\([^"]*\)".*/\1/p' src/version.h)
[ -n "$version" ] || die "APP_VERSION not found in src/version.h"
[ -z "$tag" ] || [ "$tag" = "v$version" ] || die "tag $tag does not match src/version.h (v$version)"

for tool in gcc windres make; do
    command -v "$tool" >/dev/null 2>&1 || die "$tool not found. Run this script in MSYS2 UCRT64."
done

make clean
make
mkdir -p dist
cp build/WinDock.exe dist/WinDock.exe
echo "WinDock $version: build/WinDock.exe, dist/WinDock.exe"
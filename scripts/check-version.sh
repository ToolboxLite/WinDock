#!/bin/sh
# Checks the version numbers in the content being committed (the index, not the working tree).
# Run by .githooks/pre-commit. A repository without a version source passes silently.
#
# Rules (see AGENTS.md):
#   - src/version.h: APP_VERSION is MAJOR.MINOR.PATCH and is defined only once in src/.
#   - src/version.h: APP_VERSION_NUM, when present, matches APP_VERSION.
#   - src/version.h: WIV_VERSION_MAJOR/MINOR/PATCH are numbers (WinImageViewer).
#   - res/app.rc: FILEVERSION and PRODUCTVERSION match each other and APP_VERSION.
#   - res/app.rc: without APP_VERSION (WinKeepScreen), a literal "FileVersion" string matches FILEVERSION.
set -eu
cd "$(git rev-parse --show-toplevel)"

fail=0
checked=0
err() { echo "check-version: $*" >&2; fail=1; }
staged() { git show ":$1"; }
is_num() { printf '%s' "$1" | grep -Eq '^[0-9]+$'; }
is_semver() { printf '%s' "$1" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$'; }
count_defs() { git grep --cached -c -E "$1" -- src | awk -F: '{ s += $NF } END { print s + 0 }' || true; }

header=""
if git cat-file -e ":src/version.h" 2>/dev/null; then
    header=$(staged src/version.h)
fi

app_version=""
if printf '%s\n' "$header" | grep -q '^#define[[:space:]]*APP_VERSION[[:space:]]'; then
    checked=1
    app_version=$(printf '%s\n' "$header" | sed -n 's/^#define[[:space:]]*APP_VERSION[[:space:]]*"\([^"]*\)".*/\1/p')
    is_semver "$app_version" || err "src/version.h: APP_VERSION \"$app_version\" must be MAJOR.MINOR.PATCH"
    [ "$(count_defs 'define[[:space:]]+APP_VERSION[[:space:]]')" -eq 1 ] \
        || err "APP_VERSION must be defined only in src/version.h"

    num=$(printf '%s\n' "$header" | sed -n 's/^#define[[:space:]]*APP_VERSION_NUM[[:space:]]*\([0-9,]*\).*/\1/p' | tr ',' '.')
    if [ -n "$num" ]; then
        [ "$num" = "$app_version.0" ] || err "src/version.h: APP_VERSION_NUM ($num) must match APP_VERSION ($app_version)"
    fi
fi

if printf '%s\n' "$header" | grep -q '^#define[[:space:]]*WIV_VERSION_MAJOR[[:space:]]'; then
    checked=1
    for part in MAJOR MINOR PATCH; do
        n=$(printf '%s\n' "$header" | sed -n "s/^#define[[:space:]]*WIV_VERSION_$part[[:space:]]*\([0-9]*\).*/\1/p")
        is_num "$n" || err "src/version.h: WIV_VERSION_$part must be a number"
    done
fi

if git cat-file -e ":res/app.rc" 2>/dev/null; then
    rc=$(staged res/app.rc)
    file_ver=$(printf '%s\n' "$rc" | sed -n 's/^[[:space:]]*FILEVERSION[[:space:]][[:space:]]*\([0-9]*,[0-9]*,[0-9]*,[0-9]*\).*/\1/p' | tr ',' '.')
    prod_ver=$(printf '%s\n' "$rc" | sed -n 's/^[[:space:]]*PRODUCTVERSION[[:space:]][[:space:]]*\([0-9]*,[0-9]*,[0-9]*,[0-9]*\).*/\1/p' | tr ',' '.')
    if [ -z "$file_ver" ] && printf '%s\n' "$rc" | grep -q '^[[:space:]]*FILEVERSION[[:space:]].*[0-9]'; then
        err "res/app.rc: cannot read FILEVERSION; write four numbers, e.g. 0,2,0,0"
    fi
    if [ -n "$file_ver" ]; then
        checked=1 || [ "$prod_ver" = "$file_ver" ] \
            || err "res/app.rc: PRODUCTVERSION ($prod_ver) must match FILEVERSION ($file_ver)"
        if [ -n "$app_version" ]; then
            [ "$file_ver" = "$app_version.0" ] \
                || err "res/app.rc: FILEVERSION ($file_ver) must match APP_VERSION ($app_version); use $app_version.0"
        else
            lit=$(printf '%s\n' "$rc" | sed -n 's/.*VALUE "FileVersion",[[:space:]]*"\([^"\\]*\).*/\1/p')
            if [ -n "$lit" ]; then
                [ "$lit" = "$file_ver" ] || err "res/app.rc: FileVersion string ($lit) must match FILEVERSION ($file_ver)"
            fi
        fi
    fi
fi

if [ "$checked" -eq 0 ]; then
    exit 0
fi
if [ "$fail" -ne 0 ]; then
    echo "check-version: fix the version numbers above, or skip once with: git commit --no-verify" >&2
fi
exit "$fail"

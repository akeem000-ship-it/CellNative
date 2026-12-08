#!/bin/sh
# Check out ps3recomp at the commit this repository pins and apply our patch.
# Usage: tools/ci_fetch_ps3recomp.sh <directory>
set -eu
dir=${1:?usage: ci_fetch_ps3recomp.sh <directory>}
root=$(cd "$(dirname "$0")/.." && pwd)

commit=$(sed -n 's/^PS3RECOMP_COMMIT=//p' "$root/tools/make_bundle.sh")
[ -n "$commit" ] || { echo "no PS3RECOMP_COMMIT in tools/make_bundle.sh" >&2; exit 1; }
echo "ps3recomp $commit"

mkdir -p "$dir"
cd "$dir"
git init -q .
git remote add origin https://github.com/sp00nznet/ps3recomp.git 2>/dev/null || true
git fetch -q --depth 1 origin "$commit"
git checkout -q FETCH_HEAD

set -- "$root"/patches/0001-*.patch
[ -f "$1" ] || { echo "no patch at $root/patches/0001-*.patch" >&2; exit 1; }
echo "applying $(basename "$1") ($(wc -l < "$1") lines)"
git apply "$1"

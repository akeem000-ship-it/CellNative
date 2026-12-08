#!/bin/sh
# Run every tools/test_*.py in a patched ps3recomp tree and fail on any failure that
# is not already listed as known.
#
# Usage: tools/ci_tests.sh <ps3recomp directory> <known-failures file>
#
# The known-failures file holds one test name a line (comments start with #). It exists
# because the pinned commit has failures of its own; a test that starts failing and is
# not on the list is ours.
set -eu
dir=${1:?usage: ci_tests.sh <ps3recomp dir> <known-failures file>}
known=${2:?usage: ci_tests.sh <ps3recomp dir> <known-failures file>}
known=$(cd "$(dirname "$known")" && pwd)/$(basename "$known")

cd "$dir"
rm -rf ci-logs && mkdir -p ci-logs
jobs=$(nproc 2>/dev/null || echo 2)
echo "running $(ls tools/test_*.py | wc -l) tests, $jobs at a time"

# Each test compiles what it needs; 300 s is generous for the slowest (the cmake ones).
ls tools/test_*.py | xargs -P "$jobs" -I{} sh -c \
  'timeout 300 python3 "$1" > "ci-logs/$(basename "$1" .py).log" 2>&1 || echo "$(basename "$1" .py)"' _ {} \
  | sort > ci-logs/failed.txt

# Retry each failure once, alone: a few tests assert on timing and fail under the load of
# the others (test_spu_dma_repeat asserts a yield takes under 250 ms). A test that passes
# when it has the machine to itself is not a failure.
if [ -s ci-logs/failed.txt ]; then
    echo "--- retrying $(wc -l < ci-logs/failed.txt) failure(s), one at a time"
    : > ci-logs/failed2.txt
    while read -r t; do
        if timeout 300 python3 "tools/$t.py" > "ci-logs/$t.log" 2>&1; then
            echo "    $t passed alone"
        else
            echo "$t" >> ci-logs/failed2.txt
        fi
    done < ci-logs/failed.txt
    sort ci-logs/failed2.txt > ci-logs/failed.txt
fi

grep -v '^[[:space:]]*#' "$known" | grep -v '^[[:space:]]*$' | sort > ci-logs/known.txt || true
comm -23 ci-logs/failed.txt ci-logs/known.txt > ci-logs/new.txt

echo "--- failed: $(wc -l < ci-logs/failed.txt), of which known: $(comm -12 ci-logs/failed.txt ci-logs/known.txt | wc -l)"
if [ -s ci-logs/new.txt ]; then
    echo "FAILURES THAT ARE NOT KNOWN:"
    while read -r t; do
        echo "=== $t"
        tail -25 "ci-logs/$t.log" 2>/dev/null || true
    done < ci-logs/new.txt
    exit 1
fi

# A test on the list that now passes is worth knowing about, but is not a failure.
comm -13 ci-logs/failed.txt ci-logs/known.txt > ci-logs/fixed.txt
if [ -s ci-logs/fixed.txt ]; then
    echo "on the known list but passing now (take them off it):"
    cat ci-logs/fixed.txt
fi
echo "no new failures"

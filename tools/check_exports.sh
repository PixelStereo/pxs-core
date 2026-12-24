#!/usr/bin/env bash
# The shared C library of a build directory exports every PXS_API function of the header, and nothing else.
# Usage: tools/check_exports.sh <build directory>
set -euo pipefail
cd "$(dirname "$0")/.."
lib=$(find "$1" -maxdepth 1 \( -name 'libpxs_c.so' -o -name 'libpxs_c.dylib' \) | head -1)
[ -n "$lib" ] || { echo "no libpxs_c in $1" >&2; exit 1; }
if [ "$(uname)" = Darwin ]; then
    symbols=$(nm -gU "$lib" | awk '{print $3}' | sed 's/^_//')
else
    symbols=$(nm -D --defined-only "$lib" | awk '$2 != "A" {print $3}') # an absolute symbol is the version node's name
fi
if echo "$symbols" | grep -v '^pxs_' | grep -v '^$'; then
    echo "exported, and not a pxs_* function" >&2
    exit 1
fi
exported=$(echo "$symbols" | grep -c '^pxs_') declared=$(grep -c '^PXS_API' include/pxs/c/pxs.h)
echo "$exported functions exported, $declared declared"
[ "$exported" -eq "$declared" ]

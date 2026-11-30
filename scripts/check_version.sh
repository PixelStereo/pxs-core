#!/usr/bin/env bash
# The version of pxs-core is its tag (vX.Y.Z on main, see RELEASING.md). Checks that dart/pubspec.yaml has a version,
# and, when a tag is given, that the tag is that version.
set -euo pipefail
cd "$(dirname "$0")/.."
version=$(sed -n 's/^version: *//p' dart/pubspec.yaml | tr -d '[:space:]')
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "dart/pubspec.yaml must have version x.y.z, got '$version'" >&2; exit 1; }
if [[ $# -ge 1 ]]; then
  [[ "$1" == "v$version" ]] || { echo "tag $1 does not match dart/pubspec.yaml ($version)" >&2; exit 1; }
fi
echo "pxs-core $version"

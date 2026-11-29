#!/usr/bin/env bash
# Keep the tracked Dart manifest in sync with the native release version.
set -euo pipefail
cd "$(dirname "$0")/.."

if [[ $# -ne 1 || ! "$1" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "Usage: scripts/set_version.sh x.y.z" >&2
  exit 1
fi
version=$1
manifest=dart/pubspec.yaml
updated_manifest=$(awk -v version="$version" '
  /^version:/ { print "version: " version; count++; next }
  { print }
  END { if (count != 1) exit 1 }
' "$manifest") || {
  echo "$manifest must contain exactly one top-level version field" >&2
  exit 1
}

printf '%s\n' "$version" > VERSION
printf '%s\n' "$updated_manifest" > "$manifest"
scripts/check_version.sh "v$version"

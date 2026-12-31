#!/usr/bin/env bash
# What changed in a version, from the extension's changelog. Fails if it says nothing about it:
#   scripts/release_notes.sh <version>
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
version=${1:?which version?}
notes=$(awk -v title="## $version" '/^## / { on = $0 == title; next } on' "$root/editors/vscode/CHANGELOG.md")
[ -n "${notes//[[:space:]]/}" ] || { echo "Error: editors/vscode/CHANGELOG.md has no \"## $version\" with text below it" >&2; exit 1; }
printf '%s\n' "$notes" | sed '/./,$!d'

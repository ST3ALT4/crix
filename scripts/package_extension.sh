#!/usr/bin/env bash
# Packs the VS Code extension with the program in it, so that installing it installs both:
#   scripts/package_extension.sh <linux|darwin|win32>-<x64|arm64> [folder of the packed crix]   ->  crix-<target>.vsix there
# For other systems, "bun run package" in editors/vscode packs the extension alone.
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
target=${1:?which system?}
from=$(cd "${2:-$root/build/package}" && pwd)
case $target in darwin-*) os=macos ;; *) os=linux ;; esac   # on Windows it runs in WSL
archive=crix-$os-${target#*-}.tar.gz

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -r "$root/editors/vscode/." "$work"
rm -rf "$work"/*.vsix "$work/program"
cp "$root/install.sh" "$root/LICENSE" "$root/NOTICE" "$work"
mkdir "$work/program"
case $target in
  linux-* | darwin-*) tar -xzf "$from/$archive" -C "$work/program" --strip-components=1 ;;
  win32-*) cp "$from/$archive" "$from/$archive.sha256" "$work/program" ;;
  *) echo "Error: no program for $target" >&2; exit 1 ;;
esac
cd "$work"
bun x @vscode/vsce@4.1.1 package --no-dependencies --target "$target" -o "$from/crix-$target.vsix"

#!/usr/bin/env bash
# Packs a built CRIX with what it needs besides compilers and debuggers:
#   scripts/package.sh [build folder] [output folder]   ->  crix-linux-x64.tar.gz and its .sha256
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
out=${2:-$root/build/package}
case $(uname -m) in x86_64) arch=x64 ;; aarch64) arch=arm64 ;; *) arch=$(uname -m) ;; esac
name=crix-linux-$arch.tar.gz

[ -f "$root/ui/dist/index.html" ] || { echo "Error: ui/dist is not built (it needs bun)" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cmake --install "$build" --prefix "$work/crix" --component crix

# The libraries that a system does not have by itself.
mkdir -p "$work/crix/lib"
ldd "$build/crix" | awk '$1 ~ /^lib(onnxruntime|jsoncpp|cppdap)/ {print $1, $3}' | while read -r lib path; do
  cp -L "$path" "$work/crix/lib/$lib"
done

# What their licenses ask for: their text goes with them.
cp "$root/LICENSE" "$root/NOTICE" "$work/crix/"
mkdir -p "$work/crix/licenses"
keep() { [ -f "$1" ] || { echo "Error: no license at $1" >&2; exit 1; }; cp -L "$1" "$work/crix/licenses/$2"; }
onnx=$(sed -n 's/^ONNXRUNTIME_INCLUDE_DIR:[A-Z]*=//p' "$build/CMakeCache.txt")
keep "$onnx/../LICENSE" onnxruntime.txt
keep "$onnx/../ThirdPartyNotices.txt" onnxruntime-third-party.txt
keep "$root/external/cppdap/LICENSE" cppdap.txt
keep /usr/share/doc/libjsoncpp-dev/copyright jsoncpp.txt
for package in "$root"/ui/node_modules/*/ "$root"/ui/node_modules/@*/*/; do   # in the page
  for file in "$package"LICENSE*; do
    if [ -f "$file" ]; then printf '%s\n\n%s\n\n' "== ${package#"$root"/ui/node_modules/}" "$(cat "$file")"; fi
  done
done > "$work/crix/licenses/page.txt"

# debugpy without compiled parts, for any Python 3.
python3 -m pip download --quiet --no-deps --only-binary :all: --platform any --dest "$work" debugpy
mkdir -p "$work/crix/python"
python3 -m zipfile -e "$work"/debugpy-*-none-any.whl "$work/crix/python"

"$work/crix/bin/crix" --version
mkdir -p "$out"
tar -czf "$out/$name" -C "$work" crix
(cd "$out" && sha256sum "$name" > "$name.sha256")
echo "$out/$name"

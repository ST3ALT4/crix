#!/usr/bin/env bash
# Packs a built CRIX with what it needs besides compilers and debuggers. Configure the build with
# -DCRIX_SYSTEM_LIBS=OFF, so that it does not need the libraries of this system:
#   scripts/package.sh [build folder] [output folder]   ->  crix-<linux|macos>-<x64|arm64>.tar.gz and its .sha256
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
build=${1:-$root/build}
out=${2:-$root/build/package}
case $(uname -s) in Darwin) os=macos; sum="shasum -a 256" ;; *) os=linux; sum=sha256sum ;; esac
case $(uname -m) in x86_64) arch=x64 ;; aarch64 | arm64) arch=arm64 ;; *) arch=$(uname -m) ;; esac
name=crix-$os-$arch.tar.gz

[ -f "$root/ui/dist/index.html" ] || { echo "Error: ui/dist is not built (it needs bun)" >&2; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
libraries=$build/_deps
[ -d "$libraries/onnxruntime-src" ] && [ -d "$libraries/cppdap-src" ] && [ -d "$libraries/jsoncpp-src" ] ||
  { echo "Error: $build uses the system's libraries. Configure it with -DCRIX_SYSTEM_LIBS=OFF" >&2; exit 1; }
cmake --install "$build" --prefix "$work/crix" --component crix --strip
if [ $os = macos ]; then codesign --force --sign - "$work"/crix/lib/*.dylib "$work/crix/bin/crix"; fi   # a changed file needs a new one

# What their licenses ask for: their text goes with them.
cp "$root/LICENSE" "$root/NOTICE" "$work/crix/"
mkdir -p "$work/crix/licenses"
keep() { cp "$libraries/$1" "$work/crix/licenses/$2"; }
keep onnxruntime-src/LICENSE onnxruntime.txt
keep onnxruntime-src/ThirdPartyNotices.txt onnxruntime-third-party.txt
keep cppdap-src/LICENSE cppdap.txt
keep jsoncpp-src/LICENSE jsoncpp.txt
for package in "$root"/ui/node_modules/*/ "$root"/ui/node_modules/@*/*/; do   # in the page
  for file in "$package"LICENSE*; do
    if [ -f "$file" ]; then printf '%s\n\n%s\n\n' "== ${package#"$root"/ui/node_modules/}" "$(cat "$file")"; fi
  done
done > "$work/crix/licenses/page.txt"

# debugpy without compiled parts, for any Python 3.
python3 -m pip download --quiet --no-deps --only-binary :all: --platform any --dest "$work" debugpy
mkdir -p "$work/crix/python"
python3 -m zipfile -e "$work"/debugpy-*-none-any.whl "$work/crix/python"
find "$work/crix/python" -type f \( -name '*.pdb' -o -name '*.dll' -o -name '*.exe' -o -name '*.pyd' -o -name '*.c' -o -name '*.cpp' -o -name '*.hpp' -o -name '*.pyx' -o -name '*.pxd' \) -delete   # for other systems, and sources of its compiled parts

"$work/crix/bin/crix" --version
mkdir -p "$out"
tar -czf "$out/$name" -C "$work" crix
(cd "$out" && $sum "$name" > "$name.sha256")
echo "$out/$name"

#!/usr/bin/env bash
# Packs a built CRIX with what it needs besides compilers and debuggers:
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
cmake --install "$build" --prefix "$work/crix" --component crix --strip

# The libraries that a system does not have by itself.
mkdir -p "$work/crix/lib"
onnx=$(sed -n 's/^ONNXRUNTIME_INCLUDE_DIR:[A-Z]*=//p' "$build/CMakeCache.txt")
if [ $os = macos ]; then
  otool -L "$build/crix" | awk '$1 ~ /lib(onnxruntime|jsoncpp|cppdap)/ {print $1}' | while read -r path; do
    lib=$(basename "$path")
    case $path in @rpath/*) file=$onnx/../lib/$lib ;; *) file=$path ;; esac
    cp -L "$file" "$work/crix/lib/$lib"
    chmod u+w "$work/crix/lib/$lib"
    install_name_tool -id "@rpath/$lib" "$work/crix/lib/$lib"
    install_name_tool -change "$path" "@rpath/$lib" "$work/crix/bin/crix"
  done
  codesign --force --sign - "$work"/crix/lib/*.dylib "$work/crix/bin/crix"   # a changed file needs a new one
else
  ldd "$build/crix" | awk '$1 ~ /^lib(onnxruntime|jsoncpp|cppdap)/ {print $1, $3}' | while read -r lib path; do
    cp -L "$path" "$work/crix/lib/$lib"
  done
fi

# What their licenses ask for: their text goes with them.
cp "$root/LICENSE" "$root/NOTICE" "$work/crix/"
mkdir -p "$work/crix/licenses"
keep() { [ -f "$1" ] || { echo "Error: no license at $1" >&2; exit 1; }; cp -L "$1" "$work/crix/licenses/$2"; }
keep "$onnx/../LICENSE" onnxruntime.txt
keep "$onnx/../ThirdPartyNotices.txt" onnxruntime-third-party.txt
keep "$root/external/cppdap/LICENSE" cppdap.txt
if [ -f "$root/external/jsoncpp/LICENSE" ]; then keep "$root/external/jsoncpp/LICENSE" jsoncpp.txt; else keep /usr/share/doc/libjsoncpp-dev/copyright jsoncpp.txt; fi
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

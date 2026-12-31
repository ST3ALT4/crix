#!/usr/bin/env bash
# Installs CRIX for this user, on Linux, in WSL2 or on macOS:
#   install.sh            the latest release
#   install.sh --source   what is in this clone
#   install.sh --vscode   the same, and its extension for VS Code (CRIX_CODE=codium: for another editor)
# Nothing outside your home folder changes; the compilers and debuggers it
# needs are listed at the end.
#   Program: ~/.local/share/crix     Link: ~/.local/bin/crix
set -euo pipefail

repo=${CRIX_REPO:-ST3ALT4/crix}
home=${CRIX_HOME:-$HOME/.local/share/crix}
links=$HOME/.local/bin

say() { printf '%s\n' "$*"; }
fail() { printf 'Error: %s\n' "$*" >&2; exit 1; }

# Builds this clone into $work/new/crix.
build_source() {
  root=$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)
  [ -f "$root/CMakeLists.txt" ] || fail "--source needs a clone: git clone --depth 1 https://github.com/$repo && crix/install.sh --source"
  missing=
  for tool in cmake pkg-config bun; do command -v "$tool" >/dev/null || missing="$missing $tool"; done
  command -v c++ >/dev/null || command -v clang++ >/dev/null || missing="$missing clang"
  [ -z "$missing" ] || fail "to build CRIX, first install:$missing (bun: https://bun.sh)"

  # A compile job can take 1 to 2 GB of memory.
  if [ "$(uname -s)" = Darwin ]; then cores=$(sysctl -n hw.ncpu); memory=$(($(sysctl -n hw.memsize) / 1073741824))
  else cores=$(nproc); memory=$(awk '/^MemAvailable/ {print int($2 / 1048576)}' /proc/meminfo); fi
  jobs=$((memory / 2)); [ "$jobs" -le "$cores" ] || jobs=$cores; [ "$jobs" -ge 1 ] || jobs=1
  cmake -S "$root" -B "$root/build"
  cmake --build "$root/build" -j "${CRIX_JOBS:-$jobs}" --target crix crix-ui
  cmake --install "$root/build" --prefix "$work/new/crix" --component crix >/dev/null
}

# The editor's command: $CRIX_CODE, else VS Code or one made from it. "" if there is none.
find_code() {
  if [ -n "${CRIX_CODE:-}" ]; then command -v "$CRIX_CODE" || fail "there is no $CRIX_CODE"; return; fi
  for name in code code-insiders codium cursor "/Applications/Visual Studio Code.app/Contents/Resources/app/bin/code"; do
    if command -v "$name"; then return; fi
  done
}

# Packs the extension alone: it finds the CRIX installed here.
pack_extension() {
  say "Packing the VS Code extension"
  (cd "$root/editors/vscode" && bun run package) >"$work/pack.log" 2>&1 || { cat "$work/pack.log" >&2; fail "could not pack the extension"; }
  extension=$root/editors/vscode/crix.vsix
}

# Downloads the release, or takes it from a folder, into $work/new/crix.
fetch_release() {
  case $(uname -s) in
    Linux) os=linux; sum=sha256sum ;;
    Darwin) os=macos; sum="shasum -a 256" ;;
    *) fail "there is no ready-made CRIX for $(uname -s). Build it: https://github.com/$repo#from-source" ;;
  esac
  case $(uname -m) in
    x86_64) arch=x64 ;;
    aarch64 | arm64) arch=arm64 ;;
    *) fail "there is no ready-made CRIX for $(uname -m). Build it: https://github.com/$repo#from-source" ;;
  esac
  from=${CRIX_RELEASE:-https://github.com/$repo/releases/latest/download}
  case $from in file://*) curl= ;; *) curl=curl ;; esac
  [ -n "${CRIX_RELEASE:-}" ] || [ "$os-$arch" = linux-x64 ] || fail "the releases are for Linux x64 only so far. Build it: https://github.com/$repo#from-source"
  for tool in $curl tar ${sum%% *}; do command -v "$tool" >/dev/null || fail "$tool is not installed"; done

  name=crix-$os-$arch.tar.gz
  if [ -z "$curl" ]; then   # a file, as the VS Code extension for Windows brings it
    cp "${from#file://}/$name" "${from#file://}/$name.sha256" "$work/" || fail "$from has no CRIX for $(uname -m)"
  else
    say "Downloading $from/$name"
    curl -fL --progress-bar "$from/$name" -o "$work/$name" || fail "could not download it. Without a release there, build it: https://github.com/$repo#from-source"
    curl -fsSL "$from/$name.sha256" -o "$work/$name.sha256" || fail "could not download its checksum"
  fi
  (cd "$work" && $sum --check "$name.sha256" >/dev/null) || fail "the download is damaged: its checksum is another one"

  tar -xzf "$work/$name" -C "$work/new"
}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/new"
extension=
case ${1:-} in
  "") fetch_release ;;
  --source) build_source ;;
  --vscode) code=$(find_code); build_source; pack_extension ;;
  *) fail "unknown option $1. There are --source and --vscode" ;;
esac
"$work/new/crix/bin/crix" --version >/dev/null || fail "this CRIX does not run on your system: it may be too old"

# An older version goes only once the new one is known to run. Never a folder that is not CRIX's.
if [ -e "$home" ]; then
  [ -x "$home/bin/crix" ] || fail "$home exists and is not a CRIX. Move it away, or set CRIX_HOME"
  rm -rf "$home"
fi
mkdir -p "$(dirname "$home")" "$links"
mv "$work/new/crix" "$home"
ln -sfn "$home/bin/crix" "$links/crix"
say "Installed $("$home/bin/crix" --version) in $home"
case ":$PATH:" in *":$links:"*) ;; *) say "Add $links to your PATH to call it crix; VS Code finds it as it is." ;; esac
if [ -n "$extension" ]; then
  if [ -z "$code" ]; then say "No VS Code found. In its Extensions view, choose \"Install from VSIX...\" and open $extension"
  elif "$code" --install-extension "$extension" --force >"$work/code.log" 2>&1; then say "Installed the extension with $code. Reload the VS Code windows that are open."
  else cat "$work/code.log" >&2; fail "CRIX is installed, but $code did not take the extension $extension"; fi
  [ "$home" = "$HOME/.local/share/crix" ] || say "Set crix.path in VS Code to $home/bin/crix"
fi
say ""
"$home/bin/crix" --doctor || true

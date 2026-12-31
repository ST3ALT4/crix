#!/usr/bin/env bash
# Installs the latest CRIX release for this user, on Linux, in WSL2 or on macOS. Nothing outside
# your home folder changes; the compilers and debuggers it needs are listed at the end.
#   Program: ~/.local/share/crix     Link: ~/.local/bin/crix
set -euo pipefail

repo=${CRIX_REPO:-ST3ALT4/crix}
home=${CRIX_HOME:-$HOME/.local/share/crix}
links=$HOME/.local/bin

say() { printf '%s\n' "$*"; }
fail() { printf 'Error: %s\n' "$*" >&2; exit 1; }

case $(uname -s) in
  Linux) os=linux; sum=sha256sum ;;
  Darwin) os=macos; sum="shasum -a 256" ;;
  *) fail "there is no ready-made CRIX for $(uname -s). See \"Build\" in https://github.com/$repo#build" ;;
esac
case $(uname -m) in
  x86_64) arch=x64 ;;
  aarch64 | arm64) arch=arm64 ;;
  *) fail "there is no ready-made CRIX for $(uname -m). See \"Build\" in https://github.com/$repo#build" ;;
esac
from=${CRIX_RELEASE:-https://github.com/$repo/releases/latest/download}
case $from in file://*) curl= ;; *) curl=curl ;; esac
for tool in $curl tar ${sum%% *}; do command -v "$tool" >/dev/null || fail "$tool is not installed"; done

name=crix-$os-$arch.tar.gz
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
if [ -z "$curl" ]; then   # a file, as the VS Code extension for Windows brings it
  cp "${from#file://}/$name" "${from#file://}/$name.sha256" "$work/" || fail "$from has no CRIX for $(uname -m)"
else
  say "Downloading $from/$name"
  curl -fL --progress-bar "$from/$name" -o "$work/$name" || fail "could not download it. Is there a release at https://github.com/$repo/releases?"
  curl -fsSL "$from/$name.sha256" -o "$work/$name.sha256" || fail "could not download its checksum"
fi
(cd "$work" && $sum --check "$name.sha256" >/dev/null) || fail "the download is damaged: its checksum is another one"

mkdir "$work/new"
tar -xzf "$work/$name" -C "$work/new"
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
say ""
"$home/bin/crix" --doctor || true

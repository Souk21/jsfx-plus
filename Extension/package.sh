#!/bin/sh
# Creates a REAPER package (.ReaperPkg, REAPER 7.86+) from the binaries of all platforms.
# Format: https://www.reaper.fm/sdk/reaper-package-info.txt
# Usage: package.sh <version> <directory containing the binaries>
set -eu

version=$1
dist=$(cd "$2" && pwd)
root=$(cd "$(dirname "$0")/.." && pwd)
out=$dist/reaper_jsfxplus.ReaperPkg
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# The installed name is the same as with ReaPack, so that one replaces the other
add() {
  mkdir -p "$tmp/$1/UserPlugins"
  cp "$dist/reaper_jsfxplus-$2" "$tmp/$1/UserPlugins/reaper_jsfxplus.${2##*.}"
}
add os_mac_64        macos-universal.dylib
add os_linux_x86_64  linux-x86_64.so
add os_linux_i686    linux-i686.so
add os_linux_aarch64 linux-aarch64.so
add os_linux_armv7l  linux-armv7l.so
add os_win_x64       windows-x64.dll
add os_win_32        windows-x86.dll
add os_win_arm64ec   windows-arm64ec.dll

# Changes of the latest version, shown by REAPER before installing
awk '/^# / && n++ { exit } { print }' "$root/CHANGELOG.md" > "$tmp/changelog.txt"

cat > "$tmp/reaper-package-info.txt" <<INFO
NAME "JSFX+"
AUTHOR "Souk21"
VERSION "$version"
URL "https://github.com/Souk21/jsfx-plus"
INFO "changelog.txt"
INFO

rm -f "$out"
(cd "$tmp" && zip -qr -X "$out" .)
echo "Created $out"

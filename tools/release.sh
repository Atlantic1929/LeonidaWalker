#!/bin/bash
# release.sh <version> <output folder>: builds this checkout without any local path in the program and packs the zip for the releases page.
# Run it in a clean copy of the public repository (Git Bash; Visual Studio, CMake, cargo).
set -e
v="$1"; out="$(realpath -m "$2")"; [ -n "$v" ] && [ -n "$2" ] || { echo "release.sh <version> <folder>"; exit 1; }
cd "$(dirname "$0")/.."; [ ! -e third_party/rpf9crypt ] || { echo "not from the working copy: third_party/rpf9crypt is there"; exit 1; }
grep -q "\"$v\\\\0\"" src/app.rc || { echo "src/app.rc has another version than $v"; exit 1; }
home="$(cygpath -w "$USERPROFILE")"; here="$(cygpath -w "$PWD")"
export CARGO_ENCODED_RUSTFLAGS="$(printf -- '--remap-path-prefix=%s=home\x1f--remap-path-prefix=%s=src' "$home" "$here")" BUILD_DIR="$(cygpath -w "$out/build")"
mkdir -p "$out"; rm -f LeonidaWalker.exe; ./build.bat </dev/null > "$out/build.log" 2>&1 || { tail -20 "$out/build.log"; exit 1; }
grep -q "building without BCPack" "$out/build.log" && { echo "cargo is missing"; exit 1; }
for w in "$(basename "$USERPROFILE")" "Users"; do for f in LeonidaWalker.exe; do ! grep -aqi "[\\/]$w[\\/]\|$(echo "$w" | sed 's/./&\\x00/g')" "$f" || { echo "$f names a folder of this PC ($w)"; exit 1; }; done; done
p="$out/LeonidaWalker-$v"; rm -rf "$p"; mkdir -p "$p/licences"; cp LeonidaWalker.exe LeonidaWorld.cmd LICENSE NOTICES.md README.md "$p/"; mkdir "$p/docs"; cp docs/TECHNICAL.md "$p/docs/"; cp -r docs/img "$p/docs/"
cp third_party/imgui/LICENSE.txt "$p/licences/DearImGui.txt"; for f in third_party/bcpack-rs/LICENSE-* third_party/bcpack-rs/THIRD_PARTY_NOTICES.md; do cp "$f" "$p/licences/bcpack-rs-$(basename "$f")"; done
for c in itoa memchr serde serde_core serde_json zmij; do d="$(ls -d "$USERPROFILE"/.cargo/registry/src/*/"$c"-[0-9]* | tail -1)"; cp "$d/LICENSE-MIT" "$p/licences/$c-MIT.txt"; done
( cd "$out" && rm -f "LeonidaWalker-$v-win64.zip" && powershell -NoProfile -Command "Compress-Archive -Path 'LeonidaWalker-$v' -DestinationPath 'LeonidaWalker-$v-win64.zip'" && sha256sum "LeonidaWalker-$v-win64.zip" )

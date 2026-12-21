#!/usr/bin/env bash
# Install the pinned Orca libnoise dependency into a private prefix.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"
mkdir -p build
work="$(mktemp -d "$root/build/libnoise.XXXXXX")"
trap 'rm -rf "$work"' EXIT
prefix="$root/build/mac-libnoise"
archive="${1:-$root/sources/libnoise.zip}"
if [[ $# == 0 && ! -f "$archive" ]]; then
    archive="$work/libnoise.zip"
    curl -q -fsSL --proto '=https' --retry 3 --max-time 90 \
        https://github.com/SoftFever/Orca-deps-libnoise/archive/refs/tags/1.0.zip -o "$archive"
fi
hash=96ffd6cc47898dd8147aab53d7d1b1911b507d9dbaecd5613ca2649468afd8b6
[[ "$(shasum -a 256 "$archive" | cut -d ' ' -f1)" == "$hash" ]] || {
    echo "Invalid libnoise source checksum" >&2
    exit 1
}
if [[ -e "$prefix" || -L "$prefix" ]]; then
    [[ -f "$prefix/include/libnoise/noise.h" && -s "$prefix/lib/libnoise.a" &&
       -f "$prefix/source.sha256" && "$(cat "$prefix/source.sha256")" == "$hash" ]] || {
        echo "Refusing to overwrite $prefix" >&2
        exit 1
    }
    exit 0
fi
unzip -q "$archive" -d "$work"
src="$work/Orca-deps-libnoise-1.0/src"
dest="$work/install"
mkdir -p "$dest"/{include/libnoise/{model,module},lib}
# Same three source sets as Orca-deps-libnoise 1.0 CMakeLists.txt on macOS.
cd "$work"
xcrun clang++ -std=c++17 -O2 -DNDEBUG -arch arm64 -I"$src" -c \
    "$src"/*.cpp "$src"/model/*.cpp "$src"/module/*.cpp
ZERO_AR_DATE=1 xcrun libtool -static -o "$dest/lib/libnoise.a" ./*.o
cp "$src"/*.h "$dest/include/libnoise/"
for folder in model module; do
    cp "$src/$folder"/*.h "$dest/include/libnoise/$folder/"
done
echo "$hash" > "$dest/source.sha256"
mv -n "$dest" "$prefix"
test ! -e "$dest"

#!/usr/bin/env bash
# Local source handoff. Export the committed tree and only the pinned engine snapshot.
set -euo pipefail
cd "$(dirname "$0")/.."
[[ $# == 2 ]] || { echo "Usage: $0 new-source.tar.gz libnoise.zip" >&2; exit 2; }
out=$1
noise=$2
engine=third_party/OrcaSlicer
revision=$(git rev-parse HEAD)
pin=$(git rev-parse "HEAD:$engine")
[[ "$(git -C "$engine" rev-parse HEAD)" == "$pin" ]]
git diff --exit-code --quiet --ignore-submodules=dirty HEAD || { echo "Uncommitted source changes" >&2; exit 1; }
[[ ! -e "$out" && ! -L "$out" ]]
version=$(sed -n 's/^#define OWZX_VERSION "\([0-9][0-9.]*\)"$/\1/p' build/libslic3r_generated/buildinfo.h)
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
cmake -DOWZX_SRC="$PWD" -DOWZX_BUILD="$PWD/build" -P tests/PatchStateCheck.cmake
work=$(mktemp -d "$PWD/build/source-stage.XXXXXX")
trap 'rm -rf "$work"' EXIT
name="EmberSlice-$version"
root="$work/$name"
mkdir -p "$root/sources"
git archive "$revision" | tar -xf - -C "$root"
# Only source-location annotations and machine-specific benchmark paths are
# rewritten. No user home path needs to travel with a translation catalog.
python3 -B - "$root" <<'PY'
import re
from pathlib import Path
import sys
root = Path(sys.argv[1])
for ts in (root / 'i18n').glob('*.ts'):
    original = ts.read_bytes()
    clean = re.sub(rb'(<location filename=")\.\./Users/[^"]+?/src/', rb'\1../src/', original)
    if clean != original:
        ts.write_bytes(clean)
for filename in ('index.html', 'latest.json'):
    item = root / 'docs/benchmarks' / filename
    item.write_bytes(re.sub(rb'/Users/[^"]+?/build/owzx-cli', b'build/owzx-cli', item.read_bytes()))
PY
cp "$noise" "$root/sources/libnoise.zip"
echo "96ffd6cc47898dd8147aab53d7d1b1911b507d9dbaecd5613ca2649468afd8b6  $root/sources/libnoise.zip" | shasum -a 256 -c -
printf '%s\n' "$pin" > "$root/sources/engine-pin"
printf 'EmberSlice %s\nCommit %s\nOrcaSlicer %s\n' "$version" "$revision" "$pin" > "$root/REVISION.txt"
git -C "$engine" rev-list --objects --no-object-names --no-walk "$pin" |
  git -C "$engine" pack-objects --stdout --threads=3 > "$root/sources/engine.pack"
cp docs/macos-source.md "$root/BUILD.md"
COPYFILE_DISABLE=1 tar -czf "$work/source.tar.gz" -C "$work" "$name"
ln "$work/source.tar.gz" "$out"
shasum -a 256 "$out"

#!/usr/bin/env bash
# For the source archive only. Never overwrite an existing checkout.
set -euo pipefail
cd "$(dirname "$0")/.."
pin=$(cat sources/engine-pin)
[[ "$pin" =~ ^[0-9a-f]{40}$ ]]
engine=third_party/OrcaSlicer
[[ ! -L "$engine" && ! -L third_party ]]
mkdir -p "$engine"
[[ -z "$(ls -A "$engine")" ]] || { echo "$engine is not empty" >&2; exit 1; }
git init -q --template= "$engine"
git -C "$engine" index-pack --stdin < sources/engine.pack
echo "$pin" > "$engine/.git/shallow"
git -C "$engine" checkout -q --detach "$pin"
git -C "$engine" fsck --no-dangling
[[ "$(git -C "$engine" rev-parse HEAD)" == "$pin" ]]
echo "Restored OrcaSlicer $pin. Run CMake to apply the EmberSlice patches."

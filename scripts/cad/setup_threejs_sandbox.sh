#!/usr/bin/env bash
# Idempotent setup for OWzx Three.js + Manifold3D parametric CAD sandbox.
# Installs `three` and `manifold-3d` into ~/.cache/owzx-threejs-sandbox
# (or $OWZX_THREEJS_SANDBOX_DIR / $1).

set -euo pipefail

export PATH="/opt/homebrew/bin:/usr/local/bin:$PATH"

FORCE=0
CACHE_DIR="${OWZX_THREEJS_SANDBOX_DIR:-$HOME/.cache/owzx-threejs-sandbox}"

for arg in "$@"; do
  case "$arg" in
    --force)
      FORCE=1
      ;;
    -h|--help)
      echo "Usage: $0 [--force] [target_dir]"
      exit 0
      ;;
    *)
      CACHE_DIR="$arg"
      ;;
  esac
done

NODE_BIN="$(command -v node || true)"
NPM_BIN="$(command -v npm || true)"

if [ -z "$NODE_BIN" ] || [ ! -x "$NODE_BIN" ]; then
  echo "ERROR: node executable not found in PATH (/opt/homebrew/bin:/usr/local/bin)." >&2
  exit 1
fi
if [ -z "$NPM_BIN" ] || [ ! -x "$NPM_BIN" ]; then
  echo "ERROR: npm executable not found in PATH." >&2
  exit 1
fi

verify_packages() {
  local dir="$1"
  OWZX_CHECK_DIR="$dir" "$NODE_BIN" --input-type=module -e '
    import fs from "node:fs";
    import path from "node:path";
    import { pathToFileURL } from "node:url";
    const dir = process.env.OWZX_CHECK_DIR;
    const threeEntry = path.join(dir, "node_modules", "three", "build", "three.module.js");
    const manifoldEntry = path.join(dir, "node_modules", "manifold-3d", "manifold.js");
    const THREE = await import(pathToFileURL(threeEntry).href);
    const Module = (await import(pathToFileURL(manifoldEntry).href)).default;
    const wasm = await Module();
    wasm.setup();
    const box = wasm.Manifold.cube([10, 10, 10], true);
    const vol = box.volume();
    box.delete();
    if (!THREE.BoxGeometry || Math.abs(vol - 1000) > 1e-3) {
      throw new Error("Sanity check failed");
    }
    const threePkg = JSON.parse(fs.readFileSync(path.join(dir, "node_modules", "three", "package.json"), "utf8"));
    const manifoldPkg = JSON.parse(fs.readFileSync(path.join(dir, "node_modules", "manifold-3d", "package.json"), "utf8"));
    console.log(JSON.stringify({
      ok: true,
      node: process.version,
      three: threePkg.version,
      manifold3d: manifoldPkg.version,
      dir
    }));
  '
}

if [ "$FORCE" -eq 0 ] && [ -d "$CACHE_DIR/node_modules/three" ] && [ -d "$CACHE_DIR/node_modules/manifold-3d" ]; then
  if verify_packages "$CACHE_DIR" 2>/dev/null; then
    exit 0
  fi
fi

mkdir -p "$CACHE_DIR"
if [ ! -f "$CACHE_DIR/package.json" ]; then
  cat > "$CACHE_DIR/package.json" <<'JSON'
{
  "name": "owzx-threejs-sandbox",
  "version": "1.0.0",
  "private": true,
  "type": "module"
}
JSON
fi

(
  cd "$CACHE_DIR"
  "$NPM_BIN" install --no-audit --no-fund three manifold-3d
)

verify_packages "$CACHE_DIR"

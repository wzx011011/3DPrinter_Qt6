#!/bin/bash
# Package an existing Release build. The developer app and user data stay intact.
set +x
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
fail() { echo "ERROR: $*" >&2; exit 1; }
log() { echo "[package_mac] $*"; }
usage() { echo "Usage: bash scripts/package_mac_bundle.sh (--adhoc|--release) [build [new-output.dmg]]"; }
case "${1:-}" in
  --adhoc) MODE=adhoc; suffix=-adhoc ;;
  --release) MODE=release; suffix= ;;
  --help|-h) usage; exit 0 ;;
  *) usage >&2; exit 2 ;;
esac
shift
[ "$#" -le 2 ] && [ -n "${1-build}" ] && [ -n "${2-default}" ] || { usage >&2; exit 2; }
BUILD="$(cd "${1:-build}" && pwd -P)"
[ "$BUILD" = "$(cd "$ROOT/build" && pwd -P)" ] || fail "Use the repository build/ directory"
# CMake names the bundle directory after the OWzxSlicer target; the staged
# DMG payload carries the EmberSlice display name.
SOURCE="$BUILD/OWzxSlicer.app/Contents"
UPSTREAM="$ROOT/third_party/OrcaSlicer/resources"
DMG_PATH="${2:-$BUILD/EmberSlice-macos-arm64$suffix.dmg}"
case "$MODE:${DMG_PATH##*/}" in
  adhoc:*-adhoc.dmg) log "AD-HOC trial only. Not for distribution." ;;
  release:*-adhoc.dmg) fail "Trial filename in release mode" ;;
  release:*.dmg) log "Developer ID release with Apple notarization" ;;
  *) fail "Expected .dmg output (-adhoc.dmg for a trial)" ;;
esac
[ ! -e "$DMG_PATH" ] && [ ! -L "$DMG_PATH" ] || fail "Destination exists: $DMG_PATH"
[ -d "$(dirname "$DMG_PATH")" ] || fail "Missing output directory for $DMG_PATH"

verify_mac() { python3 -B "$ROOT/scripts/verify_mac_bundle.py" "$@"; }
if [ "$MODE" = release ]; then
  verify_mac --preflight --mode release
elif [ "${APPLE_SIGNING_IDENTITY:--}" != "-" ]; then
  fail "Unset APPLE_SIGNING_IDENTITY for --adhoc"
fi

python3 -B -c 'import os, sys; sys.exit(os.stat(sys.argv[1]).st_dev != os.stat(sys.argv[2]).st_dev)' \
  "$BUILD" "$(dirname "$DMG_PATH")" || fail "Output must share the build/ volume"

# Locates a provisioned three + manifold-3d node_modules directory for the
# lean runtime bundle shipped inside the .app.
find_threejs_node_modules() {
  local candidate
  for candidate in \
    "${OWZX_THREEJS_NODE_MODULES:-}" \
    "${OWZX_CAD_THREEJS_NODE_MODULES:-}" \
    "${OWZX_THREEJS_SANDBOX_DIR:-}/node_modules" \
    "$HOME/.cache/owzx-threejs-sandbox/node_modules" \
    "$HOME/.cache/owzx-cad-threejs/node_modules" \
    "$ROOT/node_modules"; do
    [ -n "$candidate" ] || continue
    if [ -f "$candidate/three/build/three.module.js" ] &&
       [ -f "$candidate/manifold-3d/manifold.js" ]; then
      printf '%s' "$candidate"
      return 0
    fi
  done
  return 1
}

for tool in xcrun macdeployqt qmake otool dwarfdump brew install_name_tool codesign hdiutil ditto python3 node; do
  command -v "$tool" >/dev/null || fail "$tool not found"
done
grep -q '^OWZX_QML_HOT_RELOAD:BOOL=OFF$' "$BUILD/CMakeCache.txt" || fail "Configure with OWZX_QML_HOT_RELOAD=OFF"
grep -q '^CMAKE_BUILD_TYPE:STRING=Release$' "$BUILD/CMakeCache.txt" || fail "Configure a Release build"
[ -x "$SOURCE/MacOS/OWzxSlicer" ] && [ -x "$BUILD/owzx-cli" ] || fail "Build GUI and CLI first"
[ -s "$BUILD/OWzx/qmldir" ] || fail "OWzx QML module is missing"

# Stage only known inputs. In particular, never copy logs, projects, slices or
# stale plug-ins from the developer bundle or modify its signature.
WORK="$(mktemp -d "$BUILD/package-stage.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
STAGE="$WORK/image"
APP="$STAGE/EmberSlice.app"
RES="$APP/Contents/Resources"
mkdir -p "$RES" "$APP/Contents/MacOS"
cp "$SOURCE/Info.plist" "$APP/Contents/"
cp "$SOURCE/Resources/EmberSlice.icns" "$RES/"
cp "$SOURCE/MacOS/OWzxSlicer" "$BUILD/owzx-cli" "$APP/Contents/MacOS/"

log "deploying Qt, QML imports and CLI dependencies"
QT_LIBS="$(qmake -query QT_INSTALL_LIBS)"
DEPLOY_LOG="$WORK/macdeployqt.log"
if ! macdeployqt "$APP" -no-codesign -no-strip -executable="$APP/Contents/MacOS/owzx-cli" \
    -qmldir="$BUILD/OWzx" -qmlimport="$BUILD" -libpath="$QT_LIBS" >"$DEPLOY_LOG" 2>&1; then
  cat "$DEPLOY_LOG" >&2
  fail "macdeployqt failed"
fi
# Split Qt installations report unresolved transitive plug-in @rpaths even
# on exit 0. Resolve these below, and fail on any other deployment error.
if grep '^ERROR:' "$DEPLOY_LOG" | grep -Ev '^ERROR: (Cannot resolve rpath "@rpath/| +using QList\()'; then
  fail "Qt deployment reported errors"
fi
cat > "$RES/qt.conf" <<'CONF'
[Paths]
Prefix = .
Plugins = PlugIns
QmlImports = Resources/qml
CONF
for path in "$APP/Contents/PlugIns/platforms/libqcocoa.dylib" "$RES/qml/OWzx/qmldir" "$RES/qml/QtQuick/qmldir"; do
  [ -s "$path" ] || fail "Missing Qt runtime file $path"
done
for qm in en zh_CN ja ko de fr; do
  [ -s "$BUILD/$qm.qm" ] || fail "Translation missing: $qm"
  cp "$BUILD/$qm.qm" "$RES/"
done
for rel in profiles textures info handy_models; do
  cp -R "$UPSTREAM/$rel" "$RES/"
done
[ -s "$RES/info/nozzle_info.json" ] || fail "Engine metadata missing"
mkdir -p "$RES/filament_mixing"
cp "$UPSTREAM/filament_mixing/standard_color_recipes.json" "$RES/filament_mixing/"
cp "$ROOT/resources/filament_mixing/"{base_color_spectra.json,cie_d65_1931_2deg.csv,SOURCES.md} "$RES/filament_mixing/"
cp "$ROOT/LICENSE" "$RES/"
mkdir -p "$RES/data" "$RES/scripts/cad"
cp "$ROOT/src/qml_gui/data/hints.json" "$RES/data/"
cp "$ROOT/scripts/cad/"{setup_vibe_reconstruction.py,triposr-requirements.txt} "$RES/scripts/cad/"
cp "$ROOT/scripts/cad/vibe_reconstruct.py" "$RES/scripts/cad/"
cp "$ROOT/scripts/cad/run_build123d_sandbox.py" "$RES/scripts/cad/"
cp "$ROOT/scripts/cad/run_threejs_sandbox.mjs" "$RES/scripts/cad/"

# Bundle a lean runtime copy of three + manifold-3d next to the runner script
# so the packaged app runs the Three.js CAD sandbox with zero user-side npm
# setup (Node.js itself remains a runtime prerequisite).
CAD_NM_SRC="$(find_threejs_node_modules)" || CAD_NM_SRC=""
if [ -z "$CAD_NM_SRC" ]; then
  log "three + manifold-3d not found; running scripts/cad/setup_threejs_sandbox.sh"
  if ! bash "$ROOT/scripts/cad/setup_threejs_sandbox.sh"; then
    fail "Cannot provision three + manifold-3d (offline?). Run scripts/cad/setup_threejs_sandbox.sh or point OWZX_THREEJS_NODE_MODULES at an existing node_modules directory."
  fi
  CAD_NM_SRC="$(find_threejs_node_modules)" ||
    fail "setup_threejs_sandbox.sh succeeded but three/manifold-3d is still not locatable"
fi
CAD_NM_DST="$RES/scripts/cad/node_modules"
log "bundling lean three + manifold-3d from $CAD_NM_SRC"
rm -rf "$CAD_NM_DST"
mkdir -p "$CAD_NM_DST/three/build" "$CAD_NM_DST/manifold-3d"
cp "$CAD_NM_SRC/three/package.json" "$CAD_NM_DST/three/"
cp "$CAD_NM_SRC/three/LICENSE" "$CAD_NM_DST/three/"
cp "$CAD_NM_SRC/three/build/three.module.js" "$CAD_NM_DST/three/build/"
# three.module.js imports ./three.core.js by relative path; keep both when the
# upstream layout splits the runtime across the two files.
if [ -f "$CAD_NM_SRC/three/build/three.core.js" ]; then
  cp "$CAD_NM_SRC/three/build/three.core.js" "$CAD_NM_DST/three/build/"
fi
for file in package.json LICENSE manifold.js manifold.wasm; do
  [ -f "$CAD_NM_SRC/manifold-3d/$file" ] ||
    fail "Missing manifold-3d runtime file: $CAD_NM_SRC/manifold-3d/$file"
  cp "$CAD_NM_SRC/manifold-3d/$file" "$CAD_NM_DST/manifold-3d/"
done
# Keep only runtime code: no src/, examples/, docs, *.map or *.ts files.
for extra in "$CAD_NM_SRC"/manifold-3d/*.mjs "$CAD_NM_SRC"/manifold-3d/*.cjs; do
  if [ -f "$extra" ]; then
    cp "$extra" "$CAD_NM_DST/manifold-3d/"
  fi
done

# Prove the lean copy is complete: run the actual sandbox runner against it
# using ONLY the bundled node_modules (never the user cache) and require a
# watertight STL.
CAD_SMOKE="$WORK/cad-smoke"
mkdir -p "$CAD_SMOKE/out"
cat > "$CAD_SMOKE/box.mjs" <<'EOF'
const box = new THREE.Mesh(new THREE.BoxGeometry(20, 10, 5));
RESULT = box;
EOF
log "smoke-testing bundled node_modules with run_threejs_sandbox.mjs"
env -u OWZX_THREEJS_SANDBOX_DIR OWZX_THREEJS_NODE_MODULES="$CAD_NM_DST" \
  node "$RES/scripts/cad/run_threejs_sandbox.mjs" \
  --script "$CAD_SMOKE/box.mjs" --out-dir "$CAD_SMOKE/out" \
  --name bundle_smoke --result-json "$CAD_SMOKE/result.json" \
  --timeout-ms 30000 >/dev/null
OWZX_SMOKE_JSON="$CAD_SMOKE/result.json" node --input-type=module -e '
import fs from "node:fs";
const r = JSON.parse(fs.readFileSync(process.env.OWZX_SMOKE_JSON, "utf8"));
if (!r.ok) {
  console.error("Bundled threejs smoke build failed: " + (r.error || "unknown"));
  process.exit(1);
}
const g = r.geometry || {};
if (!g.watertight) {
  console.error("Bundled threejs smoke STL is not watertight: " + JSON.stringify(g));
  process.exit(1);
}
console.log("bundled smoke ok: " + r.engineVersion + ", " +
            g.triangleCount + " triangles, watertight");
'
log "lean node_modules adds $(du -sh "$CAD_NM_DST" | cut -f1) to the bundle"

verify_mac --repair --runtime-cache "$BUILD/mac-runtime-cache" --qt-libs "$QT_LIBS" "$APP"
verify_mac --sign --mode "$MODE" "$APP"
ln -s /Applications "$STAGE/Applications"
log "creating $DMG_PATH"
hdiutil create -volname "EmberSlice$suffix" -srcfolder "$STAGE" -format UDZO "$WORK/staged.dmg" >/dev/null
# Compact the filesystem image before notarization. A direct APFS folder
# image can retain unused space between compressed blocks. Keep all signed
# payloads intact and verify installation from the final image below.
rm -rf "$STAGE"
hdiutil convert "$WORK/staged.dmg" -format UDZO -imagekey zlib-level=9 -o "$WORK/package.dmg" >/dev/null
rm "$WORK/staged.dmg"
if [ "$MODE" = release ]; then
  verify_mac --notarize --mode release "$WORK/package.dmg"
fi
verify_mac "$WORK/package.dmg" --mode "$MODE" --install-to "$WORK/acceptance"
# Publish locally in one exclusive step. Even a concurrent directory or link
# at the destination must fail, never redirect an already verified artifact.
python3 -B -c 'import os, sys; os.link(sys.argv[1], sys.argv[2])' "$WORK/package.dmg" "$DMG_PATH"
log "verified $MODE image: $DMG_PATH"
shasum -a 256 "$DMG_PATH"

#!/bin/bash
# Package an existing Release build. The developer app and user data stay intact.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="$(cd "${1:-build}" && pwd)"
# CMake names the bundle directory after the OWzxSlicer target; the staged
# DMG payload carries the EmberSlice display name.
SOURCE="$BUILD/OWzxSlicer.app/Contents"
UPSTREAM="$ROOT/third_party/OrcaSlicer/resources"
DMG_PATH="$BUILD/EmberSlice-macos-arm64.dmg"
fail() { echo "ERROR: $*" >&2; exit 1; }
log() { echo "[package_mac] $*"; }

for tool in xcrun macdeployqt qmake otool install_name_tool codesign hdiutil python3; do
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
mkdir -p "$RES/data" "$RES/scripts/cad"
cp "$ROOT/src/qml_gui/data/hints.json" "$RES/data/"
cp "$ROOT/scripts/cad/run_build123d_sandbox.py" "$RES/scripts/cad/"
cp "$ROOT/scripts/cad/run_threejs_sandbox.mjs" "$RES/scripts/cad/"

python3 "$ROOT/scripts/verify_mac_bundle.py" --repair --runtime-cache "$BUILD/mac-runtime-cache" --qt-libs "$QT_LIBS" "$APP"

SIGN_ID="${APPLE_SIGNING_IDENTITY:--}"
log "codesigning with identity: $SIGN_ID"
if [ "$SIGN_ID" = "-" ]; then
  codesign --force --deep --sign - "$APP"
else
  codesign --force --deep --sign "$SIGN_ID" --options runtime --timestamp "$APP"
fi
codesign --verify --deep --strict --verbose=1 "$APP" || fail "codesign verification FAILED"

python3 "$ROOT/scripts/verify_mac_bundle.py" "$APP"
ln -s /Applications "$STAGE/Applications"
log "creating $DMG_PATH"
hdiutil create -volname "EmberSlice" -srcfolder "$STAGE" -format UDZO "$WORK/package.dmg" >/dev/null
hdiutil verify "$WORK/package.dmg" >/dev/null
# Installation reads only the verified image. Release this run's staging
# copy before ditto expands another full app, keeping the last good DMG.
rm -rf "$STAGE"
python3 "$ROOT/scripts/verify_mac_bundle.py" "$WORK/package.dmg" --install-to "$WORK/acceptance"
mv "$WORK/package.dmg" "$DMG_PATH"
log "verified $DMG_PATH"

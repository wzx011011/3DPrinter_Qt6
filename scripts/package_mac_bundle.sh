#!/bin/bash
# OWzxSlicer macOS packaging: produce a 100% self-contained, portable Apple
# Silicon .app bundle and a compressed .dmg.
#
# Usage: scripts/package_mac_bundle.sh [build_dir]   # default: build
#
# The bundle is self-contained: every non-system dylib/framework it loads is
# copied into Contents/Frameworks and every load command is rewritten to a
# bundle-relative path (@executable_path/../Frameworks or @loader_path). No
# reference to /opt/homebrew, /usr/local or /Users remains in any Mach-O file.
set -euo pipefail

BUILD="${1:-build}"
APP="$BUILD/OWzxSlicer.app"
BUNDLE_ID="com.owzx.OWzxSlicer"
DMG_NAME="OWzxSlicer-macos-arm64.dmg"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

fail() { echo "ERROR: $*" >&2; exit 1; }
log() { echo "[package_mac] $*"; }

[ -d "$BUILD" ] || fail "build directory not found: $BUILD (run cmake --build first)"
[ -d "$APP" ] || fail "app bundle not found: $APP (build the OWzxSlicer.app target)"

MACDEPLOYQT="$(command -v macdeployqt || true)"
[ -z "$MACDEPLOYQT" ] && MACDEPLOYQT="/opt/homebrew/bin/macdeployqt"
command -v otool >/dev/null || fail "otool not found (need Xcode command-line tools)"
command -v install_name_tool >/dev/null || fail "install_name_tool not found"
command -v codesign >/dev/null || fail "codesign not found"
command -v hdiutil >/dev/null || fail "hdiutil not found"

# ── 1. Build the app target if the binary is missing ──────────────────────
if [ ! -f "$APP/Contents/MacOS/OWzxSlicer" ]; then
  log "building OWzxSlicer.app target"
  cmake --build "$BUILD" --target OWzxSlicer --parallel
fi

# ── 2. macdeployqt: copy Qt frameworks + Qt plugins into the bundle ──────
log "running macdeployqt"
"$MACDEPLOYQT" "$APP" -always-overwrite || true

# The QML engine resolves the OWzx module + QtQuick plugins from disk (the
# module is NO_PLUGIN, embedded qrc is empty in the bundle). Preserve the
# proven on-disk deployment layout under Contents/MacOS, then register it via
# qt.conf. macdeployqt never copies QML plugins referenced only by qmldir.
QML_MODULES=(QtQuick QtQuickControls2 QtQuickTemplates2 QtQuick.Layouts
             QtQuick.Window QtQuick.Templates QtQuick.Dialogs QtQuick.Effects
             QtQuick.Shapes QtQuick.Pdf QtQuick.VectorImage QtMultimedia
             Qtlabs labs)
rm -rf "$APP/Contents/MacOS/qml" "$APP/Contents/MacOS/qtqml"
mkdir -p "$APP/Contents/MacOS/qml/OWzx" "$APP/Contents/MacOS/qtqml"
[ -d "$BUILD/OWzx" ] && cp -R "$BUILD/OWzx/." "$APP/Contents/MacOS/qml/OWzx/"
chmod -R u+rw "$APP/Contents/MacOS/qml/OWzx" 2>/dev/null || true
for mod in "${QML_MODULES[@]}"; do
  if [ -d "/opt/homebrew/share/qt/qml/$mod" ]; then
    cp -RL "/opt/homebrew/share/qt/qml/$mod" "$APP/Contents/MacOS/qtqml/$mod"
  elif [ -d "/usr/local/share/qt/qml/$mod" ]; then
    cp -RL "/usr/local/share/qt/qml/$mod" "$APP/Contents/MacOS/qtqml/$mod"
  fi
done
for conf in qtquickcontrols2.conf; do
  for base in /opt/homebrew/share/qt/qml /usr/local/share/qt/qml; do
    [ -f "$base/$conf" ] && cp "$base/$conf" "$APP/Contents/MacOS/qtqml/" && break
  done
done
# Strip the qrc-prefer line from the OWzx qmldir (bundle qrc is empty).
if [ -f "$APP/Contents/MacOS/qml/OWzx/qmldir" ]; then
  sed -i '' '/prefer :\/qml\/OWzx\//d' "$APP/Contents/MacOS/qml/OWzx/qmldir" || true
fi
cat > "$APP/Contents/MacOS/qt.conf" <<'CONF'
[Paths]
Qml2Imports = qtqml
CONF

# ── 3. Bundle runtime assets inside Contents/Resources ────────────────────
RES="$APP/Contents/Resources"
mkdir -p "$RES"
log "bundling runtime assets into Contents/Resources"

# All six compiled translation catalogs (also embedded via qrc; shipped
# externally so translators/tools can inspect and so runtime path probing
# has a disk copy beside the app).
for qm in en zh_CN ja ko de fr; do
  found=""
  for src in "$BUILD/$qm.qm" "$ROOT/i18n/$qm.qm"; do
    [ -f "$src" ] && { found="$src"; break; }
  done
  if [ -n "$found" ]; then
    cp "$found" "$RES/$qm.qm"
  else
    # Compile from the .ts when no .qm exists yet (no full C++ build here).
    LRELEASE="$(command -v lrelease || true)"
    [ -z "$LRELEASE" ] && LRELEASE="/opt/homebrew/opt/qt/bin/lrelease"
    if [ -x "$LRELEASE" ] && [ -f "$ROOT/i18n/$qm.ts" ]; then
      "$LRELEASE" "$ROOT/i18n/$qm.ts" -qm "$RES/$qm.qm" >/dev/null
    elif [ -f "$ROOT/i18n/$qm.ts" ]; then
      cp "$ROOT/i18n/$qm.ts" "$RES/$qm.ts"
    fi
  fi
done

# Built-in presets, displacement textures, engine info and handy models.
UPSTREAM="$ROOT/third_party/OrcaSlicer/resources"
copy_tree() {
  local src="$1" dest="$2"
  if [ -d "$src" ]; then
    mkdir -p "$(dirname "$dest")"
    rm -rf "$dest"
    cp -R "$src" "$dest"
  fi
}
copy_tree "$UPSTREAM/profiles" "$RES/profiles"
copy_tree "$UPSTREAM/textures" "$RES/textures"
copy_tree "$UPSTREAM/info" "$RES/info"
copy_tree "$UPSTREAM/handy_models" "$RES/handy_models"
# CMake already stages info/ and handy_models/ beside the exe on build hosts.
for rel in info handy_models profiles textures; do
  [ -d "$RES/$rel" ] || copy_tree "$BUILD/resources/$rel" "$RES/$rel"
done
# hints.json is embedded at :/qml/data/hints.json; ship a disk copy too.
if [ -f "$ROOT/src/qml_gui/data/hints.json" ]; then
  mkdir -p "$RES/data"
  cp "$ROOT/src/qml_gui/data/hints.json" "$RES/data/hints.json"
fi

# CLI companion binary into Contents/MacOS.
for cli in "$BUILD/owzx-cli" "$BUILD/owzx_cli"; do
  if [ -f "$cli" ]; then
    cp "$cli" "$APP/Contents/MacOS/owzx-cli"
    chmod +x "$APP/Contents/MacOS/owzx-cli"
    break
  fi
done

# ── 4. Recursive non-system dylib/framework closure walker ───────────────
# Copy every /opt/homebrew/... or /usr/local/... dependency into
# Contents/Frameworks and rewrite every load command + LC_ID_DYLIB so the
# bundle is portable. libomp is deduplicated to a single Frameworks copy.
log "rewriting external dylib/framework references into the bundle"
FW="$APP/Contents/Frameworks"
mkdir -p "$FW"

# Framework symlink repair helper (cp -RL / deployment can flatten these).
repair_framework_symlinks() {
  local fw="$1" base
  [ -d "$fw" ] || return 0
  base="$(basename "$fw")"
  if [ -f "$fw/Versions/A/$base" ]; then
    [ -e "$fw/Versions/Current" ] || ln -s A "$fw/Versions/Current"
    [ -e "$fw/$base" ] || ln -s "Versions/Current/$base" "$fw/$base"
    [ -d "$fw/Versions/A/Resources" ] && [ ! -e "$fw/Resources" ] && \
      ln -s Versions/Current/Resources "$fw/Resources" || true
  fi
}
find "$FW" -maxdepth 2 -name '*.framework' -type d 2>/dev/null | while read -r fw; do
  repair_framework_symlinks "$fw"
done

# Normalize libomp: macdeployqt may copy it; ensure exactly one canonical copy.
LIBOMP="$FW/libomp.dylib"
if [ ! -f "$LIBOMP" ]; then
  for candidate in /opt/homebrew/opt/libomp/lib/libomp.dylib \
                   /usr/local/opt/libomp/lib/libomp.dylib; do
    [ -f "$candidate" ] && { cp -L "$candidate" "$LIBOMP"; break; }
  done
fi
if [ -f "$LIBOMP" ]; then
  chmod u+w "$LIBOMP" 2>/dev/null || true
  install_name_tool -id "@executable_path/../Frameworks/libomp.dylib" "$LIBOMP" 2>/dev/null || true
fi

# Helper: given a binary, return its bundle-relative install-name target for a
# given dependency basename. Binaries in Frameworks use @loader_path; others
# (MacOS, plugins) use @executable_path/../Frameworks.
rel_target() {
  local binary="$1" name="$2"
  case "$binary" in
    "$FW"/*) echo "@loader_path/$name" ;;
    *)       echo "@executable_path/../Frameworks/$name" ;;
  esac
}

# Collect all Mach-O files in the bundle.
macho_files() {
  find "$APP" -type f \( -name '*.dylib' -o -name '*.so' -o -perm -u+x \) \
    2>/dev/null | while read -r f; do
    file "$f" 2>/dev/null | grep -q 'Mach-O' && echo "$f"
  done
  # Framework version binaries may not carry +x in every layout.
  find "$FW" -path '*/Versions/A/*' -type f 2>/dev/null | while read -r f; do
    file "$f" 2>/dev/null | grep -q 'Mach-O' && echo "$f"
  done
}

# Walk the closure. Each iteration copies newly discovered external deps;
# repeat until no new file is copied (bounded to avoid pathological loops).
for pass in 1 2 3 4 5 6; do
  copied=0
  while IFS= read -r bin; do
    [ -n "$bin" ] || continue
    chmod u+w "$bin" 2>/dev/null || true
    # Parse otool -L: lines look like "\t/path/to/lib.dylib (compatibility ...)"
    while IFS= read -r dep; do
      [ -n "$dep" ] || continue
      case "$dep" in
        /opt/homebrew/*|/usr/local/*) ;;
        *) continue ;;
      esac
      # Resolve the real file (dereference Homebrew opt symlinks).
      real="$(cd "$(dirname "$dep")" 2>/dev/null && pwd)/$(basename "$dep")"
      [ -f "$real" ] || continue

      if [[ "$dep" == *.framework/* ]]; then
        # Framework-style dependency: copy the whole .framework bundle.
        fwname="$(echo "$dep" | sed -E 's#.*/([^/]+\.framework)/.*#\1#')"
        destfw="$FW/$fwname"
        newname="$fwname/$(basename "$dep")"
        if [ ! -e "$destfw/Versions/A/$(basename "$dep")" ]; then
          rm -rf "$destfw"
          cp -R "$(echo "$dep" | sed -E "s#(.*$fwname).*#\1#")" "$destfw"
          repair_framework_symlinks "$destfw"
          copied=$((copied + 1))
        fi
      else
        # Plain dylib: unify libomp variants onto the deduplicated copy.
        bname="$(basename "$dep")"
        if [[ "$bname" == libomp* ]]; then
          [ -f "$LIBOMP" ] || { cp -L "$real" "$LIBOMP"; copied=$((copied + 1)); }
          newname="libomp.dylib"
        else
          newname="$bname"
          if [ ! -e "$FW/$newname" ]; then
            cp -L "$real" "$FW/$newname"
            chmod u+w "$FW/$newname" 2>/dev/null || true
            install_name_tool -id "@executable_path/../Frameworks/$newname" \
              "$FW/$newname" 2>/dev/null || true
            copied=$((copied + 1))
          fi
        fi
      fi

      target="$(rel_target "$bin" "$newname")"
      # Rewrite every load command for this dependency (can appear multiple times).
      while install_name_tool -change "$dep" "$target" "$bin" 2>/dev/null; do :; done
    done < <(otool -L "$bin" 2>/dev/null | tail -n +2 | \
             sed -E 's/^[[:space:]]*([^[:space:]]+).*/\1/' | grep -E '^/(opt/homebrew|usr/local)/' || true)
  done < <(macho_files | sort -u)
  [ "$copied" -eq 0 ] && break
done

# ── 5. Strict portability gate ────────────────────────────────────────────
log "verifying portability (no /opt/homebrew, /usr/local or /Users references)"
portability_failed=0
while IFS= read -r bin; do
  [ -n "$bin" ] || continue
  bad_refs="$(otool -L "$bin" 2>/dev/null | grep -E '/opt/homebrew/|/usr/local/|/Users/' || true)"
  if [ -n "$bad_refs" ]; then
    echo "NON-PORTABLE reference in $bin:" >&2
    echo "$bad_refs" >&2
    portability_failed=1
  fi
done < <(macho_files | sort -u)
[ "$portability_failed" -ne 0 ] && fail "portability verification FAILED"
log "portability OK"

# ── 6. Info.plist document types ──────────────────────────────────────────
log "registering CFBundleDocumentTypes in Info.plist"
/usr/libexec/PlistBuddy -c "Delete :CFBundleDocumentTypes" "$APP/Contents/Info.plist" 2>/dev/null || true
/usr/libexec/PlistBuddy -c "Add :CFBundleDocumentTypes array" "$APP/Contents/Info.plist"
# Build the array in reverse so the final order matches EXT_LIST.
EXT_LIST=(3mf stl obj step stp gcode)
for i in $(seq $((${#EXT_LIST[@]} - 1)) -1 0); do
  ext="${EXT_LIST[$i]}"
  /usr/libexec/PlistBuddy -c "Add :CFBundleDocumentTypes:0 dict" "$APP/Contents/Info.plist"
  /usr/libexec/PlistBuddy -c "Add :CFBundleDocumentTypes:0:CFBundleTypeName string ${ext} file" "$APP/Contents/Info.plist"
  /usr/libexec/PlistBuddy -c "Add :CFBundleDocumentTypes:0:CFBundleTypeRole string Viewer" "$APP/Contents/Info.plist"
  /usr/libexec/PlistBuddy -c "Add :CFBundleDocumentTypes:0:LSHandlerRank string Owner" "$APP/Contents/Info.plist"
  /usr/libexec/PlistBuddy -c "Add :CFBundleDocumentTypes:0:CFBundleTypeExtensions array" "$APP/Contents/Info.plist"
  /usr/libexec/PlistBuddy -c "Add :CFBundleDocumentTypes:0:CFBundleTypeExtensions:0 string ${ext}" "$APP/Contents/Info.plist"
done

# ── 7. Codesign ───────────────────────────────────────────────────────────
SIGN_ID="${APPLE_SIGNING_IDENTITY:--}"
log "codesigning with identity: $SIGN_ID"
if [ "$SIGN_ID" = "-" ]; then
  codesign --force --deep --sign - "$APP"
else
  codesign --force --deep --sign "$SIGN_ID" --options runtime --timestamp "$APP"
fi
codesign --verify --deep --strict --verbose=1 "$APP" || fail "codesign verification FAILED"

# ── 8. Create the compressed .dmg with an /Applications symlink ───────────
DMG_PATH="$BUILD/$DMG_NAME"
STAGE="$(mktemp -d "${TMPDIR:-/tmp}/owzx_dmg.XXXXXX")"
trap 'rm -rf "$STAGE"' EXIT
cp -R "$APP" "$STAGE/"
ln -s /Applications "$STAGE/Applications"
rm -f "$DMG_PATH"
log "creating $DMG_PATH"
hdiutil create -volname "OWzxSlicer" -srcfolder "$STAGE" -ov -format UDZO "$DMG_PATH" >/dev/null
[ -f "$DMG_PATH" ] || fail "DMG creation FAILED"

log "SUCCESS: $APP (self-contained) and $DMG_PATH"

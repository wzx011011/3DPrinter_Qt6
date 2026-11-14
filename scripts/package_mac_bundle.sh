#!/bin/bash
# OWzx macOS bundle packaging (2026-11-11).
# Usage: scripts/package_mac_bundle.sh [build_dir]
# 1. ninja build (bundle target)  2. macdeployqt  3. QML module tree into
# Resources + import-path registration  4. libomp de-dup (Homebrew openblas
# drags libomp; two instances abort at startup)  5. ad-hoc codesign.
set -e
BUILD=${1:-/Users/maccree/wzx/ai/3DPrinter_Qt6/build-mac}
APP="$BUILD/OWzxSlicer.app"

ninja -C "$BUILD" "OWzxSlicer.app/Contents/MacOS/OWzxSlicer"
/opt/homebrew/bin/macdeployqt "$APP" || true

# libomp de-dup: openblas pulls /opt/homebrew/opt/libomp; macdeployqt copies
# it into Frameworks, and two loaded libomp instances abort at startup.
# Point every reference back at the Homebrew original and drop the copy.
rm -rf "$APP/Contents/Resources/qml"
for f in "$APP"/Contents/Frameworks/*.dylib "$APP/Contents/MacOS/OWzxSlicer"; do
  otool -L "$f" 2>/dev/null | grep -q "@executable_path/../Frameworks/libomp.dylib" && \
    install_name_tool -change "@executable_path/../Frameworks/libomp.dylib" \
      "/opt/homebrew/opt/libomp/lib/libomp.dylib" "$f"
done

# QML module tree: the engine resolves the OWzx module from DISK (build dir
# layout), not from qrc — copy it beside the executable and register the
# import path through qt.conf.
rm -rf "$APP/Contents/MacOS/qml"
mkdir -p "$APP/Contents/MacOS/qml/OWzx"
cp -R "$BUILD/OWzx/" "$APP/Contents/MacOS/qml/OWzx/"
chmod -R u+rw "$APP/Contents/MacOS/qml/OWzx"
# Deploy the Qt QML plugin tree (QtQuick/Controls/... plugin dylibs) from
# Homebrew's qtdeclarative share dir beside the OWzx module — the engine
# imports QtQuick.Controls from disk (macdeployqt only walks linked
# libraries, not QML plugins referenced by qmldir).
rm -rf "$APP/Contents/MacOS/qtqml"
mkdir -p "$APP/Contents/MacOS/qtqml"
# Deploy ONLY the QML plugin dirs the app actually imports (QtTest/controls
# test subdirs carry static archives codesign can't handle), and retarget
# every copied dylib's Qt framework references to the SAME frameworks the
# main executable links (Homebrew qtbase 6.12.0_2) — the qtdeclarative
# share-dir plugins link qtbase 6.12.0_1, and two Qt binary sets in one
# process abort with "Cannot move to target thread".
for qmlmod in QtQuick QtQuickControls2 QtQuickTemplates2 QtQuick.Layouts QtQuick.Window QtQuick.Templates QtQuick.Dialogs QtQuick.Effects QtQuick.Shapes QtQuick.Pdf QtQuick.VectorImage QtMultimedia Qtlabs labs; do
  [ -d "/opt/homebrew/share/qt/qml/$qmlmod" ] && cp -RL "/opt/homebrew/share/qt/qml/$qmlmod" "$APP/Contents/MacOS/qtqml/$qmlmod"
done
[ -f "/opt/homebrew/share/qt/qml/qtquickcontrols2.conf" ] && cp "/opt/homebrew/share/qt/qml/qtquickcontrols2.conf" "$APP/Contents/MacOS/qtqml/" 2>/dev/null || true

# Rebuild the standard .framework top-level symlinks that cp -RL flattens
# (codesign --deep requires <bin>/ and Resources/ symlinks at the framework
# root; without them the bundle is "unrecognized, invalid, or unsuitable").
find "$APP/Contents/MacOS/qtqml" -name "*.framework" -type d | while read -r fwd; do
  base=$(basename "$fwd")
  if [ -e "$fwd/Versions/A/$base" ] && [ ! -e "$fwd/$base" ]; then
    ln -s "Versions/Current/$base" "$fwd/$base"
    [ -d "$fwd/Versions/A/Resources" ] && ln -s "Versions/Current/Resources" "$fwd/Resources"
    [ -d "$fwd/Versions/A/Headers" ] && ln -s "Versions/Current/Headers" "$fwd/Headers"
  fi
done
# Same for the Frameworks copies made by the missing-framework top-up below.
find "$APP/Contents/Frameworks" -maxdepth 1 -name "*.framework" -type d | while read -r fwd; do
  base=$(basename "$fwd")
  if [ -e "$fwd/Versions/A/$base" ] && [ ! -e "$fwd/$base" ]; then
    ln -s "Versions/Current/$base" "$fwd/$base"
    [ -d "$fwd/Versions/A/Resources" ] && ln -s "Versions/Current/Resources" "$fwd/Resources"
    [ -d "$fwd/Versions/A/Headers" ] && ln -s "Versions/Current/Headers" "$fwd/Headers"
  fi
done
# Retarget Qt framework references INTO the bundle frameworks only when the
# main executable itself links that way. On the Homebrew layout the main exe
# references Cellar/opt paths (qtbase 6.12.0_2, qtdeclarative 6.12.0_1) —
# pointing the qtqml plugins at macdeployqt's framework COPIES instead would
# put two Qt binary sets in one process (objc duplicate-class + "Cannot move
# to target thread" fatal). macdeployqt also COPIES every Homebrew Qt
# framework into Contents/Frameworks; delete those copies so only the opt
# originals load, and keep plugin references on their absolute opt paths.
QT_FW_COPIED="$APP/Contents/Frameworks"
for fwdir in "$QT_FW_COPIED"/Qt*.framework; do
  [ -e "$fwdir" ] && rm -rf "$fwdir"
done
rm -f "$QT_FW_COPIED"/libQt*.dylib 2>/dev/null

# The qmldir's "prefer :/qml/OWzx/" would redirect module resolution to the
# embedded qrc — the bundle exe's qrc is EMPTY (the module was designed to
# load from the build-dir disk tree). Strip the prefer line so the on-disk
# qmldir is used as-is.
sed -i '' '/prefer :\/qml\/OWzx\//d' "$APP/Contents/MacOS/qml/OWzx/qmldir"
# qt.conf relative to Contents/MacOS: point Qml2Imports at the deployed Qt
# QML plugin tree.
cat > "$APP/Contents/MacOS/qt.conf" <<CONF
[Paths]
Qml2Imports = qtqml
CONF


# ── 最终修复（codesign 前必跑）─────────────────────────────────────
# 1) libomp 去重：openblas → libomp（Homebrew opt），macdeployqt 会把
#    libomp.dylib 复制进 Frameworks；两个 libomp 实例同进程启动即 abort。
#    引用指回 opt 原件并删副本。
if [ -e "$APP/Contents/Frameworks/libomp.dylib" ]; then
  for f in $(find "$APP/Contents" -name "*.dylib" -o -name "OWzxSlicer" 2>/dev/null); do
    otool -L "$f" 2>/dev/null | grep -q "@executable_path/../Frameworks/libomp.dylib" && \
      install_name_tool -change "@executable_path/../Frameworks/libomp.dylib" \
        "/opt/homebrew/opt/libomp/lib/libomp.dylib" "$f" 2>/dev/null
  done
  rm -f "$APP/Contents/Frameworks/libomp.dylib"
fi
# 2) 缺失框架补齐：主 exe 每条 @executable_path/../Frameworks/<fw> 引用
#    必须有实体；缺的从 /opt/homebrew/lib 复制（解引用）。
while read fw; do
  rel="${fw#@executable_path/../Frameworks/}"
  if [ ! -e "$APP/Contents/Frameworks/$rel" ]; then
    mkdir -p "$(dirname "$APP/Contents/Frameworks/$rel")"
    cp -RL "/opt/homebrew/lib/$rel" "$APP/Contents/Frameworks/$rel" 2>/dev/null
  fi
done < <(otool -L "$APP/Contents/MacOS/OWzxSlicer" | awk '$1 ~ /@executable_path\/..\/Frameworks\// {print $1}')

codesign --force --deep -s - "$APP"
codesign --verify "$APP"
echo "✅ bundle packaged: $APP"

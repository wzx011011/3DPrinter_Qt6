# i18n Translation Workflow

This document describes how internationalization (i18n) works in OWzx Slicer and the workflow for keeping translations up to date.

## Overview

OWzx Slicer uses Qt Linguist for i18n. User-visible strings are wrapped in `qsTr()` in QML and `tr()` in C++. The translation source files (`.ts`) live in `i18n/`, one per locale: `zh_CN`, `en`, `ja`, `ko`, `de`, `fr`.

## The Workflow

### 1. Mark strings for translation
- QML: `qsTr("Add Pause")`.
- C++: `tr("...")` for QObject-derived classes.

### 2. Extract strings (lupdate)
After adding/changing `qsTr` strings, refresh the `.ts` files:
```bash
lupdate src -ts i18n/zh_CN.ts -no-obsolete
```

Scan the whole `src/` tree, not only `src/qml_gui`: C++ `tr()` strings in
`src/core/**` (EditorViewModel, ProjectService, CalibrationService, ...)
live in the same `.ts` files, and a `src/qml_gui`-only scan with
`-no-obsolete` silently deletes their translations (observed 2026-12-08:
the qml_gui-only pass dropped finished core strings such as
CalibrationService "Input Shaping Frequency"; recovery required
re-running the full-`src` scan from the previous file version). Run the
command per locale file you actually intend to refresh; do not rewrite
other locales' dictionaries as a side effect of a one-locale change.
- New strings appear as `type="unfinished"`.
- `-no-obsolete` removes strings that no longer exist in the source.

**Rule: each phase that touches `qsTr` strings MUST run lupdate to refresh the `.ts` files.** This prevents the coverage from silently rotting back to 0% finished.

### 3. Translate
Open the `.ts` file in Qt Linguist GUI (or edit the XML directly) and fill in translations. Mark as finished (remove `type="unfinished"`).

### 4. Compile (lrelease)
`lrelease` compiles `.ts` → `.qm` (binary). This is wired into the CMake build via `qt_add_translations` — the build produces `.qm` files automatically. No manual step needed.

Use the Qt tools matching the active build. For a single-locale check, write the binary to a separate filename under the existing build directory:

```sh
lrelease i18n/en.ts -qm build/i18n-check-en.qm
python3 scripts/i18n_audit.py --locale en --strict
```

Choose the actual locale, interpreter and Qt tool path on the host. Use `--lupdate` if needed. Inspect all affected locales when source text changes. The audit scans the full source tree and compares context and source text. The optional `--sync` rewrites the catalog, so use it only for intended updates and inspect the diff.

## Acceptance

Report missing and unfinished entries, duplicate warnings and untranslated text per locale on the current revision. Check placeholders, plural forms, accelerators, truncation and language switching in the affected UI. Source-language fallback in zh_CN needs a separate check for untranslated non-Chinese text. Automated counts alone cannot establish natural wording.

## Adding a New Language

1. Create `i18n/<locale>.ts` (copy structure from an existing one).
2. Add to `TS_FILES` in `CMakeLists.txt` `qt_add_translations`.
3. Run lupdate + translate.

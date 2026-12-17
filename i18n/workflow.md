# i18n Translation Workflow

This document describes how internationalization (i18n) works in OWzx Slicer and the workflow for keeping translations up to date.

## Overview

OWzx Slicer uses Qt Linguist for i18n. User-visible strings are wrapped in `qsTr()` in QML and `tr()` in C++. The translation source files (`.ts`) live in `i18n/`, one per locale: `zh_CN`, `en`, `ja`, `ko`, `de`, `fr`.

## The Workflow

### 1. Mark strings for translation
- QML: `qsTr("Add Pause")`.
- C++: `tr("...")` for QObject-derived classes.
- Daily tips use the complete `text` value from `src/qml_gui/data/hints.json`
  in the `DailyTips` context. Keep the title and body together, including
  the newline and rich-text tags. Edit the JSON as the sole source.

### 2. Extract strings (lupdate)
Run the audit tool from the repository root after changing QML, C++ or
daily tips. Choose the locale you intend to update. For example, to refresh
the existing English catalog, run

```bash
python3 scripts/i18n_audit.py --locale en --sync
```

Both sync and strict audit pass the full `src/` tree and temporary
`QT_TRANSLATE_NOOP` entries generated from the JSON to Qt's `lupdate`.
Running `lupdate src` alone misses daily tips. Scanning only QML also
misses C++ translations. Either partial scan with `-no-obsolete` can
delete valid translations.

Sync rewrites the selected catalog, removes obsolete entries and marks
new messages as `type="unfinished"`. Exit code 1 means translations still
need work. Review the diff before committing. For a read-only check, run
`python3 scripts/i18n_audit.py --locale en --strict`.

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

Report missing and unfinished entries, duplicate warnings and untranslated text per locale on the current revision. Check placeholders, plural forms, accelerators, truncation and language switching in the affected UI. Run `--locale zh_CN --strict` alongside the other five catalogs. For Chinese source text, symbols and single letters, missing entries and empty unfinished Qt entries use the source text. The audit reports this fallback count separately. Labels with two consecutive Latin letters and no Chinese characters need explicit translations, even when a brand or unit stays unchanged. Review mixed-language labels manually. Strict mode checks repeated Qt placeholders and permits reordering. Explicitly blank finished entries and nonempty unfinished entries fail in all catalogs. Automated counts alone cannot establish natural wording.

## Adding a New Language

1. Create `i18n/<locale>.ts` (copy structure from an existing one).
2. Add to `TS_FILES` in `CMakeLists.txt` `qt_add_translations`.
3. Run the sync command for the new locale, translate and run strict audit.

## Dynamic slicer parameters

The option model preserves schema keys, serialized enum values and user-defined
names across language changes. English labels come from the schema. Chinese
labels use the existing key tables. For German, French, Japanese and Korean,
CMake converts the pinned OrcaSlicer PO catalogs with Qt Linguist's `lconvert`
and embeds them under `:/option_i18n`. ConfigViewModel loads one catalog on
demand for option display only. Missing entries fall back to schema text.

The TS audit covers application strings. Check dynamic labels separately with
`QmlInteractiveUiTests translatedWorkflowAndAiGuide previewPlateSwitchRendersActiveResult`
after updating upstream catalogs or parameter display logic.

#!/usr/bin/env python3
"""i18n audit / sync tool for OWzxSlicer.

Uses Qt's lupdate (the same extractor that populates the .ts files) to obtain
the canonical source strings and their contexts, then compares them against a
target locale .ts file. This avoids the context/source mismatches that ad-hoc
regex scanning produces (QML filename vs C++ class name contexts, escaped
newlines, disambiguation, etc.).

Usage:
  python3 scripts/i18n_audit.py [--locale en] [--ts i18n/en.ts] [--strict]
  python3 scripts/i18n_audit.py --sync --locale en --ts i18n/en.ts

Exit codes:
  0  no problems (or --sync applied with no missing translations)
  1  missing, unfinished, untranslated or mismatched placeholders (strict mode)
  2  tooling / usage error
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

SRC_DIR = Path("src")
DEFAULT_TS = Path("i18n/en.ts")
DEFAULT_LUPDATE = "/opt/homebrew/opt/qt/bin/lupdate"
HINTS_PATH = Path("qml_gui/data/hints.json")

# CJK ideographs / kana / hangul that indicate a source or translation is
# still in an East-Asian language rather than the target locale.
IDEOGRAPH = re.compile(
    r"[\u3400-\u4dbf\u4e00-\u9fff\uf900-\ufaff\u3040-\u30ff\uac00-\ud7a3]")


def has_cjk(text: str) -> bool:
    return bool(text and IDEOGRAPH.search(text))


def is_untranslated(locale: str, source: str, trans: str | None) -> bool:
    """True when a CJK source string was left in a non-target state.

    en/de/fr must not contain CJK ideographs at all. Japanese legitimately
    uses kanji/kana and Korean uses Hangul, so for those locales the check is
    that the translation exists and is not a verbatim copy of the Chinese
    source text.
    """
    if not trans or not trans.strip():
        return True
    if locale in ("ja", "ko"):
        # Japanese shares kanji with Chinese; Korean text uses Hangul. A
        # non-empty translation is accepted (a verbatim CJK copy is often the
        # correct Japanese rendering, e.g. 最大 -> 最大).
        return False
    if trans.strip() == source.strip():
        return True
    return has_cjk(trans)


def find_lupdate(explicit: str | None) -> str | None:
    candidates = [explicit, DEFAULT_LUPDATE, shutil.which("lupdate"),
                  shutil.which("lupdate-qt6")]
    for c in candidates:
        if c and Path(c).is_file() and os.access(c, os.X_OK):
            return c
    return None


def read_daily_tips(path: Path) -> list[str]:
    entries = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(entries, list) or not entries:
        raise ValueError("expected a non-empty array of hints")
    texts = []
    for i, entry in enumerate(entries):
        text = entry.get("text") if isinstance(entry, dict) else None
        if not isinstance(text, str) or not text.strip():
            raise ValueError(f"hint {i + 1} needs a non-empty text string")
        texts.append(text)
    return texts


def generate_source_ts(lupdate: str, src_dir: Path, out_path: Path) -> bool:
    cmd = [lupdate, str(src_dir)]
    hints = src_dir / HINTS_PATH
    texts = []
    if hints.exists():
        try:
            texts = read_daily_tips(hints)
        except (OSError, ValueError) as exc:
            print(f"error: {hints}: {exc}", file=sys.stderr)
            return False
        # lupdate does not scan JSON. Keep each complete runtime lookup key
        # in one C++ literal, including the title, newline and rich text.
        cpp = out_path.with_name("daily_tips.cpp")
        cpp.write_text("".join(
            f'QT_TRANSLATE_NOOP("DailyTips", {json.dumps(text, ensure_ascii=False)})\n'
            for text in texts), encoding="utf-8")
        cmd.append(str(cpp))
    cmd.extend(["-ts", str(out_path), "-no-obsolete"])
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True)
    if proc.returncode != 0:
        print(proc.stdout, file=sys.stderr)
        return False
    if texts:
        extracted = load_ts_messages(out_path)
        if any(("DailyTips", text) not in extracted for text in texts):
            print(f"error: lupdate did not preserve all text from {hints}", file=sys.stderr)
            return False
    return True


def load_ts_messages(ts_path: Path) -> dict:
    """Return {(context, source): (translation_text_or_None, unfinished)}."""
    root = ET.parse(ts_path).getroot()
    out = {}
    for ctx in root.findall("context"):
        name_el = ctx.find("name")
        cname = name_el.text if name_el is not None else ""
        for msg in ctx.findall("message"):
            source_el = msg.find("source")
            if source_el is None:
                continue
            source = source_el.text or ""
            trans_el = msg.find("translation")
            trans = trans_el.text if trans_el is not None else None
            unfinished = trans_el is not None and trans_el.get("type") == "unfinished"
            out[(cname, source)] = (trans, unfinished)
    return out


def run_audit(locale: str, ts_path: Path, source_ts: Path, strict: bool) -> int:
    source_messages = load_ts_messages(source_ts)
    ts_messages = load_ts_messages(ts_path)

    missing, unfinished, cjk_untranslated, mismatched = [], [], [], []
    placeholders = re.compile(r"%(?:L?[1-9][0-9]?|L?n)")
    fallbacks = 0
    for key in sorted(source_messages):
        source = key[1]
        if not source.strip():
            continue
        trans, is_unf = ts_messages.get(key, (None, False))
        if locale == "zh_CN" and (key not in ts_messages or (is_unf and not trans)):
            # Chinese is the source language. Require a decision for English
            # labels (including acronyms), but allow symbols and Chinese text.
            if re.search(r"[\u3400-\u9fff]", source) or not re.search(r"[A-Za-z]{2}", source):
                fallbacks += 1
                continue
        if key not in ts_messages:
            missing.append(key)
            continue
        if is_unf or not trans or not trans.strip():
            unfinished.append(key)
        elif sorted(placeholders.findall(source)) != sorted(placeholders.findall(trans)):
            mismatched.append(key)
        elif locale != "zh_CN" and has_cjk(source) and is_untranslated(locale, source, trans):
            cjk_untranslated.append(key)

    if fallbacks:
        print(f"[{locale}] {fallbacks} source-language fallback(s)")
    problems = len(mismatched)
    for cname, src in mismatched:
        print(f"  PLACEHOLDER-MISMATCH [{cname}] {src!r}")
    if missing:
        problems += len(missing)
        print(f"[{locale}] {len(missing)} source string(s) missing from {ts_path}:")
        for cname, src in missing:
            print(f"  MISSING [{cname}] {src!r}")
    if unfinished:
        problems += len(unfinished)
        print(f"[{locale}] {len(unfinished)} unfinished translation(s) in {ts_path}:")
        for cname, src in unfinished:
            print(f"  UNFINISHED [{cname}] {src!r}")
    if cjk_untranslated:
        problems += len(cjk_untranslated)
        print(f"[{locale}] {len(cjk_untranslated)} CJK string(s) not translated to {locale}:")
        for cname, src in cjk_untranslated:
            print(f"  CJK-UNTRANSLATED [{cname}] {src!r}")

    source_keys = set(source_messages)
    stale = [k for k in ts_messages if k not in source_keys]
    if stale:
        print(f"[{locale}] {len(stale)} translation(s) in {ts_path} no longer in src/ (informational)")

    if problems:
        print(f"\n[{locale}] {problems} problem(s) found"
              + (" (STRICT: exit 1)" if strict else " (non-strict)"))
        return 1 if strict else 0
    print(f"[{locale}] OK: {len(source_messages)} source strings covered, "
          f"0 missing, 0 unfinished, 0 untranslated CJK.")
    return 0


def sync_ts(locale: str, ts_path: Path, source_ts: Path, src_dir: Path = SRC_DIR) -> int:
    """Merge existing translations into a fresh lupdate .ts, writing ts_path."""
    tree = ET.parse(source_ts)
    root = tree.getroot()
    existing = load_ts_messages(ts_path)
    root.set("language", ET.parse(ts_path).getroot().get("language") or locale)

    written = reused = missing = 0
    for ctx in root.findall("context"):
        name_el = ctx.find("name")
        cname = name_el.text if name_el is not None else ""
        for msg in list(ctx.findall("message")):
            if cname == "DailyTips":
                for location in msg.findall("location"):
                    if Path(location.get("filename", "")).name == "daily_tips.cpp":
                        location.set("filename", Path(os.path.relpath(
                            src_dir / HINTS_PATH, ts_path.parent)).as_posix())
                        location.attrib.pop("line", None)
            source_el = msg.find("source")
            if source_el is None:
                continue
            source = source_el.text or ""
            key = (cname, source)
            trans_el = msg.find("translation")
            if trans_el is None:
                trans_el = ET.SubElement(msg, "translation")
            if (key in existing and existing[key][0] is not None
                    and not existing[key][1] and existing[key][0].strip()):
                trans_el.text = existing[key][0]
                if "type" in trans_el.attrib:
                    del trans_el.attrib["type"]
                reused += 1
            else:
                trans_el.text = ""
                trans_el.set("type", "unfinished")
                missing += 1
            written += 1

    ts_path.parent.mkdir(parents=True, exist_ok=True)
    ET.indent(tree, space="    ")
    tree.write(ts_path, encoding="utf-8", xml_declaration=True)
    print(f"[{locale}] sync: {written} total, {reused} reused, {missing} still unfinished")
    return 0 if missing == 0 else 1


def main() -> int:
    ap = argparse.ArgumentParser(description="Audit/sync OWzxSlicer i18n .ts files")
    ap.add_argument("--locale", default="en", help="locale code (default: en)")
    ap.add_argument("--ts", default=None,
                    help="path to .ts file (default: i18n/<locale>.ts)")
    ap.add_argument("--src", default=str(SRC_DIR), help="source tree to scan")
    ap.add_argument("--lupdate", default=None, help="path to lupdate binary")
    ap.add_argument("--strict", action="store_true",
                    help="exit 1 when problems are found")
    ap.add_argument("--sync", action="store_true",
                    help="merge existing translations into a fresh lupdate .ts")
    args = ap.parse_args()

    ts_path = Path(args.ts) if args.ts else Path(f"i18n/{args.locale}.ts")
    src_dir = Path(args.src)
    if not src_dir.is_dir():
        print(f"error: source dir not found: {src_dir}", file=sys.stderr)
        return 2

    lupdate = find_lupdate(args.lupdate)
    if not lupdate:
        print("error: lupdate not found; pass --lupdate /path/to/lupdate",
              file=sys.stderr)
        return 2

    with tempfile.TemporaryDirectory(prefix="i18n_audit_") as tmp:
        source_ts = Path(tmp) / "source.ts"
        if not generate_source_ts(lupdate, src_dir, source_ts):
            print("error: lupdate failed", file=sys.stderr)
            return 2
        if args.sync:
            return sync_ts(args.locale, ts_path, source_ts, src_dir)
        if not ts_path.exists():
            print(f"error: .ts file not found: {ts_path}", file=sys.stderr)
            return 2
        return run_audit(args.locale, ts_path, source_ts, args.strict)


if __name__ == "__main__":
    sys.exit(main())

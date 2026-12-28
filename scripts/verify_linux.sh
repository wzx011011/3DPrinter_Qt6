#!/bin/bash
# verify_linux.sh -- Linux verification gate.
# Dynamically discovers all registered CTest suites (excluding VisualRegressionTests
# by default) and enforces strict QtTest Totals (0 failed, 0 skipped, 0 blacklisted).
#
# Usage (from repository root):
#   bash scripts/verify_linux.sh            # run all discovered offscreen suites
#   bash scripts/verify_linux.sh CliTests   # run only the named suite(s)
#
# Prerequisite: build/ is configured and test binaries are built.
# Exit codes: 0 = all green; 1 = test failure; 2 = environment/gate error.

set -u
REPO="$(cd "$(dirname "$0")/.." && pwd)" || exit 2
cd "$REPO" || exit 2
BUILD="${BUILD_DIR:-$REPO/build}"
export QT_QPA_PLATFORM="${QT_QPA_PLATFORM:-offscreen}"
LOGDIR="${LOGDIR:-/tmp/owzx_linux_gate}"
mkdir -p "$LOGDIR"

# Style-literal ratchet gate: off-scale spacing/radius, raw hex/named colors,
# raw font sizes, and Qt.rgba-family calls may only go down vs allowlist.
if ! python3 -B tools/style_literal_gate.py; then
  echo "----------------------------------------"
  echo "Linux gate: style-literal ratchet FAILED (see details above)"
  exit 2
fi

if [ ! -d "$BUILD" ]; then
  echo "Linux gate: build directory not found: $BUILD"
  exit 2
fi

SUITES=()
if [ $# -gt 0 ]; then
  SUITES=("$@")
else
  CTEST_JSON="$(ctest --test-dir "$BUILD" --show-only=json-v1 2>/dev/null)"
  if [ $? -ne 0 ] || [ -z "$CTEST_JSON" ]; then
    echo "Linux gate: failed to discover CTest suites in $BUILD"
    exit 2
  fi
  while IFS= read -r name; do
    [ -n "$name" ] && SUITES+=("$name")
  done < <(
    printf '%s\n' "$CTEST_JSON" | python3 -B -c '
import json, sys
data = json.load(sys.stdin)
for entry in data.get("tests", []):
    name = entry.get("name", "")
    if name and name != "VisualRegressionTests":
        print(name)
'
  )
fi

if [ "${#SUITES[@]}" -eq 0 ]; then
  echo "Linux gate: no test suites discovered in $BUILD"
  exit 2
fi

PASS=0
FAIL=0
FAILED_LIST=""

for S in "${SUITES[@]}"; do
  BIN="$BUILD/$S"
  LOG="$LOGDIR/$S.log"
  if [ -x "$BIN" ]; then
    timeout "${CASE_TIMEOUT:-600}" "$BIN" > "$LOG" 2>&1
    RC=$?
    TOTALS="$(grep -E "^Totals:" "$LOG" | tail -1)"
    NPASS="$(printf '%s\n' "$TOTALS" | grep -oE "[0-9]+ passed" | head -1 | cut -d' ' -f1)"
    NFAIL="$(printf '%s\n' "$TOTALS" | grep -oE "[0-9]+ failed" | head -1 | cut -d' ' -f1)"
    NSKIP="$(printf '%s\n' "$TOTALS" | grep -oE "[0-9]+ skipped" | head -1 | cut -d' ' -f1)"
    NBLACK="$(printf '%s\n' "$TOTALS" | grep -oE "[0-9]+ blacklisted" | head -1 | cut -d' ' -f1)"
    if [ "$RC" = "0" ] && [ -n "$TOTALS" ] && [ "${NPASS:-0}" -gt 0 ] && \
       [ "${NFAIL:-1}" = "0" ] && [ "${NSKIP:-1}" = "0" ] && [ "${NBLACK:-1}" = "0" ]; then
      echo "PASS  $S  (${NPASS} passed, 0 failed, 0 skipped, 0 blacklisted)"
      PASS=$((PASS + 1))
    else
      FIRST_FAIL="$(grep -E "^(FAIL|SKIP|BFAIL|XPASS)" "$LOG" | head -1 | cut -c1-100)"
      echo "FAIL  $S  rc=$RC  ${TOTALS:-missing Totals}  ${FIRST_FAIL}"
      FAIL=$((FAIL + 1))
      FAILED_LIST="$FAILED_LIST $S"
    fi
  else
    timeout "${CASE_TIMEOUT:-600}" ctest --test-dir "$BUILD" --output-on-failure -R "^${S}$" > "$LOG" 2>&1
    RC=$?
    if [ "$RC" = "0" ]; then
      echo "PASS  $S  (ctest)"
      PASS=$((PASS + 1))
    else
      echo "FAIL  $S  rc=$RC  (ctest, see $LOG)"
      FAIL=$((FAIL + 1))
      FAILED_LIST="$FAILED_LIST $S"
    fi
  fi
done

echo "----------------------------------------"
echo "Linux gate: PASS=$PASS FAIL=$FAIL  logs: $LOGDIR"
[ "$FAIL" -gt 0 ] && echo "Failed suites:$FAILED_LIST"
[ "$FAIL" -eq 0 ] && [ "$PASS" -gt 0 ]

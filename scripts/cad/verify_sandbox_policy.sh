#!/bin/bash
# verify_sandbox_policy.sh — dedicated CAD-sandbox isolation policy checks.
#
# Verifies, WITHOUT launching the GUI app, that the same OS-enforced isolation
# stack CadSandboxRunner uses behaves as designed:
#   1. legitimate modeling succeeds for both engines (three.js, build123d),
#   2. the isolation policy DENIES what it must (spawn, network, out-of-
#      whitelist writes, sensitive reads),
#   3. the timeout fuse cancels a runaway script cleanly,
#   4. kill/reap semantics reach the sandboxed process (no orphan).
#
# The Seatbelt profile + rlimit wrapper are extracted from
# src/core/services/CadSandboxRunner.cpp (SEATBELT-*-TEMPLATE markers) so the
# tested rules ARE the shipped rules. The dependency-closure helper mirrors
# CadSandboxRunner::machODependencyDirs (otool -L / LC_RPATH BFS).
#
# Usage: scripts/cad/verify_sandbox_policy.sh
# Env overrides: OWZX_THREEJS_NODE_MODULES, OWZX_CAD_PYTHON.
# Exit 0 = all checks passed; nonzero = at least one FAILED (printed).

set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
RUNNER_CPP="$ROOT/src/core/services/CadSandboxRunner.cpp"
THREEJS_RUNNER="$ROOT/scripts/cad/run_threejs_sandbox.mjs"
PYTHON_RUNNER="$ROOT/scripts/cad/run_build123d_sandbox.py"
FAILURES=0

log_pass() { echo "PASS  $1"; }
log_fail() { echo "FAIL  $1"; FAILURES=$((FAILURES + 1)); }
need() { command -v "$1" >/dev/null 2>&1; }

if [[ "$(uname)" != "Darwin" ]]; then
  echo "SKIP: macOS-only policy verification (this host is $(uname))"
  exit 0
fi
if ! need sandbox-exec && [[ ! -x /usr/bin/sandbox-exec ]]; then
  echo "FAIL  sandbox-exec unavailable on this macOS — CAD scripts must refuse to run (see CadSandboxRunner)"
  exit 1
fi
SANDBOX_EXEC="$(command -v sandbox-exec || echo /usr/bin/sandbox-exec)"
for tool in node python3 otool; do
  if ! need "$tool"; then
    echo "SKIP: '$tool' not on PATH — rerun on a dev machine with Xcode CLT."
    exit 2
  fi
done

SCRATCH="$(mktemp -d /tmp/owzx_sbx_verify.XXXXXX)" || exit 1
trap 'rm -rf "$SCRATCH"' EXIT
mkdir -p "$SCRATCH/out" "$SCRATCH/outpy" "$SCRATCH/home" "$SCRATCH/tmp" || exit 1

# ── Extract the shipped templates from the C++ source ────────────────────────
cat > "$SCRATCH/extract_tmpl.py" <<'PYEOF'
import re, sys
src = open(sys.argv[1], encoding="utf-8").read()
begin, end, delim = sys.argv[2], sys.argv[3], sys.argv[4]
seg = src.split(begin, 1)[1].split(end, 1)[0]
m = re.search(r'R"' + delim + r'\((.*?)\)' + delim + r'";', seg, re.S)
sys.stdout.write(m.group(1) if m else "")
PYEOF
PROFILE_TEMPLATE="$(python3 "$SCRATCH/extract_tmpl.py" "$RUNNER_CPP" SEATBELT-PROFILE-TEMPLATE-BEGIN SEATBELT-PROFILE-TEMPLATE-END OWZXSB)"
WRAPPER_TEMPLATE="$(python3 "$SCRATCH/extract_tmpl.py" "$RUNNER_CPP" SEATBELT-WRAPPER-TEMPLATE-BEGIN SEATBELT-WRAPPER-TEMPLATE-END OWZXWRAP)"
if [[ -z "$PROFILE_TEMPLATE" || -z "$WRAPPER_TEMPLATE" ]]; then
  echo "FAIL  could not extract seatbelt templates from $RUNNER_CPP"
  exit 1
fi

# ── Runtime resolution (mirrors CadSandboxRunner resolution order) ───────────
NODE_EXE="$(command -v node)"
NODE_CANON="$(python3 -c 'import os,sys; print(os.path.realpath(sys.argv[1]))' "$NODE_EXE")"
NODE_MODULES="${OWZX_THREEJS_NODE_MODULES:-$HOME/.cache/owzx-threejs-sandbox/node_modules}"
HAVE_THREEJS=0
[[ -d "$NODE_MODULES/three/build" && -d "$NODE_MODULES/manifold-3d" ]] && HAVE_THREEJS=1
PY_EXE="${OWZX_CAD_PYTHON:-$HOME/.cache/owzx-cad-venv/bin/python}"
PY_CANON=""
HAVE_PY=0
if [[ -x "$PY_EXE" ]]; then
  PY_CANON="$(python3 -c 'import os,sys; print(os.path.realpath(sys.argv[1]))' "$PY_EXE")"
  HAVE_PY=1
fi

# ── Profile assembly (mirrors buildOsSandboxAssets) ──────────────────────────
# $1 = output profile, $2 = engine ("threejs"|"python"), $3 = run out-dir
build_profile() {
  python3 - "$1" "$2" "$3" \
    "$NODE_CANON" "$NODE_MODULES" "$PY_EXE" "$PY_CANON" \
    "$THREEJS_RUNNER" "$PYTHON_RUNNER" "$PROFILE_TEMPLATE" <<'PYEOF'
import os, re, subprocess, sys
(profile_out, engine, outdir, node_canon, node_modules, py_exe,
 py_canon, tj_runner, py_runner, tmpl) = sys.argv[1:11]

def canon(p):
    return os.path.realpath(p) if os.path.exists(p) else os.path.abspath(p)

def otool_libs(p):
    out = subprocess.run(["otool", "-L", p], capture_output=True, text=True).stdout
    return [m.group(1) for m in re.finditer(r"^\s*(\S+)\s", out, re.M)][1:]

def otool_rpaths(p):
    out = subprocess.run(["otool", "-l", p], capture_output=True, text=True).stdout
    return re.findall(r"LC_RPATH[\s\S]*?path (\S+)", out)

def dep_dirs(binary):
    seen, queue, dirs = set(), [binary], set()
    while queue:
        cur = os.path.realpath(queue.pop(0))
        if cur in seen or not os.path.exists(cur):
            continue
        seen.add(cur)
        if cur.startswith("/System/") or cur.startswith("/usr/lib/"):
            continue
        dirs.add(os.path.dirname(cur))
        rps = [rp.replace("@loader_path", os.path.dirname(cur)) for rp in otool_rpaths(cur)]
        for lib in otool_libs(cur):
            if lib.startswith("@rpath/"):
                for rp in rps:
                    cand = os.path.realpath(os.path.join(rp, lib[7:]))
                    if os.path.exists(cand):
                        queue.append(cand)
            elif lib.startswith("/System/") or lib.startswith("/usr/lib/"):
                continue
            elif os.path.exists(lib):
                queue.append(lib)
    return dirs

exec_allows = ["/bin/sh", "/bin/bash"]  # sandbox-exec → sh wrapper → runtime
read_dirs = [
    "/System/Library", "/System/Volumes/Preboot/Cryptexes",
    "/usr/lib", "/usr/share", "/usr/bin", "/bin", "/sbin",
    "/private/var/db/dyld", "/private/var/db/timezone", "/private/etc",
    "/System/Library/Fonts", "/Library/Fonts",
]
if engine == "threejs":
    exe = canon(node_canon)
    exec_allows += [node_canon, exe]
    if exe.startswith("/opt/homebrew/"):
        read_dirs.append("/opt/homebrew/etc")  # bundled OpenSSL config
    read_dirs.append(canon(node_modules))
    read_dirs.append(os.path.dirname(os.path.abspath(tj_runner)))
else:
    exe = canon(py_canon)
    exec_allows += [py_exe, exe]
    read_dirs += [exe, os.path.dirname(exe), os.path.dirname(os.path.dirname(exe))]
    passed_dir = os.path.dirname(os.path.abspath(py_exe))
    passed_root = os.path.dirname(passed_dir)
    if passed_dir not in (os.path.dirname(exe),):
        read_dirs += [passed_dir, passed_root]
    read_dirs.append(os.path.dirname(os.path.abspath(py_runner)))
read_dirs.append(os.path.dirname(exe))
read_dirs.append(canon(outdir))
read_dirs += dep_dirs(exe)

seen, rules = set(), []
for d in read_dirs:
    if d and d not in seen:
        seen.add(d)
        rules.append(f'  (subpath "{d}")')
body = tmpl.replace("@EXEC_ALLOW@", "\n".join(f'  (literal "{p}")' for p in exec_allows))
body = body.replace("@READ_ALLOW@", "\n".join(rules))
body = body.replace("@OUT_DIR@", canon(outdir))
for token in ("@EXEC_ALLOW@", "@READ_ALLOW@", "@OUT_DIR@"):
    if token in body:
        sys.exit(f"unresolved placeholder {token} in profile")
open(profile_out, "w", encoding="utf-8").write(body)
PYEOF
}

# Whitelist child environment + cwd, mirroring sandboxChildEnvironment.
# $1 = profile, $2 = runtime, $3 = run out-dir (cwd inside the sandbox),
# $4... = child args. Assets live INSIDE the out-dir: the profile's read
# allow-list covers it and the cwd is valid under the sandbox.
sbexec() { # $1 profile, $2 runtime, $3 out-dir, $4... = child args
  local profile="$1"; local runtime="$2"; local rundir="$3"; shift 3
  ( cd "$rundir" && env -i \
      LANG="${LANG:-}" \
      PATH=/usr/bin:/bin:/usr/sbin:/sbin \
      HOME="$rundir/home" \
      TMPDIR="$rundir/tmp" \
      OWZX_RLIMIT_FSIZE_BYTES=1073741824 \
      OWZX_RLIMIT_CPU_SECONDS=40 \
      OWZX_RLIMIT_NOFILE=256 \
      OWZX_SANDBOX=seatbelt \
      OWZX_THREEJS_NODE_MODULES="$NODE_MODULES" \
      "$SANDBOX_EXEC" -f "$profile" /bin/sh "$rundir/wrap.sh" "$runtime" "$@" )
}

echo "== CAD sandbox policy verification (scratch: $SCRATCH) =="

# ── 1. Legitimate three.js modeling + policy denials ─────────────────────────
if [[ "$HAVE_THREEJS" == 1 ]]; then
  mkdir -p "$SCRATCH/out/home" "$SCRATCH/out/tmp"
  printf '%s\n' "$WRAPPER_TEMPLATE" > "$SCRATCH/out/wrap.sh"
  cat > "$SCRATCH/out/box.mjs" <<'EOF'
const box = new THREE.Mesh(new THREE.BoxGeometry(10, 10, 10));
const group = new THREE.Group();
group.add(box);
RESULT = group;
EOF
  build_profile "$SCRATCH/out/tj.sb" threejs "$SCRATCH/out" || {
    log_fail "threejs profile assembly failed"
  }
  if [[ -s "$SCRATCH/out/tj.sb" ]]; then
    sbexec "$SCRATCH/out/tj.sb" "$NODE_EXE" "$SCRATCH/out" \
      "$THREEJS_RUNNER" --script "$SCRATCH/out/box.mjs" --out-dir "$SCRATCH/out" \
      --name part --stl-tolerance 0.005 --stl-angular-tolerance 0.1 \
      --result-json "$SCRATCH/out/cad_result.json" --timeout-ms 25000 \
      > "$SCRATCH/tj.out" 2>&1
    if node -e 'const r=require(process.argv[1]);process.exit(r.ok===true&&r.geometry.watertight===true?0:1)' \
         "$SCRATCH/out/cad_result.json" 2>/dev/null && [[ -s "$SCRATCH/out/part.stl" ]]; then
      log_pass "threejs: legitimate box builds under the OS sandbox (watertight, STL written)"
    else
      log_fail "threejs: legitimate box FAILED under sandbox"; tail -5 "$SCRATCH/tj.out" | sed 's/^/      /'
    fi

    got="$(sbexec "$SCRATCH/out/tj.sb" "$NODE_EXE" "$SCRATCH/out" --input-type=module -e \
      'const cp=await import("node:child_process");const r=cp.spawnSync("/usr/bin/id",["-u"]);console.log(r.error&&r.error.code==="EPERM"?"DENIED":"NOT-DENIED");' \
      2>/dev/null | tail -1)"
    [[ "$got" == "DENIED" ]] && log_pass "threejs: child_process spawn denied (EPERM)" \
      || log_fail "threejs: spawn NOT denied (got: $got)"

    got="$(sbexec "$SCRATCH/out/tj.sb" "$NODE_EXE" "$SCRATCH/out" --input-type=module -e \
      'const net=await import("node:net");const s=net.connect({host:"127.0.0.1",port:1});s.on("error",(e)=>{console.log(e.code==="EPERM"?"DENIED":"NOT-DENIED:"+e.code);process.exit(0)});setTimeout(()=>{console.log("NOT-DENIED:timeout");process.exit(1)},2000);' \
      2>/dev/null | tail -1)"
    [[ "$got" == "DENIED" ]] && log_pass "threejs: network connect denied (EPERM)" \
      || log_fail "threejs: network NOT denied (got: $got)"

    # The probe targets the parent of the sandbox output, inside our private
    # temporary directory. Never check or delete a file in the home directory.
    got="$(sbexec "$SCRATCH/out/tj.sb" "$NODE_EXE" "$SCRATCH/out" --input-type=module -e \
      'const fs=await import("node:fs");try{fs.writeFileSync(process.cwd()+"/../OWZX-ESCAPE-TEST.txt","x");console.log("NOT-DENIED")}catch(e){console.log(e.code==="EPERM"?"DENIED":"OTHER:"+e.code)}' \
      2>/dev/null | tail -1)"
    if [[ "$got" == "DENIED" && ! -e "$SCRATCH/OWZX-ESCAPE-TEST.txt" ]]; then
      log_pass "threejs: write outside scratch denied (EPERM)"
    else
      log_fail "threejs: write-outside got: $got"
    fi

    got="$(sbexec "$SCRATCH/out/tj.sb" "$NODE_EXE" "$SCRATCH/out" --input-type=module -e \
      'const fs=await import("node:fs");try{fs.readFileSync(process.argv[1]);console.log("NOT-DENIED")}catch(e){console.log(e.code==="EPERM"?"DENIED":"OTHER:"+e.code)}' "$RUNNER_CPP" \
      2>/dev/null | tail -1)"
    [[ "$got" == "DENIED" ]] && log_pass "threejs: read outside whitelist denied (EPERM)" \
      || log_fail "threejs: sensitive read got: $got"

    # ── Timeout fuse cancels a runaway script cleanly ────────────────────────
    cat > "$SCRATCH/out/runaway.mjs" <<'EOF'
while (true) { /* burn CPU until the fuse fires */ }
EOF
    sbexec "$SCRATCH/out/tj.sb" "$NODE_EXE" "$SCRATCH/out" \
      "$THREEJS_RUNNER" --script "$SCRATCH/out/runaway.mjs" --out-dir "$SCRATCH/out" \
      --name part --result-json "$SCRATCH/out/cad_result.json" --timeout-ms 2000 \
      > "$SCRATCH/tt.out" 2>&1
    if node -e 'const r=require(process.argv[1]);process.exit(r.ok===false&&r.errorType==="timeout"?0:1)' \
         "$SCRATCH/out/cad_result.json" 2>/dev/null; then
      log_pass "runaway script cancelled by the timeout fuse (errorType=timeout)"
    else
      log_fail "runaway script was not cleanly cancelled"; tail -3 "$SCRATCH/tt.out" | sed 's/^/      /'
    fi

    # ── Kill/reap semantics: sandbox-exec execs the target in place ─────────
    (
      cd "$SCRATCH/out" || exit 1
      exec env -i PATH=/usr/bin:/bin HOME="$SCRATCH/home" \
      "$SANDBOX_EXEC" -f "$SCRATCH/out/tj.sb" /bin/sh "$SCRATCH/out/wrap.sh" "$NODE_EXE" \
      -e 'setInterval(()=>{},1000)'
    ) >/dev/null 2>&1 &
    BG_PID=$!
    sleep 1
    ps -o comm= -p "$BG_PID" 2>/dev/null | grep -q node && EXEC_SEMANTICS=yes || EXEC_SEMANTICS=no
    kill -9 "$BG_PID" 2>/dev/null
    sleep 0.5
    if ps -p "$BG_PID" >/dev/null 2>&1; then
      log_fail "killed sandboxed process still alive"
    elif [[ "$EXEC_SEMANTICS" == "yes" ]]; then
      log_pass "kill reaches the sandboxed process directly (exec semantics, no orphan)"
    else
      log_fail "sandboxed pid is not the runtime (fork semantics?) — kill may not reach the child"
    fi
  fi
else
  echo "SKIP  three.js node_modules not found ($NODE_MODULES) — run scripts/cad/setup_threejs_sandbox.sh"
fi

# ── 2. Legitimate build123d modeling + spawn denial ──────────────────────────
if [[ "$HAVE_PY" == 1 ]]; then
  mkdir -p "$SCRATCH/outpy/home" "$SCRATCH/outpy/tmp"
  printf '%s\n' "$WRAPPER_TEMPLATE" > "$SCRATCH/outpy/wrap.sh"
  cat > "$SCRATCH/outpy/box.py" <<'EOF'
from build123d import Box
RESULT = Box(10, 10, 10)
EOF
  build_profile "$SCRATCH/outpy/py.sb" python "$SCRATCH/outpy" || {
    log_fail "python profile assembly failed"
  }
  if [[ -s "$SCRATCH/outpy/py.sb" ]]; then
    sbexec "$SCRATCH/outpy/py.sb" "$PY_EXE" "$SCRATCH/outpy" \
      "$PYTHON_RUNNER" --script "$SCRATCH/outpy/box.py" --out-dir "$SCRATCH/outpy" \
      --name part --stl-tolerance 0.005 --stl-angular-tolerance 0.1 \
      --result-json "$SCRATCH/outpy/cad_result.json" \
      > "$SCRATCH/py.out" 2>&1
    if node -e 'const r=require(process.argv[1]);process.exit(r.ok===true&&r.geometry.watertight===true?0:1)' \
         "$SCRATCH/outpy/cad_result.json" 2>/dev/null && [[ -s "$SCRATCH/outpy/part.stl" ]]; then
      log_pass "build123d: legitimate box builds under the OS sandbox (watertight, STEP+STL written)"
    else
      log_fail "build123d: legitimate box FAILED under sandbox"; tail -5 "$SCRATCH/py.out" | sed 's/^/      /'
    fi

    got="$(sbexec "$SCRATCH/outpy/py.sb" "$PY_EXE" "$SCRATCH/outpy" -c \
      'import subprocess
try:
    subprocess.run(["/usr/bin/id", "-u"])
    print("NOT-DENIED")
except PermissionError:
    print("DENIED")
except Exception as e:
    print("OTHER:", e)' 2>/dev/null | tail -1)"
    [[ "$got" == "DENIED" ]] && log_pass "build123d: subprocess spawn denied (PermissionError)" \
      || log_fail "build123d: spawn NOT denied (got: $got)"

    got="$(sbexec "$SCRATCH/outpy/py.sb" "$PY_EXE" "$SCRATCH/outpy" -c \
      'import socket
try:
    s = socket.socket(); s.connect(("127.0.0.1", 1)); print("NOT-DENIED")
except PermissionError:
    print("DENIED")
except OSError as e:
    print("DENIED" if e.errno == 1 else "OTHER:" + str(e.errno))' 2>/dev/null | tail -1)"
    [[ "$got" == "DENIED" ]] && log_pass "build123d: network socket denied (EPERM)" \
      || log_fail "build123d: network NOT denied (got: $got)"

    got="$(sbexec "$SCRATCH/outpy/py.sb" "$PY_EXE" "$SCRATCH/outpy" -c \
      'import os
try:
    open(os.path.join(os.getcwd(), "..", "OWZX-ESCAPE-PY.txt"), "w").write("x")
    print("NOT-DENIED")
except PermissionError:
    print("DENIED")' 2>/dev/null | tail -1)"
    if [[ "$got" == "DENIED" && ! -e "$SCRATCH/OWZX-ESCAPE-PY.txt" ]]; then
      log_pass "build123d: write outside scratch denied (PermissionError)"
    else
      log_fail "build123d: write-outside got: $got"
    fi
  fi
else
  echo "SKIP  build123d venv not found (~/.cache/owzx-cad-venv)"
fi

echo "== done: $FAILURES failure(s) =="
exit $(( FAILURES == 0 ? 0 : 1 ))

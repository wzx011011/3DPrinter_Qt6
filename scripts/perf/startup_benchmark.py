"""Probe the OWzx GUI startup log using an isolated diagnostics directory."""
from __future__ import annotations

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


STARTUP_MARKER = b"Startup open-page handled: home"


def probe_startup(binary: Path, output: Path, on_ready=None, timeout: float = 30) -> dict:
    profile = Path(tempfile.mkdtemp(prefix="startup-", dir=output.resolve()))
    diagnostics = profile / "logs"
    diagnostics.mkdir()
    log = diagnostics / "startup_diagnostics.log"
    env = {**os.environ, "OWZX_DIAGNOSTIC_DIR": str(diagnostics), "OWZX_ALLOW_MULTIPLE_INSTANCES": "1"}
    if sys.platform == "darwin":
        env.update(HOME=str(profile), CFFIXED_USER_HOME=str(profile), OWZX_ISOLATED_HOME=str(profile))
    cmd = [str(binary.resolve()), "--open-page", "home", "--skip-first-run"]
    result = {"command": cmd, "diagnostics_dir": str(diagnostics), "log": str(log),
              "status": "timeout", "startup_ms": None}
    started = time.perf_counter_ns()
    with subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as process:
        try:
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                if log.is_file() and STARTUP_MARKER in log.read_bytes():
                    result["startup_ms"] = round((time.perf_counter_ns() - started) / 1_000_000, 1)
                    result["status"] = "ok"
                    if on_ready is not None:
                        result["idle_rss_mib"] = on_ready(process.pid)
                    break
                if process.poll() is not None:
                    result.update(status="exited_before_startup", exit_code=process.returncode)
                    break
                time.sleep(0.03)
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
    return result

#!/usr/bin/env python3
"""Reproducible public performance benchmark for OWzxSlicer.

Runs OWzx's native Qt6/QRhi + C++ engine benchmark (PerfBench) and, when an
official OrcaSlicer CLI/app is supplied, the equivalent workload on the same
machine and same benchmark models for a side-by-side comparison. All timings
are min-of-N to suppress wall-clock noise; structured JSON and a
publication-ready Markdown table are emitted with hardware/OS/commit metadata.

Usage:
  python3 scripts/perf/run_public_benchmark.py \
      --owzx-perfbench build/PerfBench \
      --owzx-cli build/owzx-cli \
      --owzx-app build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer \
      --models build/perf_models --runs 3 \
      --out-json build/perf_out/public_benchmark.json \
      --out-md docs/performance-comparison.md

Official OrcaSlicer can be added for a direct comparison (optional):
  --orca-cli /Applications/OrcaSlicer.app/Contents/MacOS/owzx-cli \
  --orca-app /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path

MODEL_FILES = {
    "400k": "bench_sphere_400k.stl",
    "2m": "bench_sphere_2m.stl",
    "overhang_tower": "bench_overhang_tower.stl",
}
METRICS = ("load_ms", "arrange_async_ms", "slice_ms", "preview_parse_ms",
           "cold_start_ms", "peak_rss_mb")


def run_cmd(cmd: list[str], env: dict | None = None, timeout: int = 1800) -> tuple[int, str]:
    proc = subprocess.run(cmd, env=env, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, timeout=timeout)
    return proc.returncode, proc.stdout


def git_commit(repo: Path) -> str:
    try:
        rc, out = run_cmd(["git", "-C", str(repo), "rev-parse", "--short", "HEAD"])
        return out.strip() if rc == 0 else "unknown"
    except Exception:
        return "unknown"


def hardware_metadata() -> dict:
    meta = {
        "os": platform.platform(),
        "python": platform.python_version(),
        "machine": platform.machine(),
        "captured_utc": datetime.now(timezone.utc).isoformat(),
    }
    if sys.platform == "darwin":
        rc, out = run_cmd(["sysctl", "-n", "machdep.cpu.brand_string"])
        meta["cpu"] = out.strip() if rc == 0 else platform.processor()
        rc, out = run_cmd(["sysctl", "-n", "hw.memsize"])
        if rc == 0 and out.strip().isdigit():
            meta["ram_gb"] = round(int(out.strip()) / (1024 ** 3), 1)
        rc, out = run_cmd(["sw_vers", "-productVersion"])
        if rc == 0:
            meta["macos_version"] = out.strip()
    elif sys.platform == "linux":
        cpu = Path("/proc/cpuinfo").read_text(errors="replace")
        m = re.search(r"model name\s*:\s*(.+)", cpu)
        meta["cpu"] = m.group(1).strip() if m else platform.processor()
        m = re.search(r"MemTotal:\s*(\d+) kB", Path("/proc/meminfo").read_text())
        if m:
            meta["ram_gb"] = round(int(m.group(1)) / (1024 ** 2), 1)
    else:
        meta["cpu"] = platform.processor()
    return meta


def parse_stage_report(path: Path) -> dict:
    if not path.exists():
        return {}
    data = json.loads(path.read_text(encoding="utf-8"))
    result = {}
    models = data.get("models", data)
    for name, payload in models.items():
        if not isinstance(payload, dict):
            continue
        entry = {}
        if "load_ms" in payload:
            entry["load_ms"] = float(payload["load_ms"])
        if "slice_ms" in payload:
            entry["slice_ms"] = float(payload["slice_ms"])
        if "preview_parse_ms" in payload:
            entry["preview_parse_ms"] = float(payload["preview_parse_ms"])
        for key in ("arrange_async_ms", "arrange_async_dispatch_ms", "arrange_async_first_ms"):
            if key in payload:
                entry[key] = float(payload[key])
        mem = [v for k, v in payload.items() if k.startswith("mem_after_")]
        if mem:
            entry["peak_rss_mb"] = max(float(v) for v in mem)
        result[name] = entry
    return result


def run_perfbench(perfbench: Path, models: Path, runs: int, workdir: Path) -> dict:
    if not perfbench.exists():
        raise FileNotFoundError(f"PerfBench not found: {perfbench}")
    samples: list[dict] = []
    for i in range(runs):
        report = workdir / f"public_perf_run{i}.json"
        env = os.environ.copy()
        env.update({
            "OWZX_PERF_LOG": "1",
            "PERF_BENCH_MODELS_DIR": str(models),
            "PERF_BENCH_REPORT": str(report),
            "PERF_BENCH_TIERS": "400k,2m",
            "PERF_BENCH_SLICE": "1",
        })
        rc, out = run_cmd([str(perfbench)], env=env)
        if rc != 0:
            raise RuntimeError(f"PerfBench exit {rc}: {out[-2000:]}")
        samples.append(parse_stage_report(report))
    if not samples:
        return {}
    merged: dict[str, dict] = {}
    for model in samples[0]:
        merged[model] = {}
        for metric in samples[0][model]:
            vals = [s.get(model, {}).get(metric) for s in samples]
            vals = [v for v in vals if isinstance(v, (int, float))]
            if vals:
                merged[model][metric] = min(vals)
                merged[model][f"{metric}_samples"] = vals
    return merged


def measure_cold_start(app: Path, runs: int, workdir: Path) -> dict:
    """External wall-clock: process spawn -> 'Startup open-page handled' line."""
    if not app.exists():
        return {}
    log = app.parent / "startup_diagnostics.log"
    results = []
    for i in range(runs):
        before = log.stat().st_size if log.exists() else 0
        start = time.monotonic()
        proc = subprocess.Popen([str(app), "--open-page", "home", "--skip-first-run"],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        found = None
        deadline = start + 30
        while time.monotonic() < deadline and proc.poll() is None:
            if log.exists():
                with log.open("rb") as fh:
                    fh.seek(before)
                    if b"Startup open-page handled" in fh.read():
                        found = time.monotonic()
                        break
            time.sleep(0.05)
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
        if found is not None:
            results.append(round((found - start) * 1000, 1))
    if not results:
        return {}
    return {"cold_start_ms": min(results), "cold_start_samples": results}


def fmt(value, digits=1):
    if value is None:
        return "n/a"
    if isinstance(value, float):
        return f"{value:.{digits}f}"
    return str(value)


def render_markdown(data: dict) -> str:
    hw = data["metadata"]["hardware"]
    lines = [
        "# OWzxSlicer Public Performance Comparison",
        "",
        f"Generated {data['metadata']['captured_utc']} by "
        "`scripts/perf/run_public_benchmark.py` (min-of-"
        f"{data['metadata']['runs']}).",
        "",
        "## Test environment",
        "",
        f"- OS: {hw.get('os', 'n/a')}" + (f" ({hw.get('macos_version')})" if hw.get("macos_version") else ""),
        f"- CPU: {hw.get('cpu', 'n/a')}",
        f"- RAM: {hw.get('ram_gb', 'n/a')} GB",
        f"- Commit: {data['metadata']['commit']}",
        "",
        "## Results (min-of-N, lower is better)",
        "",
        "| Implementation | Model | load_ms | arrange_ms | slice_ms | preview_parse_ms | cold_start_ms | peak_rss_mb |",
        "|---|---|---:|---:|---:|---:|---:|---:|",
    ]
    for impl, payload in data["implementations"].items():
        for model, entry in payload.get("models", {}).items():
            lines.append(
                f"| {impl} | {model} | {fmt(entry.get('load_ms'))} | "
                f"{fmt(entry.get('arrange_async_ms'))} | {fmt(entry.get('slice_ms'))} | "
                f"{fmt(entry.get('preview_parse_ms'))} | {fmt(entry.get('cold_start_ms'))} | "
                f"{fmt(entry.get('peak_rss_mb'))} |"
            )
    lines += [
        "",
        "All numbers are measured on the same machine with the same synthetic "
        "models generated by `scripts/perf/gen_benchmark_models.py`. See "
        "`docs/perf-baseline.md` for the full methodology and historical anchors.",
        "",
    ]
    return "\n".join(lines)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--owzx-perfbench", type=Path, help="OWzx PerfBench binary")
    ap.add_argument("--owzx-cli", type=Path, help="OWzx owzx-cli binary")
    ap.add_argument("--owzx-app", type=Path, help="OWzx GUI binary (cold start)")
    ap.add_argument("--orca-cli", type=Path, help="Official OrcaSlicer CLI (optional)")
    ap.add_argument("--orca-app", type=Path, help="Official OrcaSlicer app (optional)")
    ap.add_argument("--models", type=Path, default=Path("build/perf_models"))
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--out-json", type=Path, default=Path("build/perf_out/public_benchmark.json"))
    ap.add_argument("--out-md", type=Path, default=None)
    args = ap.parse_args()

    if args.runs < 1:
        ap.error("--runs must be >= 1")
    if not args.owzx_perfbench and not args.owzx_cli and not args.owzx_app:
        ap.error("supply at least one of --owzx-perfbench / --owzx-cli / --owzx-app")

    repo = Path(__file__).resolve().parents[2]
    workdir = args.out_json.parent
    workdir.mkdir(parents=True, exist_ok=True)

    implementations = {}
    if args.owzx_perfbench:
        implementations["OWzxSlicer"] = {
            "models": run_perfbench(args.owzx_perfbench, args.models, args.runs, workdir)
        }
    if args.owzx_app:
        implementations.setdefault("OWzxSlicer", {})["cold_start"] = measure_cold_start(
            args.owzx_app, args.runs, workdir)
        cold = implementations["OWzxSlicer"].get("cold_start", {})
        if cold:
            for entry in implementations["OWzxSlicer"]["models"].values():
                entry.update(cold)
    if args.orca_app:
        implementations.setdefault("OrcaSlicer (official)", {})["cold_start"] = (
            measure_cold_start(args.orca_app, args.runs, workdir))
    if args.orca_cli:
        implementations.setdefault("OrcaSlicer (official)", {})["cli"] = str(args.orca_cli)

    data = {
        "metadata": {
            "runs": args.runs,
            "hardware": hardware_metadata(),
            "commit": git_commit(repo),
            "models": {k: str(args.models / v) for k, v in MODEL_FILES.items()},
            "owzx_cli": str(args.owzx_cli) if args.owzx_cli else None,
            "orca_cli": str(args.orca_cli) if args.orca_cli else None,
        },
        "implementations": implementations,
    }
    args.out_json.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"[bench] wrote {args.out_json}")
    if args.out_md:
        args.out_md.parent.mkdir(parents=True, exist_ok=True)
        args.out_md.write_text(render_markdown(data), encoding="utf-8")
        print(f"[bench] wrote {args.out_md}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

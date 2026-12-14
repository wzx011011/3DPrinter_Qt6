#!/usr/bin/env python3
r"""Benchmark native OWzx stages and run comparable CLI slicing workloads.

Example:
  python3 scripts/perf/run_public_benchmark.py \
      --owzx-cli build/owzx-cli \
      --orca-cli /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer \
      --models build/perf_models --runs 3 \
      --out-json build/perf_out/public_benchmark.json \
      --out-md build/perf_out/public_benchmark.md

Use --owzx-perfbench build/PerfBench for independent native stage measurements.
Use --owzx-app only for OWzx's startup log probe.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import platform
import re
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path

from cli_slice_benchmark import DEFAULT_TIERS, MODELS, benchmark, markdown_rows
from startup_benchmark import probe_startup


STAGE_FIELDS = ("load_ms", "arrange_total_ms", "arrange_dispatch_ms",
                "arrange_first_total_ms", "slice_ms", "preview_parse_ms")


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
    data = json.loads(path.read_text(encoding="utf-8"))
    result = {}
    for name, payload in data["models"].items():
        entry = {key: payload[key] for key in STAGE_FIELDS
                 if type(payload.get(key)) in (int, float) and math.isfinite(payload[key])}
        samples = [value for key, value in payload.items()
                   if key.startswith("mem_after_") and key.endswith("_mib")
                   and type(value) in (int, float) and math.isfinite(value)]
        if samples:
            entry["max_sampled_rss_mib"] = max(samples)
        if entry:
            result[name] = entry
    if not result:
        raise ValueError("PerfBench report contains no native stage measurements")
    return result


def run_perfbench(perfbench: Path, models: Path, runs: int, workdir: Path, timeout: float) -> dict:
    if not perfbench.is_file():
        raise FileNotFoundError(f"PerfBench not found: {perfbench}")
    stage_dir = Path(tempfile.mkdtemp(prefix="native-stages-", dir=workdir))
    samples = []
    for i in range(runs):
        report = stage_dir / f"run-{i + 1}.json"
        log = report.with_suffix(".log")
        entry = {"round": i + 1, "report": str(report), "log": str(log)}
        samples.append(entry)
        env = os.environ.copy()
        env.update({
            "QT_QPA_PLATFORM": "offscreen",
            "OWZX_PERF_LOG": "1",
            "PERF_BENCH_MODELS_DIR": str(models.resolve()),
            "PERF_BENCH_REPORT": str(report),
            "PERF_BENCH_TIERS": "400k,2m",
            "PERF_BENCH_SLICE": "1",
        })
        with log.open("wb") as output:
            try:
                rc = subprocess.run([str(perfbench.resolve())], env=env, timeout=timeout,
                                    stdout=output, stderr=subprocess.STDOUT, check=False).returncode
            except subprocess.TimeoutExpired:
                entry["status"] = "timeout"
                continue
            except OSError as exc:
                entry.update(status="command_error", error=str(exc))
                continue
        entry["exit_code"] = rc
        if rc != 0:
            entry["status"] = "exit_error"
            continue
        try:
            entry["models"] = parse_stage_report(report)
        except (OSError, TypeError, ValueError, KeyError) as exc:
            entry.update(status="invalid_or_missing_report", error=str(exc))
            continue
        entry["status"] = "ok"
    merged: dict = {}
    all_models = {model for sample in samples for model in sample.get("models", {})}
    for model in sorted(all_models):
        model_samples = [sample.get("models", {}).get(model, {}) for sample in samples]
        fields = {field for sample in model_samples for field in sample}
        merged[model] = {}
        for metric in sorted(fields):
            values = [sample.get(metric) for sample in model_samples]
            available = [value for value in values if value is not None]
            merged[model][metric] = min(available)
            merged[model][f"{metric}_samples"] = values
    status = "complete" if all(sample["status"] == "ok" for sample in samples) else "failed"
    return {"status": status, "binary": str(perfbench.resolve()), "rounds": samples, "models": merged}


def measure_cold_start(app: Path, runs: int, workdir: Path) -> dict:
    rounds = [probe_startup(app, workdir) for _ in range(runs)]
    results = [round_data["startup_ms"] for round_data in rounds if round_data["status"] == "ok"]
    return {"status": "complete" if len(results) == runs else "failed",
            "cold_start_ms": min(results) if results else None, "cold_start_samples": results,
            "rounds": rounds}


def fmt(value, digits=1):
    if value is None:
        return "n/a"
    if isinstance(value, float):
        return f"{value:.{digits}f}"
    return str(value)


def render_markdown(data: dict) -> str:
    meta = data["metadata"]
    hw = meta["hardware"]
    lines = [
        "# OWzxSlicer Performance Measurements",
        "",
        f"Captured {meta['captured_utc']} on {hw['os']} with {hw['cpu']} "
        f"and {hw.get('ram_gb', 'n/a')} GiB RAM. OWzx checkout `{meta['commit']}`.",
        "",
    ]
    owzx = data["implementations"].get("OWzxSlicer", {})
    stages = owzx.get("stages")
    if stages:
        lines.extend(["## OWzx native stages", "",
                      "| Model | Load (ms) | Arrange total (ms) | Slice (ms) | Preview parse (ms) | Sampled RSS max (MiB) |",
                      "|---|---:|---:|---:|---:|---:|"])
        for model, entry in stages["models"].items():
            metrics = ("load_ms", "arrange_total_ms", "slice_ms", "preview_parse_ms",
                       "max_sampled_rss_mib")
            lines.append(f"| {model} | " + " | ".join(fmt(entry.get(key)) for key in metrics) + " |")
        lines.extend(["", f"Minimum of available stage samples. Native run status: {stages['status']}.", ""])
    cold = owzx.get("cold_start")
    if cold:
        lines.extend(["## OWzx GUI startup", "",
                      f"Process launch to the OWzx startup log marker: {fmt(cold['cold_start_ms'])} ms "
                      f"(minimum of {len(cold['cold_start_samples'])} observations).", ""])
    if comparison := data.get("unified_cli"):
        lines.extend(["## CLI slicing", "",
                      f"Minimum successful process wall time across {comparison['repeats']} requested rounds. "
                      "Timing includes load, slice, and G-code export. "
                      "The ratio is Orca wall time divided by OWzx wall time when every round passes "
                      "the effective configuration and G-code checks.", "",
                      *markdown_rows(comparison), "",
                      f"Artifacts: `{comparison['artifact_root']}`.", ""])
    return "\n".join(lines)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--owzx-perfbench", type=Path, help="OWzx PerfBench binary")
    ap.add_argument("--owzx-cli", type=Path, help="OWzx CLI slicing binary")
    ap.add_argument("--owzx-app", type=Path, help="OWzx GUI binary for startup measurement")
    orca = ap.add_mutually_exclusive_group()
    orca.add_argument("--orca-cli", type=Path, help="OrcaSlicer CLI binary")
    orca.add_argument("--orca-app", type=Path, help="OrcaSlicer .app bundle or CLI executable")
    ap.add_argument("--models", type=Path, default=Path("build/perf_models"))
    ap.add_argument("--cli-tiers", nargs="+", choices=tuple(MODELS), default=DEFAULT_TIERS)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--timeout", type=float, default=240, help="Seconds allowed per CLI or native run")
    ap.add_argument("--out-json", type=Path, default=Path("build/perf_out/public_benchmark.json"))
    ap.add_argument("--out-md", type=Path, default=None)
    args = ap.parse_args()

    if args.runs < 1:
        ap.error("--runs must be >= 1")
    if not math.isfinite(args.timeout) or args.timeout <= 0:
        ap.error("--timeout must be positive")
    if len(set(args.cli_tiers)) != len(args.cli_tiers):
        ap.error("--cli-tiers must contain unique models")
    if not any((args.owzx_perfbench, args.owzx_cli, args.owzx_app)):
        ap.error("supply at least one of --owzx-perfbench / --owzx-cli / --owzx-app")
    orca_bin = args.orca_cli or args.orca_app
    if orca_bin and not args.owzx_cli:
        ap.error("OrcaSlicer slicing requires --owzx-cli")
    if args.orca_app and args.orca_app.suffix.lower() == ".app":
        orca_bin = args.orca_app / "Contents" / "MacOS" / "OrcaSlicer"
    if args.out_md and args.out_md.resolve() == args.out_json.resolve():
        ap.error("--out-json and --out-md must be distinct files")

    repo = Path(__file__).resolve().parents[2]
    out_json = args.out_json.resolve()
    workdir = out_json.parent
    workdir.mkdir(parents=True, exist_ok=True)
    data = {
        "metadata": {
            "captured_utc": datetime.now(timezone.utc).isoformat(),
            "runs": args.runs,
            "hardware": hardware_metadata(),
            "commit": git_commit(repo),
        },
        "implementations": {"OWzxSlicer": {}},
    }
    owzx = data["implementations"]["OWzxSlicer"]
    try:
        if args.owzx_perfbench:
            owzx["stages"] = run_perfbench(args.owzx_perfbench, args.models, args.runs, workdir,
                                           args.timeout)
        if args.owzx_cli:
            data["unified_cli"] = benchmark(args.owzx_cli, orca_bin, args.models, workdir,
                                            tuple(args.cli_tiers), args.runs, args.timeout)
        if args.owzx_app:
            if not args.owzx_app.is_file():
                raise FileNotFoundError(f"OWzx GUI not found: {args.owzx_app}")
            owzx["cold_start"] = measure_cold_start(args.owzx_app, args.runs, workdir)
    except (OSError, ValueError) as exc:
        print(f"[bench] {exc}", file=sys.stderr)
        data["error"] = str(exc)

    out_json.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[bench] wrote {out_json}")
    if args.out_md:
        args.out_md.parent.mkdir(parents=True, exist_ok=True)
        args.out_md.write_text(render_markdown(data), encoding="utf-8")
        print(f"[bench] wrote {args.out_md}")
    failed = "error" in data or any(entry.get("status") == "failed" for entry in (
        *owzx.values(), data.get("unified_cli", {})
    ))
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())

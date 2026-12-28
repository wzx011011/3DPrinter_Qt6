#!/usr/bin/env python3
"""Reproducible OWzx Slicer Performance Benchmark & Comparison Dashboard generator.

Runs OWzx PerfBench (and optionally startup logging, live window swap pacing,
and local OrcaSlicer head-to-head CLI slicing), aggregates environment metadata,
writes JSON, SVG charts, Markdown, and HTML under build/perf_out/dashboard/.

Zero third-party Python dependencies (standard library only).

Examples:
  python3 scripts/perf/run_benchmark_dashboard.py --baseline docs/benchmarks/baseline_pre_opt.json
  python3 scripts/perf/run_benchmark_dashboard.py --orca-bin /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer
  python3 scripts/perf/run_benchmark_dashboard.py --render-only docs/benchmarks/latest.json
"""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import html
import json
import math
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile
import time
from typing import Any

from cli_slice_benchmark import (
    DEFAULT_TIERS, MODELS as CLI_MODELS, benchmark, file_record, markdown_rows, run_trial,
)
from startup_benchmark import probe_startup


REPO_ROOT = Path(__file__).resolve().parent.parent.parent
BUILD_DIR = REPO_ROOT / "build"
GEN_MODELS_SCRIPT = REPO_ROOT / "scripts" / "perf" / "gen_benchmark_models.py"

TIER_TO_FILENAME = {
    "400k": "bench_sphere_400k.stl",
    "2m": "bench_sphere_2m.stl",
    "5m": "bench_sphere_5m.stl",
    "grid": "bench_grid_20x100k.stl",
    "tower": "bench_overhang_tower.stl",
    "jumbo": "bench_jumbo_200mm.stl",
}

ORCA_REAL_MODEL_PATH = REPO_ROOT / "third_party" / "OrcaSlicer" / "resources" / "handy_models" / "OrcaSliced.3mf"

TIER_LABELS = {
    "400k": "400k Sphere",
    "2m": "2M Sphere",
    "5m": "5M Sphere",
    "grid": "20x100k Grid",
    "tower": "Overhang Tower",
    "jumbo": "Jumbo 196mm",
    "orca_real": "Orca Mascot (Real 3MF)",
    "multiplate": "4-Plate Batch (3MF)",
    "block": "Block20XY",
}

# Optimization targets corresponding to docs/benchmarks P1-P5 roadmap
ROADMAP_TARGETS = {
    "preview_parse_400k_ms": 50.0,
    "preview_recolor_400k_ms": 5.0,
    "preview_mem_delta_400k_mib": 25.0,
    "load_expand_bvh_5m_ms": 3000.0,
    "orbit_5m_fps": 60.0,
}

# Canonical 8 user-visible bottom progress-bar slicing stages shared by libslic3r
# across OWzx Slicer, OrcaSlicer, Bambu Studio, and Creality Print:
# (key, pct_label, en_label, zh_label, color_hex, owzx_source_keys, log_prefixes)
PROGRESS_BAR_STAGES: list[tuple[str, str, str, str, str, list[str], list[str]]] = [
    ("mesh_slicing", "5%", "Slicing mesh", "网格分层", "#38bdf8", ["mesh_slicing"], ["Slicing mesh"]),
    ("perimeters", "15%", "Generating walls", "生成内外墙", "#818cf8", ["perimeters"], ["Generating walls"]),
    ("infill_regions", "25%", "Generating infill regions", "生成填充区域", "#a78bfa", ["infill_regions"], ["Generating infill regions"]),
    ("infill_toolpath", "35%", "Generating infill toolpath", "生成填充路径", "#c084fc", ["infill_toolpath", "z_contouring"], ["Generating infill toolpath", "Z contour"]),
    ("support", "50%", "Generating support", "生成支撑", "#10b981", ["support"], ["Checking support necessity", "Generating support", "Support:"]),
    ("skirt_brim", "70%", "Generating skirt & brim", "生成裙边和底边", "#34d399", ["skirt_brim"], ["Generating skirt & brim"]),
    ("path_optimization", "75%", "Optimizing toolpath", "优化路径", "#f59e0b", ["path_optimization", "overhang_lift"], ["Optimizing toolpath", "Detect overhangs for auto-lift"]),
    ("gcode_export", "80%", "Generating G-code", "生成 G-code", "#f43f5e", ["gcode_export"], ["Generating G-code", "Exporting G-code"]),
]

COMPETITOR_DEFS: list[tuple[str, str, str, str]] = [
    ("orca", "OrcaSlicer", "欧卡", "--orca-bin"),
]


def run_cmd_capture(cmd: list[str], timeout: int = 30) -> str:
    try:
        res = subprocess.run(
            cmd, capture_output=True, text=True, timeout=timeout, check=False
        )
        if res.returncode == 0:
            return res.stdout.strip()
    except Exception:
        pass
    return ""


def _detect_app_version(bin_path: Path | None, sys_name: str) -> str | None:
    if bin_path is None or not bin_path.exists():
        return None
    plist = bin_path.parent.parent / "Info.plist"
    if sys_name == "Darwin" and plist.exists():
        ver = run_cmd_capture(
            ["defaults", "read", str(plist), "CFBundleShortVersionString"]
        )
        if ver:
            return ver
    ver_out = run_cmd_capture([str(bin_path), "--version"], timeout=10)
    if ver_out:
        return ver_out.splitlines()[0].strip()
    return None


def collect_environment(competitor_bins: dict[str, Path | None]) -> dict[str, Any]:
    sys_name = platform.system()
    arch = platform.machine()
    cpu_model = platform.processor() or arch
    logical_cores = os.cpu_count() or 0
    ram_gb: float | None = None
    gpu_model = "Unknown GPU"
    os_display = f"{sys_name} {platform.release()}"

    if sys_name == "Darwin":
        prod_ver = run_cmd_capture(["sw_vers", "-productVersion"])
        if prod_ver:
            os_display = f"macOS {prod_ver}"
        brand = run_cmd_capture(["sysctl", "-n", "machdep.cpu.brand_string"])
        if brand:
            cpu_model = brand
        mem_bytes = run_cmd_capture(["sysctl", "-n", "hw.memsize"])
        if mem_bytes.isdigit():
            ram_gb = round(int(mem_bytes) / (1024**3), 1)
        gpu_out = run_cmd_capture(["system_profiler", "SPDisplaysDataType"], timeout=15)
        for line in gpu_out.splitlines():
            m = re.match(r"^\s*Chipset Model:\s*(.+)$", line)
            if m:
                gpu_model = m.group(1).strip()
                break
    elif sys_name == "Windows":
        os_display = f"Windows {platform.version()}"
        ps_cpu = run_cmd_capture(
            ["powershell", "-NoProfile", "-Command", "(Get-CimInstance Win32_Processor).Name"]
        )
        if ps_cpu:
            cpu_model = ps_cpu.splitlines()[0].strip()
        ps_ram = run_cmd_capture(
            [
                "powershell",
                "-NoProfile",
                "-Command",
                "(Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory",
            ]
        )
        if ps_ram.strip().isdigit():
            ram_gb = round(int(ps_ram.strip()) / (1024**3), 1)
        ps_gpu = run_cmd_capture(
            ["powershell", "-NoProfile", "-Command", "(Get-CimInstance Win32_VideoController).Name"]
        )
        if ps_gpu:
            gpus = [g.strip() for g in ps_gpu.splitlines() if g.strip()]
            if gpus:
                gpu_model = " / ".join(gpus)
    else:
        cpuinfo = Path("/proc/cpuinfo")
        if cpuinfo.exists():
            for line in cpuinfo.read_text(errors="ignore").splitlines():
                if line.startswith("model name"):
                    cpu_model = line.split(":", 1)[1].strip()
                    break
        meminfo = Path("/proc/meminfo")
        if meminfo.exists():
            for line in meminfo.read_text(errors="ignore").splitlines():
                if line.startswith("MemTotal:"):
                    kb = int(re.findall(r"\d+", line)[0])
                    ram_gb = round(kb / (1024**2), 1)
                    break

    git_sha = run_cmd_capture(["git", "-C", str(REPO_ROOT), "rev-parse", "--short", "HEAD"])
    git_branch = run_cmd_capture(
        ["git", "-C", str(REPO_ROOT), "rev-parse", "--abbrev-ref", "HEAD"]
    )
    upstream_gitlink = run_cmd_capture(
        ["git", "-C", str(REPO_ROOT), "rev-parse", "HEAD:third_party/OrcaSlicer"]
    )
    build_type = "unknown"
    cmake_cache = BUILD_DIR / "CMakeCache.txt"
    if cmake_cache.exists():
        for line in cmake_cache.read_text(errors="ignore").splitlines():
            if line.startswith("CMAKE_BUILD_TYPE:"):
                val = line.split("=", 1)[1].strip()
                if val:
                    build_type = val
                break

    comp_meta: dict[str, dict[str, Any]] = {}
    for cid, cname, _zh, _flag in COMPETITOR_DEFS:
        cpath = competitor_bins.get(cid)
        comp_meta[cid] = {
            "name": cname,
            "bin": str(cpath) if cpath else None,
            "version": _detect_app_version(cpath, sys_name),
        }

    orca_path = competitor_bins.get("orca")
    return {
        "timestamp_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "os": os_display,
        "arch": arch,
        "cpu": cpu_model,
        "logical_cores": logical_cores,
        "ram_gb": ram_gb,
        "gpu": gpu_model,
        "git_sha": git_sha or "unknown",
        "upstream_gitlink": upstream_gitlink or None,
        "git_branch": git_branch or "unknown",
        "build_type": build_type,
        "isolation_mode": "strict_sequential_1_by_1",
        "orca_bin": str(orca_path) if orca_path else None,
        "orca_version": comp_meta["orca"]["version"],
        "competitors": comp_meta,
    }


def resolve_qt_env(base_env: dict[str, str]) -> dict[str, str]:
    env = dict(base_env)
    env.setdefault("QT_QPA_PLATFORM", "offscreen")
    cmake_cache = BUILD_DIR / "CMakeCache.txt"
    if platform.system() == "Windows" and cmake_cache.exists():
        for line in cmake_cache.read_text(errors="ignore").splitlines():
            if line.startswith("Qt6_DIR:"):
                qt_dir = Path(line.split("=", 1)[1].strip())
                # Qt6_DIR usually .../lib/cmake/Qt6 -> go up 3 levels to prefix
                qt_bin = qt_dir.parent.parent.parent / "bin"
                if qt_bin.is_dir():
                    env["PATH"] = f"{qt_bin};{env.get('PATH', '')}"
                break
    return env


def find_perfbench(explicit: str | None) -> Path:
    if explicit:
        p = Path(explicit).expanduser().resolve()
        if p.exists():
            return p
        raise FileNotFoundError(f"PerfBench not found at {p}")
    candidates = [
        BUILD_DIR / "PerfBench",
        BUILD_DIR / "PerfBench.exe",
        BUILD_DIR / "Release" / "PerfBench.exe",
    ]
    for cand in candidates:
        if cand.exists():
            return cand.resolve()
    raise FileNotFoundError(
        "PerfBench binary not found in build/. Build it first with:\n"
        "  cmake --build build --target PerfBench --parallel 8"
    )


def find_owzx_gui_bin() -> Path | None:
    candidates = [
        BUILD_DIR / "OWzxSlicer.app" / "Contents" / "MacOS" / "OWzxSlicer",
        BUILD_DIR / "OWzxSlicer",
        BUILD_DIR / "OWzxSlicer.exe",
    ]
    for cand in candidates:
        if cand.exists():
            return cand.resolve()
    return None


COMPETITOR_DEFAULT_CANDIDATES: dict[str, list[Path]] = {
    "orca": [
        Path("/Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer"),
        Path(r"C:\Program Files\OrcaSlicer\orca-slicer.exe"),
        Path(r"C:\Program Files (x86)\OrcaSlicer\orca-slicer.exe"),
    ],
}


def find_owzx_cli_bin(explicit: str | None = None) -> Path | None:
    if explicit:
        p = Path(explicit).expanduser().resolve()
        if p.exists():
            return p
        raise FileNotFoundError(f"owzx-cli not found: {p}")
    for cand in [
        BUILD_DIR / "owzx-cli",
        BUILD_DIR / "owzx-cli.exe",
        BUILD_DIR / "Release" / "owzx-cli.exe",
    ]:
        if cand.exists():
            return cand.resolve()
    return None


def find_competitor_bin(comp_id: str, explicit: str | None) -> Path | None:
    if explicit:
        p = Path(explicit).expanduser().resolve()
        if p.exists():
            return p
        raise FileNotFoundError(f"{comp_id} CLI not found: {p}")
    for cand in COMPETITOR_DEFAULT_CANDIDATES.get(comp_id, []):
        if cand.exists():
            return cand
    return None


def find_orca_bin(explicit: str | None) -> Path | None:
    return find_competitor_bin("orca", explicit)


def benchmark_model_inspection(
    owzx: Path, orca: Path, sources: dict[str, Path], out: Path, repeats: int, timeout: float
) -> dict[str, Any]:
    operations = {"owzx": (owzx, "--load"), "orca": (orca, "--info")}
    result: dict[str, Any] = {
        "timer": "monotonic process wall clock, spawn through inspection exit",
        "operations": {key: flags[1] for key, flags in operations.items()},
        "models": {},
    }
    env = {**os.environ, "QT_QPA_PLATFORM": "offscreen"}
    for n, (tier, source) in enumerate(sources.items()):
        model: dict[str, Any] = {"rounds": []}
        result["models"][tier] = model
        try:
            model["input"] = file_record(source)
        except OSError as exc:
            model["error"] = str(exc)
            continue
        for i in range(repeats):
            order = tuple(operations) if (i + n) % 2 == 0 else tuple(reversed(operations))
            folder = out / tier / f"round-{i + 1}"
            folder.mkdir(parents=True)
            samples = {}
            model["rounds"].append({"round": i + 1, "order": order, "samples": samples})
            for side in order:
                binary, flag = operations[side]
                sample = run_trial([str(binary), flag, str(source)],
                                   folder / f"{side}.log", timeout, env, measure_rss=True)
                samples[side] = sample
        for side in operations:
            samples = [trial["samples"][side] for trial in model["rounds"]
                       if trial["samples"][side]["status"] == "ok"]
            best = min(samples, key=lambda trial: trial["wall_ms"], default=None)
            model[side] = {"successful_rounds": len(samples),
                           "import_ms": best["wall_ms"] if best else None,
                           "import_peak_rss_mib": best["peak_rss_mib"] if best else None}
    result["status"] = ("complete" if all(
        model.get(side, {}).get("successful_rounds") == repeats
        for model in result["models"].values() for side in operations
    ) else "failed")
    return result


def inspection_models(comparison: dict[str, Any]) -> dict[str, Any]:
    if probes := comparison.get("import_probes"):
        return probes["models"]
    return {key: model for key, model in comparison.get("models", {}).items()
            if any("import_ms" in model.get(side, {}) for side in ("owzx", "orca"))}


def ensure_models(models_dir: Path, tiers: list[str]) -> None:
    needed = [TIER_TO_FILENAME[t] for t in tiers if t in TIER_TO_FILENAME]
    missing = [name for name in needed if not (models_dir / name).exists()]
    if not missing:
        return
    print(f"[bench] generating missing benchmark STLs in {models_dir}: {missing}")
    models_dir.mkdir(parents=True, exist_ok=True)
    res = subprocess.run(
        [sys.executable, str(GEN_MODELS_SCRIPT), str(models_dir), "--only-missing"],
        cwd=str(REPO_ROOT),
        check=False,
    )
    if res.returncode != 0:
        raise RuntimeError(f"gen_benchmark_models.py failed with code {res.returncode}")


def run_perfbench(perfbench: Path, models_dir: Path, tiers: str) -> dict[str, Any]:
    with tempfile.TemporaryDirectory(prefix="owzx_bench_") as tmpdir:
        report_path = Path(tmpdir) / "stage_report.json"
        env = resolve_qt_env(os.environ)
        env.setdefault("QT_QPA_PLATFORM", "offscreen")
        env["OWZX_PERF_LOG"] = "1"
        env["PERF_BENCH_MODELS_DIR"] = str(models_dir.resolve())
        env["PERF_BENCH_TIERS"] = tiers
        env["PERF_BENCH_SLICE"] = "1"
        env["PERF_BENCH_REPORT"] = str(report_path)
        print(f"[bench] running {perfbench.name} (tiers={tiers})...")
        t0 = time.monotonic()
        res = subprocess.run(
            [str(perfbench)],
            cwd=str(REPO_ROOT),
            env=env,
            capture_output=True,
            text=True,
            timeout=900,
            check=False,
        )
        elapsed = time.monotonic() - t0
        if res.returncode != 0:
            print(res.stdout[-2000:], file=sys.stderr)
            print(res.stderr[-2000:], file=sys.stderr)
            raise RuntimeError(f"PerfBench failed (exit {res.returncode})")
        if not report_path.exists():
            raise RuntimeError("PerfBench succeeded but stage_report.json was not created")
        print(f"[bench] PerfBench finished in {elapsed:.1f}s")
        return json.loads(report_path.read_text(encoding="utf-8"))


def aggregate_owzx_progress_stages(slice_steps_ms: dict[str, Any] | None) -> dict[str, float]:
    """Map detailed OWzx slice_steps_ms into the 8 canonical progress-bar stages."""
    if not isinstance(slice_steps_ms, dict):
        return {}
    out: dict[str, float] = {}
    for key, _pct, _en, _zh, _col, src_keys, _prefixes in PROGRESS_BAR_STAGES:
        samples = [slice_steps_ms.get(sk) for sk in src_keys if slice_steps_ms.get(sk) is not None]
        if samples:
            out[key] = sum(samples)
    return out


def _sample_rss_mib(pid: int) -> float | None:
    if platform.system() == "Windows":
        return None
    out = run_cmd_capture(["ps", "-o", "rss=", "-p", str(pid)], timeout=5)
    if out.isdigit():
        return round(int(out) / 1024.0, 1)
    return None


def run_startup_probe(gui_bin: Path, out_dir: Path) -> dict[str, Any]:
    def sample_home_rss(pid: int) -> float | None:
        time.sleep(0.6)
        return _sample_rss_mib(pid)

    probe = probe_startup(gui_bin, out_dir, on_ready=sample_home_rss)
    return probe


def run_render_probe(gui_bin: Path, models_dir: Path) -> dict[str, Any] | None:
    stl_5m = models_dir / "bench_sphere_5m.stl"
    if not stl_5m.exists():
        return None
    cmd = [str(gui_bin.resolve()), "--open-page", "prepare", "--skip-first-run",
           "--load-model", str(stl_5m.resolve())]
    rss_mib = None
    # Keep the isolated macOS profile outside the system /var -> /private/var
    # alias, so Qt and Foundation agree on the same canonical home.
    parent = BUILD_DIR.resolve() if sys.platform == "darwin" else None
    with tempfile.TemporaryDirectory(prefix="owzx-orbit-", dir=parent) as profile:
        if sys.platform == "darwin":
            profile = str(Path(profile).resolve())
        logs = Path(profile) / "logs"
        logs.mkdir()
        env = {**os.environ, "OWZX_AUTO_ORBIT": "1", "OWZX_FRAME_STATS": "1",
               "OWZX_ALLOW_MULTIPLE_INSTANCES": "1", "OWZX_DIAGNOSTIC_DIR": str(logs)}
        if sys.platform == "darwin":
            env.update(HOME=profile, CFFIXED_USER_HOME=profile, OWZX_ISOLATED_HOME=profile)
        with subprocess.Popen(cmd, cwd=str(REPO_ROOT), env=env, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, errors="replace") as proc:
            try:
                output, _ = proc.communicate(timeout=10)
                if proc.returncode != 0:
                    raise RuntimeError(f"Orbit probe exited unexpectedly ({proc.returncode})")
            except subprocess.TimeoutExpired:
                try:
                    rss_mib = _sample_rss_mib(proc.pid)
                finally:
                    proc.terminate()
                    try:
                        output, _ = proc.communicate(timeout=5)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        output, _ = proc.communicate()

    # Window animation can swap frames before the STL reaches the renderer.
    # Start warmup only after the prepare pass has actual model geometry.
    _, ready, output = output.partition("[FRAME-MODEL-READY]")
    if not ready:
        return None
    samples, swaps = [], []
    for line in output.splitlines():
        marker = re.search(r"\[(FRAME|SWAP)-STATS\]", line)
        if not marker:
            continue
        swap = marker[1] == "SWAP"
        sample = {key: float(value) for key, value in re.findall(
            r"\b(frames|elapsed_ms|p50_ms|p95_ms|max_ms|render_ms_sum)\s+(\d+(?:\.\d+)?)(?=\s|$)",
            line[marker.end():])}
        if not {"frames", "p50_ms", "p95_ms"} <= sample.keys():
            continue
        if not all(math.isfinite(v) for v in sample.values()) or not sample["frames"]:
            continue
        if swap and ("max_ms" not in sample or not sample.get("elapsed_ms")):
            continue
        (swaps if swap else samples).append(sample)
    if not samples and not swaps:
        return None
    result = {
        "intervals": samples, "warmup_intervals": int(len(samples) > 1),
        "swap_intervals": swaps, "swap_warmup_intervals": int(bool(swaps)),
        "sphere_5m_orbit_fps": None,
    }
    # Preserve single-window render timings. Swap rates require a post-warmup window.
    steady = swaps[1:]
    if steady:
        result["sphere_5m_orbit_fps"] = round(
            1000 * sum(s["frames"] for s in steady) / sum(s["elapsed_ms"] for s in steady), 1)
    for kind, tail in (("frame", samples[1:] or samples), ("swap", steady)):
        if not tail:
            continue
        for key in ("p50_ms", "p95_ms"):
            result[f"sphere_5m_{kind}_{key}"] = round(sum(s[key] for s in tail) / len(tail), 2)
        maxima = [s["max_ms"] for s in tail if "max_ms" in s]
        if maxima:
            result[f"sphere_5m_{kind}_max_ms"] = round(max(maxima), 2)
    if rss_mib is not None:
        result["sphere_5m_rss_mib"] = rss_mib
    return result


def fmt_ms(v: float | None) -> str:
    if v is None or v < 0:
        return "N/A"
    if v >= 1000.0:
        return f"{v:,.0f} ms ({v / 1000.0:.2f}s)"
    if 0.0 < v < 0.1:
        return f"{v * 1000.0:.1f} us"
    if v < 10.0:
        return f"{v:.2f} ms"
    return f"{v:.1f} ms"


def fmt_mem(v: float | None) -> str:
    if v is None or v < 0:
        return "N/A"
    return f"{v:.1f} MiB"


def fmt_delta(base: float | None, curr: float | None) -> str:
    if base is None or curr is None or base <= 0 or curr < 0:
        return "—"
    return f"{(curr - base) / base * 100:+.1f}%"


def esc(text: str) -> str:
    return html.escape(text, quote=True)


def svg_header(width: int, height: int, title: str, subtitle: str) -> list[str]:
    return [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}" role="img" aria-label="{esc(title)}">',
        "  <style>",
        '    .title { font: 700 18px -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; fill: #f8fafc; }',
        '    .sub { font: 400 12px -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; fill: #94a3b8; }',
        '    .label { font: 500 12.5px -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; fill: #e2e8f0; }',
        '    .val { font: 600 12px ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; fill: #f8fafc; }',
        '    .muted { font: 500 11px -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; fill: #94a3b8; }',
        '    .sec { font: 700 13px -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif; fill: #cbd5e1; }',
        "  </style>",
        f'  <rect x="0.5" y="0.5" width="{width - 1}" height="{height - 1}" rx="12" fill="#0f172a" stroke="#1e293b"/>',
        f'  <text x="24" y="34" class="title">{esc(title)}</text>',
        f'  <text x="24" y="54" class="sub">{esc(subtitle)}</text>',
        f'  <line x1="24" y1="68" x2="{width - 24}" y2="68" stroke="#1e293b" stroke-width="1"/>',
    ]


def generate_pipeline_stages_svg(report: dict[str, Any], out_path: Path) -> None:
    models = report.get("models", {})
    panels = [(TIER_LABELS.get(key, key), data) for key, data in models.items()]
    stages = [
        ("load_ms", "Model Load", "#38bdf8"),
        ("arrange_total_ms", "Arrange Total", "#22d3ee"),
        ("meshdata_ms", "TLV Serialize", "#60a5fa"),
        ("scene_expand_ms", "Scene Expand", "#818cf8"),
        ("pick_build_ms", "BVH Pick Build", "#a78bfa"),
        ("slice_ms", "Total Slice (Engine)", "#f59e0b"),
        ("preview_parse_ms", "Preview Parse (G-code)", "#f43f5e"),
        ("preview_recolor_ms", "View Mode Recolor", "#10b981"),
    ]
    width = 880
    panel_h = len(stages) * 32 + 44
    height = 84 + len(panels) * panel_h + 18
    lines = svg_header(
        width,
        height,
        "Pipeline Stage Latency Breakdown",
        f"{report['environment'].get('os', '?')} | {report['environment'].get('cpu', '?')} | Lower is better",
    )

    y_cur = 88
    bar_x = 200
    bar_max_w = 500
    for ptitle, mdata in panels:
        lines.append(f'  <text x="24" y="{y_cur + 14}" class="sec">{esc(ptitle)}</text>')
        y_cur += 28
        vals = [mdata.get(sk) for sk, _, _ in stages]
        max_val = max([0.001] + [v for v in vals if v is not None])
        for (_, slabel, scolor), val in zip(stages, vals):
            lines.append(f'  <text x="190" y="{y_cur + 16}" text-anchor="end" class="label">{esc(slabel)}</text>')
            lines.append(f'  <rect x="{bar_x}" y="{y_cur + 3}" width="{bar_max_w}" height="18" rx="4" fill="#1e293b"/>')
            w = val / max_val * bar_max_w if val is not None else 0.0
            if w > 0:
                lines.append(f'  <rect x="{bar_x}" y="{y_cur + 3}" width="{w:.1f}" height="18" rx="4" fill="{scolor}"/>')
            v_text = fmt_ms(val)
            lines.append(f'  <text x="{bar_x + bar_max_w + 12}" y="{y_cur + 16}" class="val">{esc(v_text)}</text>')
            y_cur += 32
        y_cur += 16

    lines.append("</svg>")
    out_path.write_text("\n".join(lines), encoding="utf-8")


def generate_large_model_scaling_svg(report: dict[str, Any], out_path: Path) -> None:
    models = report.get("models", {})
    tiers = [t for t in ["400k", "2m", "5m"] if t in models]
    metrics = [
        ("load_ms", "Model Import Load (ms)", "#38bdf8", "ms"),
        ("scene_expand_ms", "Scene Expand (ms)", "#818cf8", "ms"),
        ("pick_build_ms", "BVH Pick Build (ms)", "#f59e0b", "ms"),
        ("mem_after_expand_mib", "RSS After Expand (MiB)", "#10b981", "MiB"),
    ]
    width = 880
    height = 370
    lines = svg_header(
        width,
        height,
        "Sphere measurements",
        ", ".join(TIER_LABELS[t] for t in tiers) or "No sphere measurements",
    )

    panel_w = 195
    gap = 18
    start_x = 24
    chart_top = 112
    chart_h = 195

    for idx, (mkey, mtitle, mcolor, unit) in enumerate(metrics):
        px = start_x + idx * (panel_w + gap)
        lines.append(f'  <rect x="{px}" y="{chart_top - 26}" width="{panel_w}" height="{chart_h + 64}" rx="8" fill="#131c31" stroke="#1e293b"/>')
        lines.append(f'  <text x="{px + panel_w / 2:.1f}" y="{chart_top - 7}" text-anchor="middle" class="label">{esc(mtitle)}</text>')

        vals = [models[t].get(mkey) for t in tiers]
        max_v = max([0.001] + [v for v in vals if v is not None])
        col_w = 34
        col_gap = (panel_w - 28 - len(tiers) * col_w) / max(1, len(tiers) - 1) if len(tiers) > 1 else 0
        base_y = chart_top + chart_h - 14

        for t_i, (t, val) in enumerate(zip(tiers, vals)):
            bx = px + 14 + t_i * (col_w + col_gap)
            bh = val / max_v * (chart_h - 46) if val is not None and val > 0 else 0.0
            by = base_y - bh
            if bh > 0:
                lines.append(f'  <rect x="{bx:.1f}" y="{by:.1f}" width="{col_w}" height="{bh:.1f}" rx="4" fill="{mcolor}"/>')
            val_lbl = f"{val:.1f}" if val is not None and val >= 0 else "—"
            lines.append(f'  <text x="{bx + col_w / 2:.1f}" y="{by - 6:.1f}" text-anchor="middle" class="val">{esc(val_lbl)}</text>')
            lines.append(f'  <text x="{bx + col_w / 2:.1f}" y="{base_y + 18}" text-anchor="middle" class="muted">{esc(t.upper())}</text>')
        lines.append(f'  <text x="{px + panel_w / 2:.1f}" y="{base_y + 34}" text-anchor="middle" class="muted">({esc(unit)})</text>')

    lines.append("</svg>")
    out_path.write_text("\n".join(lines), encoding="utf-8")


def generate_slice_step_profile_svg(report: dict[str, Any], out_path: Path) -> None:
    models = report.get("models", {})
    rows = []
    for key, measurements in models.items():
        steps = measurements.get("slice_steps_ms")
        if isinstance(steps, dict) and steps:
            rows.append((TIER_LABELS.get(key, key), {k: v for k, v in steps.items() if v is not None}))

    buckets = [
        ("mesh_slicing", "Mesh Slicing", "#38bdf8", ["mesh_slicing"]),
        ("perimeters", "Perimeters", "#818cf8", ["perimeters"]),
        ("infill", "Infill", "#a78bfa", ["infill_regions", "infill_toolpath"]),
        ("support", "Support", "#10b981", ["support"]),
        ("gcode_export", "G-code Export", "#f43f5e", ["gcode_export"]),
        ("other", "Other", "#64748b", []),
    ]
    known_keys = {k for _, _, _, ks in buckets for k in ks}

    width = 880
    height = 128 + len(rows) * 66 + 44
    lines = svg_header(
        width,
        height,
        "Slicing Engine Step Profile",
        "Share of recorded step time" if rows else "No recorded steps",
    )

    # Legend at top (fits strictly within x=24..850)
    lx = 24
    ly = 90
    widths_px = [115, 110, 82, 95, 195, 80]
    for (_bid, bname, bcolor, _ks), step_w in zip(buckets, widths_px):
        lines.append(f'  <rect x="{lx}" y="{ly - 10}" width="12" height="12" rx="2" fill="{bcolor}"/>')
        lines.append(f'  <text x="{lx + 17}" y="{ly}" class="muted">{esc(bname)}</text>')
        lx += step_w

    y_cur = 126
    bar_x = 24
    bar_w = 720

    for label, steps in rows:
        total = sum(float(v) for v in steps.values())
        if total <= 0:
            continue
        lines.append(f'  <text x="{bar_x}" y="{y_cur}" class="label">{esc(label)}</text>')
        lines.append(f'  <text x="{bar_x + bar_w + 14}" y="{y_cur + 25}" class="val">{total:,.0f} ms</text>')
        y_cur += 10
        cx = float(bar_x)
        for bid, _bname, bcolor, ks in buckets:
            if bid == "other":
                val = sum(float(v) for k, v in steps.items() if k not in known_keys)
            else:
                val = sum(float(steps.get(k, 0.0)) for k in ks)
            if val <= 0:
                continue
            seg_w = (val / total) * bar_w
            lines.append(f'  <rect x="{cx:.1f}" y="{y_cur}" width="{max(1.5, seg_w):.1f}" height="24" fill="{bcolor}"/>')
            pct = (val / total) * 100.0
            if seg_w >= 46:
                lines.append(
                    f'  <text x="{cx + seg_w / 2:.1f}" y="{y_cur + 16}" text-anchor="middle" class="val">{pct:.0f}%</text>'
                )
            cx += seg_w
        if "gcode_export" in steps:
            export = steps["gcode_export"]
            lines.append(f'  <text x="{bar_x}" y="{y_cur + 39}" class="muted">gcode_export: {export:,.0f} ms ({export / total:.1%})</text>')
        y_cur += 56

    lines.append("</svg>")
    out_path.write_text("\n".join(lines), encoding="utf-8")


def generate_owzx_vs_orca_unified_svg(report: dict[str, Any], out_path: Path) -> None:
    comparison = report.get("unified_cli") or {}
    sections = [
        ("CLI model inspection · OWzx --load and Orca --info", inspection_models(comparison), "import_ms"),
        ("CLI slicing · Load, slice, and G-code export", comparison.get("models") or {}, "total_ms"),
    ]
    row_height = 48
    height = 108 + sum(36 + len(models) * row_height for _, models, _ in sections if models)
    lines = svg_header(960, height + 28, "OWzx Slicer and OrcaSlicer CLI Wall Time",
                       "Minimum successful process time across requested rounds")
    lines.append('  <text x="24" y="92" fill="#38bdf8">OWzx CLI</text>')
    lines.append('  <text x="130" y="92" fill="#f59e0b">Orca CLI</text>')
    if not any(models for _, models, _ in sections):
        lines.append('  <text x="24" y="122" class="muted">No CLI samples</text>')
    y = 108
    for title, models, field in sections:
        if not models:
            continue
        lines.append(f'  <text x="24" y="{y + 14}" class="sec">{esc(title)}</text>')
        y += 36
        max_wall = max([1.0] + [
            model.get(side, {}).get(field) or 0
            for model in models.values() for side in ("owzx", "orca")
        ])
        for tier, model in models.items():
            label = esc(TIER_LABELS.get(tier, tier))
            lines.append(f'  <text x="24" y="{y + 12}" class="label">{label}</text>')
            if field == "total_ms":
                status = esc(model.get("comparison_status", "historical observations").replace("_", " "))
                lines.append(f'  <text x="24" y="{y + 28}" class="muted">{status}</text>')
            for n, (side, color) in enumerate((("owzx", "#38bdf8"), ("orca", "#f59e0b"))):
                wall = model.get(side, {}).get(field)
                row_y = y + n * 16
                if wall is not None:
                    width = 600 * wall / max_wall
                    lines.append(f'  <rect x="220" y="{row_y}" width="{width:.1f}" height="10" fill="{color}"/>')
                text = f"{wall:.1f} ms" if wall is not None else "—"
                lines.append(f'  <text x="828" y="{row_y + 10}" fill="{color}">{text}</text>')
            y += row_height
    lines.append("</svg>")
    out_path.write_text("\n".join(lines), encoding="utf-8")


def dashboard_metrics(report: dict, baseline: dict | None) -> list[dict]:
    """Share definitions and rounding across the chart, table and interactive cards."""
    def values(data: dict) -> dict:
        models = data.get("models", {})
        m4, m5 = models.get("400k", {}), models.get("5m", {})
        stages = [m5.get(key) for key in ("load_ms", "scene_expand_ms", "pick_build_ms")]
        before, after = m4.get("mem_after_slice_mib"), m4.get("mem_after_preview_mib")
        startup = data.get("startup") or {}
        render = data.get("render_probe") or {}
        return {
            "preview_parse_400k_ms": m4.get("preview_parse_ms"),
            "preview_recolor_400k_ms": m4.get("preview_recolor_ms"),
            "preview_mem_delta_400k_mib": (after - before if after is not None and before is not None
                                          and min(after, before) > 0 else None),
            "load_expand_bvh_5m_ms": sum(stages) if all(v is not None and v >= 0 for v in stages) else None,
            "slice_400k_ms": m4.get("slice_ms"),
            "startup_marker_ms": startup.get("startup_ms") if startup.get("status") == "ok" else None,
            "orbit_5m_fps": render.get("sphere_5m_orbit_fps") if len(render.get("swap_intervals", [])) >= 2 else None,
        }

    current = values(report)
    previous = values(baseline or {})
    rows = []
    for key, label, unit in (
        ("preview_parse_400k_ms", "400k Preview Parse", "ms"),
        ("preview_recolor_400k_ms", "400k View Mode Recolor", "ms"),
        ("preview_mem_delta_400k_mib", "400k Preview RSS Delta", "MiB"),
        ("slice_400k_ms", "400k Total Slice", "ms"),
        ("load_expand_bvh_5m_ms", "5M Load + Expand + BVH", "ms"),
        ("orbit_5m_fps", "5M Orbit swaps", "FPS"),
        ("startup_marker_ms", "Startup to Home Log", "ms"),
    ):
        value, base = current[key], previous[key]
        if value is None:
            continue
        target = ROADMAP_TARGETS.get(key)

        def display(v: float | None, unit: str = unit) -> str:
            if v is None:
                return "—"
            return fmt_ms(v) if unit == "ms" else f"{v:,.1f} {unit}"

        rows.append({
            "label": label, "current": value, "baseline": base, "target": target,
            "current_text": display(value), "baseline_text": display(base),
            "delta": fmt_delta(base, value),
            "target_text": ("≥ " if unit == "FPS" else "≤ ") + display(target)
                           if target is not None else "—",
        })
    return rows


def model_layers(report: dict) -> list[list[str]]:
    native = report.get("models", {})
    paired = (report.get("unified_cli") or {}).get("models", {})

    def changes(model: dict, side: str) -> str:
        counts = []
        for trial in model.get("rounds", []):
            sample = trial["samples"].get(side, {})
            count = (sample.get("gcode") or {}).get("layer_changes")
            counts.append(str(count) if sample.get("status") == "ok" and count is not None else "—")
        return counts[0] if len(set(counts)) == 1 else ", ".join(counts) or "—"

    rows = []
    for tier in dict.fromkeys([*native, *paired]):
        count = native.get(tier, {}).get("preview_layer_count")
        rows.append([TIER_LABELS.get(tier, tier), str(count) if count is not None else "—",
                     changes(paired[tier], "owzx") if tier in paired else "—",
                     changes(paired[tier], "orca") if tier in paired else "—"])
    return rows


def generate_optimization_tracker_svg(
    report: dict[str, Any], baseline: dict[str, Any] | None, out_path: Path
) -> None:
    rows = dashboard_metrics(report, baseline)
    series = [("baseline", "Baseline", "#f59e0b"), ("current", "Current", "#38bdf8"),
              ("target", "Roadmap target", "#10b981")]
    series = [entry for entry in series if any(row[entry[0]] is not None for row in rows)]
    row_height = 22 * len(series) + 14
    lines = svg_header(880, 148 + row_height * len(rows), "OWzx performance metrics",
                       "Independent scale per metric. Preview RSS delta is measured after preview minus after slicing.")
    if not rows:
        lines.append('  <text x="24" y="96" class="label">No matching measurements</text>')
    for index, (_, name, color) in enumerate(series):
        x = 24 + index * 164
        lines.append(f'  <rect x="{x}" y="82" width="12" height="12" rx="2" fill="{color}"/>')
        lines.append(f'  <text x="{x + 17}" y="92" class="muted">{name}</text>')
    for index, row in enumerate(rows):
        y = 116 + row_height * index
        vals = [row[key] for key, _, _ in series if row[key] is not None]
        low, high = min(0, *vals), max(0, *vals)
        scale = 435 / (high - low or 1)
        zero = 250 - low * scale
        lines.append(f'  <text x="238" y="{y + 12}" text-anchor="end" class="label">{esc(row["label"])}</text>')
        for key, _, color in series:
            if row[key] is not None:
                size = row[key] * scale
                lines.append(f'  <rect x="{min(zero, zero + size):.1f}" y="{y}" width="{abs(size):.1f}" height="12" rx="3" fill="{color}"/>')
                lines.append(f'  <text x="696" y="{y + 11}" class="val">{esc(row[key + "_text"])}</text>')
            y += 22
    lines.append("</svg>")
    out_path.write_text("\n".join(lines), encoding="utf-8")


def render_markdown(report: dict[str, Any], baseline: dict[str, Any] | None, out_path: Path) -> None:
    env = report["environment"]
    models = report.get("models", {})
    env_comps = env.get("competitors") or {}
    ucli = report.get("unified_cli") or {}

    orca_ver = env.get("orca_version") or ((env_comps.get("orca") or {}).get("version"))
    orca_bin_str = env.get("orca_bin") or ((env_comps.get("orca") or {}).get("bin"))

    # Build Markdown
    md: list[str] = []
    md.append("# OWzx Slicer vs OrcaSlicer Performance Benchmark & Comparison Dashboard")
    md.append("")
    md.append("[Interactive dashboard](index.html)")
    md.append("")
    md.append("## 1. Measurement Environment")
    md.append("")
    md.append("| Field | Value |")
    md.append("|---|---|")
    md.append(f"| Timestamp (UTC) | `{env.get('timestamp_utc')}` |")
    md.append(f"| Git Revision | `{env.get('git_sha')}` (`{env.get('git_branch')}`) |")
    md.append(f"| OrcaSlicer gitlink at OWzx HEAD | `{env.get('upstream_gitlink') or 'unknown'}` |")
    md.append(f"| OS / Arch | {env.get('os')} (`{env.get('arch')}`) |")
    md.append(f"| CPU | {env.get('cpu')} ({env.get('logical_cores')} logical cores) |")
    md.append(f"| Memory / GPU | {env.get('ram_gb') or '?'} GiB RAM / {env.get('gpu')} |")
    md.append(f"| Local CMake build type | `{env.get('build_type') or 'unknown'}` |")
    if binary := report.get("perfbench"):
        md.append(f"| PerfBench SHA-256 | `{binary['sha256']}` |")
    md.append(f"| Isolation Mode | `{env.get('isolation_mode', 'unknown')}` |")
    if orca_bin_str:
        md.append(f"| OrcaSlicer (欧卡) | `{orca_ver or 'detected'}` (`{orca_bin_str}`) |")
    else:
        md.append("| OrcaSlicer (欧卡) | *Pass `--orca-bin` to run same-machine comparison* |")
    md.append("")

    md.append("## 2. Measured Workloads")
    md.append("")
    md.append("PerfBench preview layers and CLI G-code layer changes come from separate workloads. "
              "CLI counts are listed in round order when they differ. A dash denotes missing data.")
    md.append("")
    md.append("| Model | PerfBench preview layers | OWzx CLI layer changes | Orca CLI layer changes |")
    md.append("|---|---:|---:|---:|")
    for row in model_layers(report):
        md.append("| " + " | ".join(row) + " |")
    md.append("")
    md.append("## 3. Optional GUI Probes")
    md.append("")
    startup = report.get("startup") or {}
    if startup.get("status") == "ok" and startup.get("startup_ms") is not None:
        md.append(f"- Startup to the home diagnostic log marker took {fmt_ms(startup['startup_ms'])}. "
                  f"Sampled RSS was {fmt_mem(startup.get('idle_rss_mib'))}.")
    elif startup.get("cold_first_frame_ms") is not None:
        md.append(f"- Historical startup observation — {fmt_ms(startup['cold_first_frame_ms'])}. "
                  "The measurement boundary is unverified.")
    else:
        md.append(f"- Startup to home log marker — {startup.get('status', 'Not measured')} "
                  "(`--with-startup`).")
    render = report.get("render_probe") or {}
    fps = render.get("sphere_5m_orbit_fps") if len(render.get("swap_intervals", [])) >= 2 else None
    status = "Insufficient swap samples" if "render_probe" in report else "Not measured"
    rate = f"{fps:.1f} FPS" if fps is not None else status
    md.append(f"- 5M orbit frameSwapped — {rate} (`--with-render`). "
              "Window swaps exclude the first interval and do not measure display refresh. "
              "Render durations do not measure GPU execution time.")
    if render:
        for kind, label in (("frame", "Render duration"), ("swap", "Swap spacing")):
            values = [fmt_ms(render.get(f"sphere_5m_{kind}_{key}_ms")) for key in ("p50", "p95", "max")]
            md.append(f"- {label} (mean interval p50, mean interval p95, maximum) — {', '.join(values)}.")
        md.append(f"- Sampled RSS — {fmt_mem(render.get('sphere_5m_rss_mib'))}.")
    md.append("")

    md.append("## 4. CLI Measurements")
    md.append("")
    if ucli.get("status"):
        md.append(f"CLI run status — {ucli['status']}. "
                  f"Inspection — {(ucli.get('import_probes') or {}).get('status', 'not measured')}.")
    if ucli.get("error"):
        md.append(f"CLI error — {ucli['error']}")
    md.append("")
    if inspections := inspection_models(ucli):
        md.append("### Model inspection")
        md.append("")
        md.append("The two commands perform each product’s own model inspection operation. "
                  "Timing runs from process launch to exit. RSS is for the fastest successful round. "
                  "Current macOS trials use `/usr/bin/time -l` maximum resident set size.")
        md.append("")
        md.append("| Model | OWzx `--load` | Orca `--info` | OWzx Peak RSS | Orca Peak RSS |")
        md.append("|---|---:|---:|---:|---:|")
        for tier, model in inspections.items():
            owzx, orca = (model.get(key, {}) for key in ("owzx", "orca"))
            md.append(f"| {TIER_LABELS.get(tier, tier)} | {fmt_ms(owzx.get('import_ms'))} | "
                      f"{fmt_ms(orca.get('import_ms'))} | {fmt_mem(owzx.get('import_peak_rss_mib'))} | "
                      f"{fmt_mem(orca.get('import_peak_rss_mib'))} |")
        md.append("")
    if ucli.get("models"):
        md.append("### End-to-end slicing")
        md.append("")
        md.append("Minimum successfully completed wall times in milliseconds. "
                  "The ratio uses Orca wall time divided by OWzx wall time and requires "
                  "complete paired samples with equivalent effective settings and executable G-code.")
        md.append("")
        md.extend(markdown_rows(ucli, TIER_LABELS))
        if ucli.get("artifact_root"):
            md.extend(["", f"Per-round commands, logs, and G-code: `{ucli['artifact_root']}`."])
    elif not ucli:
        md.append("Pass `--orca-bin` and provide a built `owzx-cli` to run this measurement.")
    md.append("")

    md.append("## 5. OWzx Metrics")
    md.append("")
    md.append("Preview RSS delta subtracts the post-slice RSS from the post-preview RSS. "
              "Changes compare current values to the supplied baseline. Targets are independent limits.")
    md.append("")
    md.append("| Metric | Baseline | Current | Change | Roadmap target |")
    md.append("|---|---:|---:|---:|---:|")
    for row in dashboard_metrics(report, baseline):
        md.append(f"| {row['label']} | {row['baseline_text']} | {row['current_text']} | "
                  f"{row['delta']} | {row['target_text']} |")
    md.append("")

    md.append("## 6. OWzx Slicing Progress-Bar Stages Breakdown (`5% → 80%`)")
    md.append("")
    md.append("Percentages use the sum of recorded progress phases. Total slice time is measured separately.")
    md.append("")
    md.append("| Workload | `5%` Mesh (`网格分层`) | `15%` Walls (`内外墙`) | `25%` Infill Reg (`填充区域`) | `35%` Infill Path (`填充路径`) | `50%` Support (`生成支撑`) | `70%` Skirt (`裙边`) | `75%` Optimize (`优化路径`) | `80%` G-code (`生成G-code`) | Total Engine Slice / Preview |")
    md.append("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    for tkey in models:
        td = models.get(tkey)
        if not td or not isinstance(td.get("slice_steps_ms"), dict):
            continue
        agg = aggregate_owzx_progress_stages(td.get("slice_steps_ms"))
        tot = sum(agg.values())
        cells = []
        for st_key, _pct, _en, _zh, _col, _srcs, _prefs in PROGRESS_BAR_STAGES:
            v = agg.get(st_key)
            share = f" ({v / tot * 100.0:.1f}%)" if v is not None and tot > 0 else ""
            cells.append(f"{v:,.0f} ms{share}" if v is not None else "—")
        md.append(f"| **{TIER_LABELS.get(tkey, tkey)}** | {' | '.join(cells)} | **{fmt_ms(td.get('slice_ms'))}** / {fmt_ms(td.get('preview_parse_ms'))} |")
    md.append("")

    md.append("## 7. Visual Charts")
    md.append("")
    md.append("### OWzx and OrcaSlicer CLI Slicing")
    md.append("![OWzx vs OrcaSlicer Unified](charts/owzx_vs_orca_unified.svg)")
    md.append("")
    md.append("### Pipeline Stage Latency Breakdown")
    md.append("![Pipeline Stages](charts/pipeline_stages.svg)")
    md.append("")
    md.append("### Sphere measurements")
    md.append("![Large Model Scaling](charts/large_model_scaling.svg)")
    md.append("")
    md.append("### Slicing Engine Step Profile")
    md.append("![Slice Step Profile](charts/slice_step_profile.svg)")
    md.append("")
    md.append("### P1–P5 Optimization Progress Tracker")
    md.append("![Optimization Tracker](charts/optimization_tracker.svg)")
    md.append("")

    md.append("## 8. Detailed Per-Tier Measurements (`PerfBench`)")
    md.append("")
    md.append("| Model Tier | Load | Arrange Total | TLV Pack | Scene Expand | Vertices | BVH Build | Pick p50 | Slice | Preview Parse | Mode Recolor | RSS After Expand | RSS After Preview |")
    md.append("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    for key in models:
        d = models.get(key)
        if not d:
            continue
        verts = d.get("scene_vertex_count")
        verts_s = f"{int(verts):,}" if verts is not None else "—"
        md.append(
            f"| **{TIER_LABELS.get(key, key)}** | "
            f"{fmt_ms(d.get('load_ms'))} | "
            f"{fmt_ms(d.get('arrange_total_ms'))} | "
            f"{fmt_ms(d.get('meshdata_ms'))} | "
            f"{fmt_ms(d.get('scene_expand_ms'))} | "
            f"{verts_s} | "
            f"{fmt_ms(d.get('pick_build_ms'))} | "
            f"{fmt_ms(d.get('pick_ray_p50_ms'))} | "
            f"{fmt_ms(d.get('slice_ms'))} | "
            f"{fmt_ms(d.get('preview_parse_ms'))} | "
            f"{fmt_ms(d.get('preview_recolor_ms'))} | "
            f"{fmt_mem(d.get('mem_after_expand_mib'))} | "
            f"{fmt_mem(d.get('mem_after_preview_mib'))} |"
        )
    md.append("")

    md.append("## 9. Example commands")
    md.append("")
    md.append("Use a fresh output directory for each run. Supply a comparable same-host baseline with "
              "`--baseline`. GUI probes require `--with-render` or `--with-startup`.")
    cli_args = ""
    if ucli.get("requested_tiers"):
        cli_args = " --cli-tiers " + " ".join(ucli["requested_tiers"]) + f" --cli-repeats {ucli['repeats']}"
    options = f"--tiers {','.join(models)}" + cli_args
    md.append("")
    md.append("### macOS")
    md.append("```bash")
    md.append("cmake --build build --parallel")
    md.append("python3 scripts/perf/run_benchmark_dashboard.py \\")
    md.append(f"  {options} \\")
    md.append("  --owzx-cli build/owzx-cli \\")
    md.append("  --orca-bin /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer")
    md.append("```")
    md.append("")
    md.append("### Windows (PowerShell)")
    md.append("```powershell")
    md.append("powershell -NoProfile -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1")
    md.append("python scripts/perf/run_benchmark_dashboard.py `")
    md.append(f"  {options} `")
    md.append('  --owzx-cli "build\\owzx-cli.exe" `')
    md.append('  --orca-bin "C:\\Program Files\\OrcaSlicer\\orca-slicer.exe"')
    md.append("```")
    md.append("")
    md.append("### CLI measurement")
    md.append("")
    if ucli.get("requested_tiers"):
        md.append("Each paired slicing workload uses a shared single-plate 3MF and explicitly supplied profiles. "
                  "Sequential runs alternate which CLI goes first. The timer covers process launch "
                  "through G-code export and exit. The JSON records all trials and output checks.")
    else:
        md.append("No paired slicing trial specification was recorded.")
    md.append("")

    out_path.write_text("\n".join(md), encoding="utf-8")


def _safe_json_for_script(obj: Any) -> str:
    return json.dumps(obj, ensure_ascii=False).replace("</", "<\\/")


def generate_html_dashboard(
    report: dict[str, Any], baseline: dict[str, Any] | None, out_path: Path
) -> None:
    report_js = _safe_json_for_script(report)
    baseline_js = _safe_json_for_script(baseline)
    html_doc = """<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1" />
  <title>OWzx Slicer · P1–P5 Performance Telemetry Dashboard</title>
  <style>
    :root {
      --bg: #0b1120;
      --surface: #0f172a;
      --card: #131c31;
      --border: #1e293b;
      --border-hi: #334155;
      --text: #f8fafc;
      --muted: #94a3b8;
      --subtle: #64748b;
      --cyan: #38bdf8;
      --emerald: #10b981;
      --amber: #f59e0b;
      --rose: #f43f5e;
      --indigo: #818cf8;
      --violet: #a78bfa;
      --mono: ui-monospace, SFMono-Regular, Menlo, Consolas, "Liberation Mono", monospace;
      --sans: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, "Helvetica Neue", Arial, sans-serif;
    }
    * { box-sizing: border-box; }
    html, body {
      margin: 0;
      padding: 0;
      background: radial-gradient(1200px 600px at 15% -10%, rgba(56, 189, 248, 0.08), transparent 60%),
                  radial-gradient(900px 500px at 90% 0%, rgba(16, 185, 129, 0.06), transparent 55%),
                  var(--bg);
      color: var(--text);
      font-family: var(--sans);
      line-height: 1.5;
      -webkit-font-smoothing: antialiased;
    }
    .wrap {
      max-width: 1260px;
      margin: 0 auto;
      padding: 28px 20px 64px;
    }
    .topbar {
      display: flex;
      flex-wrap: wrap;
      justify-content: space-between;
      align-items: flex-start;
      gap: 16px;
      padding-bottom: 20px;
      border-bottom: 1px solid var(--border);
      margin-bottom: 24px;
    }
    .brand h1 {
      margin: 0 0 6px;
      font-size: 24px;
      font-weight: 700;
      letter-spacing: -0.02em;
    }
    .brand p {
      margin: 0;
      color: var(--muted);
      font-size: 13.5px;
    }
    .actions {
      display: flex;
      gap: 10px;
      align-items: center;
      flex-wrap: wrap;
    }
    .btn {
      background: var(--card);
      color: var(--text);
      border: 1px solid var(--border-hi);
      border-radius: 8px;
      padding: 7px 13px;
      font-size: 12.5px;
      font-weight: 600;
      cursor: pointer;
      transition: border-color 0.15s, background 0.15s;
      text-decoration: none;
    }
    .btn:hover {
      border-color: var(--cyan);
      background: #17233d;
    }
    .btn.active {
      border-color: var(--cyan);
      color: var(--cyan);
      background: rgba(56, 189, 248, 0.12);
    }
    .env-bar {
      display: flex;
      flex-wrap: wrap;
      gap: 8px;
      margin-bottom: 24px;
    }
    .pill {
      background: var(--surface);
      border: 1px solid var(--border);
      border-radius: 999px;
      padding: 4px 12px;
      font-size: 12px;
      color: var(--muted);
      font-variant-numeric: tabular-nums;
    }
    .pill strong {
      color: var(--text);
      font-weight: 600;
    }
    .section-title {
      font-size: 15px;
      font-weight: 700;
      text-transform: uppercase;
      letter-spacing: 0.06em;
      color: var(--muted);
      margin: 28px 0 12px;
    }
    .kpi-grid {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(260px, 1fr));
      gap: 14px;
    }
    .kpi-card {
      background: var(--surface);
      border: 1px solid var(--border);
      border-radius: 12px;
      padding: 16px 18px;
      display: flex;
      flex-direction: column;
      justify-content: space-between;
      gap: 8px;
    }
    .kpi-head {
      display: flex;
      justify-content: space-between;
      align-items: center;
      gap: 8px;
    }
    .kpi-label {
      font-size: 12.5px;
      font-weight: 600;
      color: var(--muted);
    }
    .badge {
      font-family: var(--mono);
      font-size: 11px;
      font-weight: 700;
      padding: 2px 8px;
      border-radius: 999px;
      background: rgba(16, 185, 129, 0.14);
      color: var(--emerald);
      border: 1px solid rgba(16, 185, 129, 0.35);
      white-space: nowrap;
    }
    .badge.info {
      background: rgba(56, 189, 248, 0.14);
      color: var(--cyan);
      border-color: rgba(56, 189, 248, 0.35);
    }
    .kpi-val {
      font-family: var(--mono);
      font-size: 25px;
      font-weight: 700;
      font-variant-numeric: tabular-nums;
      color: var(--text);
    }
    .kpi-sub {
      font-size: 12px;
      color: var(--muted);
      font-family: var(--mono);
    }
    .panel {
      background: var(--surface);
      border: 1px solid var(--border);
      border-radius: 12px;
      padding: 18px 20px;
    }
    .tier-tabs {
      display: flex;
      flex-wrap: wrap;
      gap: 8px;
      margin-bottom: 16px;
    }
    .legend {
      display: flex;
      flex-wrap: wrap;
      gap: 16px;
      font-size: 12px;
      color: var(--muted);
      margin-bottom: 14px;
    }
    .legend-item {
      display: inline-flex;
      align-items: center;
      gap: 6px;
    }
    .dot {
      width: 10px;
      height: 10px;
      border-radius: 3px;
      display: inline-block;
    }
    .stage-row {
      display: grid;
      grid-template-columns: 180px 1fr 180px;
      align-items: center;
      gap: 14px;
      padding: 9px 0;
      border-top: 1px solid rgba(30, 41, 59, 0.65);
    }
    .stage-row:first-child { border-top: none; }
    .stage-name {
      font-size: 13px;
      font-weight: 600;
      color: #e2e8f0;
    }
    .bars-col {
      display: flex;
      flex-direction: column;
      gap: 5px;
    }
    .bar-track {
      height: 11px;
      background: var(--card);
      border-radius: 4px;
      overflow: hidden;
    }
    .bar-fill {
      height: 100%;
      border-radius: 4px;
      transition: width 0.35s ease;
    }
    .bar-fill.base { background: var(--amber); }
    .bar-fill.curr { background: var(--cyan); }
    .stage-nums {
      font-family: var(--mono);
      font-size: 12px;
      text-align: right;
      font-variant-numeric: tabular-nums;
      color: #cbd5e1;
    }
    .stage-nums .spd {
      display: block;
      font-size: 11px;
      color: var(--emerald);
      font-weight: 700;
    }
    .step-row {
      margin-bottom: 16px;
    }
    .step-head {
      display: flex;
      justify-content: space-between;
      font-size: 13px;
      font-weight: 600;
      margin-bottom: 6px;
    }
    .step-stack {
      height: 26px;
      display: flex;
      border-radius: 6px;
      overflow: hidden;
      background: var(--card);
      border: 1px solid var(--border);
    }
    .step-seg {
      height: 100%;
      display: flex;
      align-items: center;
      justify-content: center;
      font-family: var(--mono);
      font-size: 11px;
      font-weight: 700;
      color: #0b1120;
      cursor: crosshair;
      transition: filter 0.15s;
    }
    .step-seg:hover { filter: brightness(1.15); }
    .step-foot {
      margin-top: 5px;
      font-size: 12px;
      color: var(--muted);
      font-family: var(--mono);
    }
    .gallery-grid {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(310px, 1fr));
      gap: 16px;
    }
    .shot-card {
      background: var(--surface);
      border: 1px solid var(--border);
      border-radius: 12px;
      overflow: hidden;
      cursor: zoom-in;
      transition: border-color 0.15s, transform 0.15s;
    }
    .shot-card:hover {
      border-color: var(--cyan);
      transform: translateY(-2px);
    }
    .shot-card img {
      width: 100%;
      height: 210px;
      object-fit: cover;
      display: block;
      background: #070b14;
    }
    .shot-cap {
      padding: 12px 14px;
    }
    .shot-cap h4 {
      margin: 0 0 4px;
      font-size: 13.5px;
    }
    .shot-cap p {
      margin: 0;
      font-size: 12px;
      color: var(--muted);
    }
    .table-wrap {
      overflow-x: auto;
    }
    .comp-bar {
      display: flex;
      flex-wrap: wrap;
      gap: 8px;
      margin-bottom: 16px;
    }
    .comp-pill {
      display: inline-flex;
      align-items: center;
      gap: 7px;
      background: var(--card);
      border: 1px solid var(--border-hi);
      border-radius: 999px;
      padding: 5px 12px;
      font-size: 12px;
    }
    .stage4-bar-bg {
      height: 7px;
      background: var(--card);
      border-radius: 4px;
      overflow: hidden;
      min-width: 110px;
      margin-top: 4px;
    }
    .stage4-bar-fg {
      height: 100%;
      border-radius: 4px;
    }
    .pending-cell {
      color: var(--subtle);
      font-style: italic;
    }
    table {
      width: 100%;
      border-collapse: collapse;
      font-size: 12.5px;
      font-variant-numeric: tabular-nums;
    }
    th, td {
      padding: 9px 10px;
      border-bottom: 1px solid var(--border);
      text-align: right;
      white-space: nowrap;
    }
    th:first-child, td:first-child { text-align: left; }
    th {
      color: var(--muted);
      font-weight: 600;
      font-size: 11.5px;
      text-transform: uppercase;
      letter-spacing: 0.04em;
    }
    td { font-family: var(--mono); }
    td:first-child { font-family: var(--sans); font-weight: 600; }
    .tooltip {
      position: fixed;
      pointer-events: none;
      background: #020617;
      border: 1px solid var(--border-hi);
      border-radius: 8px;
      padding: 8px 10px;
      font-size: 12px;
      font-family: var(--mono);
      color: var(--text);
      box-shadow: 0 10px 30px rgba(0, 0, 0, 0.5);
      display: none;
      z-index: 50;
    }
    .modal {
      position: fixed;
      inset: 0;
      background: rgba(2, 6, 23, 0.88);
      display: none;
      align-items: center;
      justify-content: center;
      padding: 24px;
      z-index: 100;
    }
    .modal.open { display: flex; }
    .modal img {
      max-width: 96vw;
      max-height: 88vh;
      border-radius: 10px;
      border: 1px solid var(--border-hi);
    }
    .footer {
      margin-top: 32px;
      padding-top: 16px;
      border-top: 1px solid var(--border);
      color: var(--subtle);
      font-size: 12px;
      display: flex;
      justify-content: space-between;
      flex-wrap: wrap;
      gap: 10px;
    }
    .footer a { color: var(--cyan); text-decoration: none; }
    .footer a:hover { text-decoration: underline; }
    @media (max-width: 720px) {
      .stage-row { grid-template-columns: 1fr; gap: 6px; }
      .stage-nums { text-align: left; }
    }
  </style>
</head>
<body>
  <div class="wrap">
    <header class="topbar">
      <div class="brand">
        <h1 id="title-main">OWzx Slicer · P1–P5 Performance Telemetry</h1>
        <p id="subtitle-main">Native stage measurements and CLI trials</p>
      </div>
      <div class="actions">
        <button class="btn" id="btn-lang" type="button">中文 / EN</button>
        <button class="btn" id="btn-copy" type="button">Copy JSON</button>
        <a class="btn" href="README.md">Markdown Report</a>
      </div>
    </header>

    <div class="env-bar" id="env-bar"></div>
    <div class="comp-bar" id="comp-bar"></div>

    <div class="section-title" id="sec-kpi">Measured OWzx metrics</div>
    <section class="kpi-grid" id="kpi-grid"></section>

    <div class="section-title" id="sec-layers">Measured workloads</div>
    <section class="panel table-wrap"><table id="model-layers"></table></section>

    <div class="section-title" id="sec-uimport">CLI Model Inspection</div>
    <section class="panel table-wrap">
      <table id="unified-import-table"></table>
    </section>

    <div class="section-title" id="sec-uslice">End-to-End CLI Slicing</div>
    <section class="panel table-wrap">
      <table id="unified-slice-table"></table>
    </section>

    <div class="section-title" id="sec-stage8">OWzx 8 Progress-Bar Slicing Stages (5% → 80%)</div>
    <section class="panel">
      <div class="tier-tabs" id="stage4-tabs"></div>
      <div class="table-wrap">
        <table id="stage4-table"></table>
      </div>
    </section>

    <div class="section-title" id="sec-compare">Stage Latency Comparator by Model Tier</div>
    <section class="panel">
      <div class="tier-tabs" id="tier-tabs"></div>
      <div class="legend">
        <span class="legend-item"><span class="dot" style="background:var(--amber)"></span><span id="leg-base">Baseline</span></span>
        <span class="legend-item"><span class="dot" style="background:var(--cyan)"></span><span id="leg-curr">Current</span></span>
      </div>
      <div id="compare-rows"></div>
    </section>

    <div class="section-title" id="sec-steps">Slicing Engine Step Breakdown (`slice_steps_ms`)</div>
    <section class="panel">
      <div class="legend" id="step-legend"></div>
      <div id="step-bars"></div>
    </section>

    <div class="section-title" id="sec-gallery">Reference images from project documentation</div>
    <section class="gallery-grid" id="gallery-grid"></section>

    <div class="section-title" id="sec-table">Full Per-Tier Measurements</div>
    <section class="panel table-wrap">
      <table id="full-table"></table>
    </section>

    <footer class="footer">
      <span>Generated by <code>scripts/perf/run_benchmark_dashboard.py</code></span>
      <span>See the Markdown report for reproduction instructions.</span>
    </footer>
  </div>

  <div class="tooltip" id="tooltip"></div>
  <div class="modal" id="modal" aria-hidden="true"><img id="modal-img" alt="Showcase preview" /></div>

  <script>
    const REPORT_DATA = __REPORT_JSON__;
    const BASELINE_DATA = __BASELINE_JSON__;
    const KPI_ROWS = __METRIC_ROWS__;
    const MODEL_LAYERS = __MODEL_LAYERS__;

    const I18N = {
      en: {
        title: "OWzx Slicer vs OrcaSlicer · Performance Telemetry",
        subtitle: "Native stage measurements and paired CLI slicing trials",
        secKpi: "Measured OWzx metrics",
        secUImport: "CLI Model Inspection",
        secUSlice: "End-to-End CLI Slicing",
        secStage8: "OWzx 8 Progress-Bar Slicing Stages (5% → 80%)",
        secCompare: "Stage Latency Comparator by Model Tier",
        secSteps: "Slicing Engine Step Breakdown (slice_steps_ms)",
        secGallery: "Reference images from project documentation",
        secTable: "Full Per-Tier Measurements",
        legBase: "Baseline",
        legCurr: "Current",
        shots: [
          { src: "__SHOWCASE_DIR__/prepare_5m_metal.png", title: "5M-Triangle Sphere (QRhi Metal)", desc: "Chunked GPU cache + frustum-culled instancing + Studio PBR shading & soft ground shadow." },
          { src: "__SHOWCASE_DIR__/preview_instanced_metal.png", title: "GPU-Instanced G-code Preview", desc: "32 B/seg hardware instancing + O(1) UBO LUT recolor + live toolhead scrubber." },
          { src: "__SHOWCASE_DIR__/prepare_tower_metal.png", title: "Overhang Tower on Textured PEI Plate", desc: "Native Qt 6.12 QML workspace + Creality K1C PEI bed + parallel SAH BVH picking." }
        ]
      },
      zh: {
        title: "OWzx Slicer vs OrcaSlicer · 性能实测看板",
        subtitle: "原生阶段实测与两端 CLI 切片分轮记录",
        secKpi: "OWzx 实测指标",
        secUImport: "CLI 模型查看",
        secUSlice: "CLI 端到端切片",
        secStage8: "OWzx 切片进度条 8 大阶段拆解（5% → 80%）",
        secCompare: "分模型梯度全阶段耗时对比",
        secSteps: "切片引擎各阶段占比分布（slice_steps_ms）",
        secGallery: "项目文档参考图",
        secTable: "全梯度实测明细表",
        legBase: "基线",
        legCurr: "当前实测",
        shots: [
          { src: "__SHOWCASE_DIR__/prepare_5m_metal.png", title: "500 万面球体（QRhi Metal）", desc: "分块 GPU 缓存 + 视锥裁剪硬件实例化 + Studio PBR 材质与地面软阴影。" },
          { src: "__SHOWCASE_DIR__/preview_instanced_metal.png", title: "GPU 硬件实例化刀路预览", desc: "每段仅 32 字节实例数据 + O(1) UBO 调色板即时重着色。" },
          { src: "__SHOWCASE_DIR__/prepare_tower_metal.png", title: "悬垂塔与纹理 PEI 热床", desc: "全原生 Qt 6.12 QML 界面 + 并行 SAH BVH 拾取 + K1C PEI 热床。" }
        ]
      }
    };

    const TIER_NAMES = {
      "400k": "400k Sphere",
      "orca_real": "Orca Mascot (3MF)",
      "tower": "Overhang Tower",
      "jumbo": "Jumbo 196mm",
      "grid": "20x100k Grid (2M)",
      "5m": "5M Sphere",
      "multiplate": "4-Plate Batch",
      "2m": "2M Sphere",
      "block": "Block20XY"
    };

    const PROGRESS_STAGES = [
      { key: "mesh_slicing", pct: "5%", en: "Slicing mesh", zh: "网格分层", color: "#38bdf8", keys: ["mesh_slicing"] },
      { key: "perimeters", pct: "15%", en: "Generating walls", zh: "生成内外墙", color: "#818cf8", keys: ["perimeters"] },
      { key: "infill_regions", pct: "25%", en: "Generating infill regions", zh: "生成填充区域", color: "#a78bfa", keys: ["infill_regions"] },
      { key: "infill_toolpath", pct: "35%", en: "Generating infill toolpath", zh: "生成填充路径", color: "#c084fc", keys: ["infill_toolpath", "z_contouring"] },
      { key: "support", pct: "50%", en: "Generating support", zh: "生成支撑", color: "#10b981", keys: ["support"] },
      { key: "skirt_brim", pct: "70%", en: "Generating skirt & brim", zh: "生成裙边和底边", color: "#34d399", keys: ["skirt_brim"] },
      { key: "path_optimization", pct: "75%", en: "Optimizing toolpath", zh: "优化路径", color: "#f59e0b", keys: ["path_optimization", "overhang_lift"] },
      { key: "gcode_export", pct: "80%", en: "Generating G-code", zh: "生成 G-code", color: "#f43f5e", keys: ["gcode_export"] }
    ];

    const COMPETITORS = [
      { id: "orca", en: "OrcaSlicer", zh: "欧卡", color: "#f59e0b", flag: "--orca-bin" }
    ];

    let activeStage4Tier = "400k";

    const STAGE_DEFS = [
      ["load_ms", "Model Load"],
      ["arrange_total_ms", "Arrange Total"],
      ["meshdata_ms", "TLV Serialize"],
      ["scene_expand_ms", "Scene Expand"],
      ["pick_build_ms", "BVH Pick Build"],
      ["slice_ms", "Slice Engine Total"],
      ["preview_parse_ms", "G-code Preview Parse"],
      ["preview_recolor_ms", "View Mode Recolor"]
    ];

    const STEP_BUCKETS = [
      { id: "mesh_slicing", label: "Mesh Slicing", color: "#38bdf8", keys: ["mesh_slicing"] },
      { id: "perimeters", label: "Perimeters", color: "#818cf8", keys: ["perimeters"] },
      { id: "infill", label: "Infill", color: "#a78bfa", keys: ["infill_regions", "infill_toolpath"] },
      { id: "support", label: "Support", color: "#10b981", keys: ["support"] },
      { id: "gcode_export", label: "G-code Export", color: "#f43f5e", keys: ["gcode_export"] },
      { id: "other", label: "Other", color: "#64748b", keys: [] }
    ];

    let lang = "en";
    let activeTier = "400k";

    function fmtMs(v) {
      if (v === null || v === undefined || v < 0) return "N/A";
      if (v >= 1000) return `${v.toLocaleString(undefined, { maximumFractionDigits: 0 })} ms`;
      if (v > 0 && v < 0.1) return `${(v * 1000).toFixed(1)} us`;
      if (v < 10) return `${v.toFixed(2)} ms`;
      return `${v.toFixed(1)} ms`;
    }

    function fmtSpeedup(base, curr) {
      if (!base || base <= 0 || curr === null || curr === undefined || curr < 0) return null;
      const pct = ((curr - base) / base) * 100;
      return (pct > 0 ? "+" : "") + pct.toFixed(1) + "%";
    }

    function renderEnv() {
      const e = REPORT_DATA.environment || {};
      const items = [
        ["OS", `${e.os || "?"} (${e.arch || "?"})`],
        ["CPU", `${e.cpu || "?"} · ${e.logical_cores || "?"} cores`],
        ["RAM / GPU", `${e.ram_gb || "?"} GiB · ${e.gpu || "?"}`],
        ["Git", `${e.git_sha || "?"} (${e.git_branch || "?"})`],
        ["Build", e.build_type || "?"],
        ["OrcaSlicer gitlink at HEAD", e.upstream_gitlink || "?"],
        ["Startup log", REPORT_DATA.startup?.status ||
          (Number.isFinite(REPORT_DATA.startup?.cold_first_frame_ms) ? "Historical" : "Not measured")],
        ["Window swaps (not display refresh or GPU time)", REPORT_DATA.render_probe?.swap_intervals?.length >= 2 && Number.isFinite(REPORT_DATA.render_probe?.sphere_5m_orbit_fps) ? "Measured" :
          ("render_probe" in REPORT_DATA ? "Insufficient swap samples" : "Not measured")],
        ["UTC", e.timestamp_utc || "?"]
      ];
      const el = document.getElementById("env-bar");
      el.innerHTML = "";
      items.forEach(([k, v]) => {
        const span = document.createElement("span");
        span.className = "pill";
        const b = document.createElement("strong");
        b.textContent = k + ": ";
        span.appendChild(b);
        span.appendChild(document.createTextNode(String(v)));
        el.appendChild(span);
      });
    }

    function aggStages(steps) {
      const out = {};
      if (!steps) return out;
      PROGRESS_STAGES.forEach(st => {
        const values = st.keys.map(sk => steps[sk]).filter(Number.isFinite);
        if (values.length) out[st.key] = values.reduce((a, b) => a + b, 0);
      });
      return out;
    }

    function renderCompStatus() {
      const bar = document.getElementById("comp-bar");
      const ucli = REPORT_DATA.unified_cli || {};
      bar.innerHTML = "";
      const makePill = (dotColor, title, detail) => {
        const div = document.createElement("div");
        div.className = "comp-pill";
        div.innerHTML = `<span class="dot" style="background:${dotColor}"></span><strong></strong><span></span>`;
        div.querySelector("strong").textContent = title;
        div.querySelector("span:last-child").textContent = detail;
        bar.appendChild(div);
      };
      makePill("#38bdf8", "OWzx Slicer", "PerfBench · " + Object.keys(REPORT_DATA.models || {}).length);
      const orcaVer = (REPORT_DATA.environment && REPORT_DATA.environment.orca_version) || "";
      const orcaLive = Object.values(ucli.models || {}).some(m => m.orca?.successful_rounds > 0);
      const lbl = lang === "zh" ? `OrcaSlicer ${orcaVer} (欧卡)`.trim() : `OrcaSlicer ${orcaVer}`.trim();
      const det = ucli.status || (orcaLive ? "CLI measurements available" : "No CLI samples");
      makePill("#f59e0b", lbl, det);
    }

    function renderCliTable(id, columns, rows) {
      const table = document.getElementById(id);
      table.innerHTML = "";
      const head = table.createTHead().insertRow();
      columns.forEach(label => {
        const th = document.createElement("th");
        th.textContent = label;
        head.appendChild(th);
      });
      const body = table.createTBody();
      rows.forEach(values => {
        const row = body.insertRow();
        values.forEach(value => {
          row.insertCell().textContent = value;
        });
      });
      if (!body.rows.length) {
        const cell = body.insertRow().insertCell();
        cell.colSpan = columns.length;
        cell.textContent = lang === "zh" ? "暂无 CLI 样本" : "No CLI samples";
      }
    }

    function renderUnifiedCli() {
      document.getElementById("sec-layers").textContent = lang === "zh"
        ? "原生预览层数与 CLI 分轮换层次数" : "Native preview layers and CLI layer changes per round";
      renderCliTable("model-layers", lang === "zh"
        ? ["场景", "PerfBench 预览层数", "OWzx CLI 换层", "Orca CLI 换层"]
        : ["Model", "PerfBench preview layers", "OWzx CLI layer changes", "Orca CLI layer changes"], MODEL_LAYERS);
      const cli = REPORT_DATA.unified_cli || {};
      const models = cli.models || {};
      const imports = cli.import_probes?.models || Object.fromEntries(
        Object.entries(models).filter(([, model]) =>
          [model.owzx, model.orca].some(record => record && "import_ms" in record))
      );
      const rss = value => Number.isFinite(value) ? `${value.toFixed(1)} MiB` : "—";
      const importLabels = lang === "zh"
        ? ["场景", "OWzx --load", "Orca --info", "OWzx 峰值内存", "Orca 峰值内存"]
        : ["Model", "OWzx --load", "Orca --info", "OWzx Peak RSS", "Orca Peak RSS"];
      renderCliTable("unified-import-table", importLabels,
        Object.entries(imports).map(([key, model]) => [
          TIER_NAMES[key] || key, fmtMs(model.owzx?.import_ms), fmtMs(model.orca?.import_ms),
          rss(model.owzx?.import_peak_rss_mib), rss(model.orca?.import_peak_rss_mib)
        ]));
      const sliceLabels = lang === "zh"
        ? ["场景", "OWzx 全链路", "Orca 全链路", "工作负载校验", "Orca / OWzx"]
        : ["Model", "OWzx CLI wall", "Orca CLI wall", "Workload check", "Orca / OWzx"];
      renderCliTable("unified-slice-table", sliceLabels,
        Object.entries(models).map(([key, model]) => {
          const status = model.comparison_status ?? "historical observations";
          const ratio = status === "equivalent" && Number.isFinite(model.orca_over_owzx)
            ? `${model.orca_over_owzx.toFixed(2)}x` : "—";
          return [TIER_NAMES[key] || key, fmtMs(model.owzx?.total_ms), fmtMs(model.orca?.total_ms),
                  status.replaceAll("_", " "), ratio];
        }));
    }

    function renderStage8Owzx() {
      const m = REPORT_DATA.models || {};
      const tiers = Object.keys(m).filter(t => m[t] && m[t].slice_steps_ms);
      if (!tiers.includes(activeStage4Tier) && tiers.length) activeStage4Tier = tiers[0];

      const tabs = document.getElementById("stage4-tabs");
      tabs.innerHTML = "";
      tiers.forEach(t => {
        const btn = document.createElement("button");
        btn.type = "button";
        btn.className = "btn" + (t === activeStage4Tier ? " active" : "");
        btn.textContent = TIER_NAMES[t] || t;
        btn.onclick = () => { activeStage4Tier = t; renderStage8Owzx(); };
        tabs.appendChild(btn);
      });

      const tbl = document.getElementById("stage4-table");
      tbl.innerHTML = "";
      const td = m[activeStage4Tier] || {};
      const oAgg = aggStages(td.slice_steps_ms);
      const oTot = Object.values(oAgg).reduce((a, b) => a + b, 0);

      const thead = document.createElement("thead");
      const htr = document.createElement("tr");
      const headers = [
        lang === "zh" ? "进度%" : "Prog",
        lang === "zh" ? "切片进度条阶段" : "Progress-Bar Stage",
        lang === "zh" ? "OWzx Slicer 耗时与占比" : "OWzx Slicer Duration & Share"
      ];
      headers.forEach((h, i) => {
        const th = document.createElement("th");
        if (i <= 1) th.style.textAlign = "left";
        th.textContent = h;
        htr.appendChild(th);
      });
      thead.appendChild(htr);
      tbl.appendChild(thead);

      const tbody = document.createElement("tbody");
      PROGRESS_STAGES.forEach(st => {
        const tr = document.createElement("tr");
        const tdPct = document.createElement("td");
        tdPct.style.textAlign = "left";
        tdPct.textContent = st.pct;
        const tdName = document.createElement("td");
        tdName.style.textAlign = "left";
        tdName.textContent = lang === "zh" ? `${st.zh} (${st.en})` : `${st.en} (${st.zh})`;
        const tdOwzx = document.createElement("td");
        const val = oAgg[st.key];
        const pct = val !== undefined && oTot > 0 ? (val / oTot) * 100 : 0;
        tdOwzx.innerHTML = `<span></span><div class="stage4-bar-bg"><div class="stage4-bar-fg" style="width:${Math.min(100, pct).toFixed(1)}%;background:${st.color}"></div></div>`;
        tdOwzx.querySelector("span").textContent = val === undefined ? "—" :
          fmtMs(val) + (oTot > 0 ? " (" + pct.toFixed(1) + "%)" : "");

        tr.appendChild(tdPct);
        tr.appendChild(tdName);
        tr.appendChild(tdOwzx);
        tbody.appendChild(tr);
      });

      const sumTr = document.createElement("tr");
      sumTr.style.fontWeight = "700";
      [
        "—",
        lang === "zh" ? "总切片 / 预览解析" : "Total Slice / Preview Parse",
        `${fmtMs(td.slice_ms)} / ${fmtMs(td.preview_parse_ms)}`
      ].forEach((txt, idx) => {
        const cell = document.createElement("td");
        if (idx <= 1) cell.style.textAlign = "left";
        cell.textContent = txt;
        sumTr.appendChild(cell);
      });
      tbody.appendChild(sumTr);
      tbl.appendChild(tbody);
    }

    function renderKpis() {
      const cards = KPI_ROWS.map(row => ({
        label: row.label, val: row.current_text, info: row.baseline === null,
        badge: row.baseline !== null ? row.delta : "Measured",
        sub: [row.baseline !== null ? "Baseline " + row.baseline_text : "",
              row.target !== null ? "Target " + row.target_text : ""].filter(Boolean).join(" · ")
      }));
      const grid = document.getElementById("kpi-grid");
      grid.innerHTML = "";
      cards.forEach(c => {
        const card = document.createElement("div");
        card.className = "kpi-card";
        card.innerHTML = `<div class="kpi-head"><span class="kpi-label"></span><span class="badge ${c.info ? "info" : ""}"></span></div><div class="kpi-val"></div><div class="kpi-sub"></div>`;
        card.querySelector(".kpi-label").textContent = c.label;
        card.querySelector(".badge").textContent = c.badge;
        card.querySelector(".kpi-val").textContent = c.val;
        card.querySelector(".kpi-sub").textContent = c.sub;
        grid.appendChild(card);
      });
    }

    function renderComparator() {
      const m = REPORT_DATA.models || {};
      const b = (BASELINE_DATA && BASELINE_DATA.models) || {};
      const avail = Object.keys(m);
      if (!avail.includes(activeTier) && avail.length) activeTier = avail[0];

      const tabs = document.getElementById("tier-tabs");
      tabs.innerHTML = "";
      avail.forEach(t => {
        const btn = document.createElement("button");
        btn.type = "button";
        btn.className = "btn" + (t === activeTier ? " active" : "");
        btn.textContent = TIER_NAMES[t] || t;
        btn.onclick = () => { activeTier = t; renderComparator(); };
        tabs.appendChild(btn);
      });

      const curr = m[activeTier] || {};
      const base = b[activeTier] || {};
      document.getElementById("leg-base").parentElement.style.display =
        STAGE_DEFS.some(([key]) => Number.isFinite(base[key]) && Number.isFinite(curr[key])) ? "" : "none";
      const box = document.getElementById("compare-rows");
      box.innerHTML = "";
      STAGE_DEFS.forEach(([key, label]) => {
        if (!Number.isFinite(curr[key]) || curr[key] < 0) return;
        const cVal = curr[key];
        const bVal = Number.isFinite(base[key]) && base[key] >= 0 ? base[key] : null;
        const maxV = Math.max(cVal, bVal || 0, 0.01);

        const row = document.createElement("div");
        row.className = "stage-row";

        const name = document.createElement("div");
        name.className = "stage-name";
        name.textContent = label;

        const bars = document.createElement("div");
        bars.className = "bars-col";
        if (bVal !== null) {
          const t1 = document.createElement("div");
          t1.className = "bar-track";
          const f1 = document.createElement("div");
          f1.className = "bar-fill base";
          f1.style.width = `${(bVal / maxV) * 100}%`;
          t1.appendChild(f1);
          bars.appendChild(t1);
        }
        const t2 = document.createElement("div");
        t2.className = "bar-track";
        const f2 = document.createElement("div");
        f2.className = "bar-fill curr";
        f2.style.width = `${(cVal / maxV) * 100}%`;
        t2.appendChild(f2);
        bars.appendChild(t2);

        const nums = document.createElement("div");
        nums.className = "stage-nums";
        nums.textContent = bVal !== null ? `${fmtMs(bVal)} -> ${fmtMs(cVal)}` : fmtMs(cVal);
        const spd = fmtSpeedup(bVal, cVal);
        if (spd) {
          const sp = document.createElement("span");
          sp.className = "spd";
          sp.textContent = spd;
          nums.appendChild(sp);
        }

        row.appendChild(name);
        row.appendChild(bars);
        row.appendChild(nums);
        box.appendChild(row);
      });
    }

    function renderSteps() {
      const legend = document.getElementById("step-legend");
      legend.innerHTML = "";
      STEP_BUCKETS.forEach(bk => {
        const span = document.createElement("span");
        span.className = "legend-item";
        span.innerHTML = `<span class="dot" style="background:${bk.color}"></span>`;
        span.appendChild(document.createTextNode(bk.label));
        legend.appendChild(span);
      });

      const known = new Set(STEP_BUCKETS.flatMap(bk => bk.keys));
      const m = REPORT_DATA.models || {};
      const container = document.getElementById("step-bars");
      const tip = document.getElementById("tooltip");
      container.innerHTML = "";

      Object.keys(m).forEach(k => {
        const steps = m[k] && m[k].slice_steps_ms;
        if (!steps) return;
        const total = Object.values(steps).reduce((a, b) => a + Number(b), 0);
        if (total <= 0) return;

        const row = document.createElement("div");
        row.className = "step-row";
        const head = document.createElement("div");
        head.className = "step-head";
        const hL = document.createElement("span");
        hL.textContent = TIER_NAMES[k] || k;
        const hR = document.createElement("span");
        hR.style.fontFamily = "var(--mono)";
        hR.textContent = `${fmtMs(m[k].slice_ms)} total · steps ${total.toLocaleString()} ms`;
        head.appendChild(hL);
        head.appendChild(hR);

        const stack = document.createElement("div");
        stack.className = "step-stack";
        STEP_BUCKETS.forEach(bk => {
          const val = bk.id === "other"
            ? Object.entries(steps).filter(([sk]) => !known.has(sk)).reduce((a, [, sv]) => a + Number(sv), 0)
            : bk.keys.reduce((a, sk) => a + Number(steps[sk] || 0), 0);
          if (val <= 0) return;
          const pct = (val / total) * 100;
          const seg = document.createElement("div");
          seg.className = "step-seg";
          seg.style.width = `${pct}%`;
          seg.style.background = bk.color;
          if (pct >= 8) seg.textContent = `${pct.toFixed(0)}%`;
          seg.onmousemove = ev => {
            tip.style.display = "block";
            tip.style.left = `${ev.clientX + 12}px`;
            tip.style.top = `${ev.clientY + 12}px`;
            tip.textContent = `${TIER_NAMES[k]} · ${bk.label}: ${val.toFixed(0)} ms (${pct.toFixed(1)}%)`;
          };
          seg.onmouseleave = () => { tip.style.display = "none"; };
          stack.appendChild(seg);
        });

        const foot = document.createElement("div");
        foot.className = "step-foot";
        const notes = [];
        if (Number.isFinite(steps.gcode_export)) notes.push("G-code export " + fmtMs(steps.gcode_export));
        if (Number.isFinite(m[k].slice_gcode_bytes)) notes.push(m[k].slice_gcode_bytes.toLocaleString() + " bytes");
        foot.textContent = notes.join(" · ");

        row.appendChild(head);
        row.appendChild(stack);
        row.appendChild(foot);
        container.appendChild(row);
      });
    }

    function renderGallery() {
      const grid = document.getElementById("gallery-grid");
      const modal = document.getElementById("modal");
      const modalImg = document.getElementById("modal-img");
      grid.innerHTML = "";
      I18N[lang].shots.forEach(s => {
        const card = document.createElement("div");
        card.className = "shot-card";
        card.innerHTML = `<img loading="lazy" alt="" /><div class="shot-cap"><h4></h4><p></p></div>`;
        card.querySelector("img").src = s.src;
        card.querySelector("img").alt = s.title;
        card.querySelector("h4").textContent = s.title;
        card.querySelector("p").textContent = s.desc;
        card.onclick = () => {
          modalImg.src = s.src;
          modal.classList.add("open");
        };
        grid.appendChild(card);
      });
      modal.onclick = () => modal.classList.remove("open");
      document.addEventListener("keydown", ev => {
        if (ev.key === "Escape") modal.classList.remove("open");
      });
    }

    function renderTable() {
      const tbl = document.getElementById("full-table");
      const cols = ["Tier", "Load", "Arrange Total", "TLV Pack", "Expand", "Vertices", "BVH Build", "Pick p50", "Slice", "Preview Parse", "Recolor", "RSS Expand", "RSS Preview"];
      tbl.innerHTML = "";
      const thead = document.createElement("thead");
      const htr = document.createElement("tr");
      cols.forEach(c => {
        const th = document.createElement("th");
        th.textContent = c;
        htr.appendChild(th);
      });
      thead.appendChild(htr);
      tbl.appendChild(thead);

      const tbody = document.createElement("tbody");
      const m = REPORT_DATA.models || {};
      Object.keys(m).forEach(k => {
        const d = m[k];
        if (!d) return;
        const tr = document.createElement("tr");
        const cells = [
          TIER_NAMES[k] || k,
          fmtMs(d.load_ms),
          fmtMs(d.arrange_total_ms),
          fmtMs(d.meshdata_ms),
          fmtMs(d.scene_expand_ms),
          Number.isFinite(d.scene_vertex_count) ? Number(d.scene_vertex_count).toLocaleString() : "—",
          fmtMs(d.pick_build_ms),
          fmtMs(d.pick_ray_p50_ms),
          fmtMs(d.slice_ms),
          fmtMs(d.preview_parse_ms),
          fmtMs(d.preview_recolor_ms),
          d.mem_after_expand_mib > 0 ? `${d.mem_after_expand_mib.toFixed(1)} MiB` : "N/A",
          d.mem_after_preview_mib > 0 ? `${d.mem_after_preview_mib.toFixed(1)} MiB` : "N/A"
        ];
        cells.forEach(v => {
          const td = document.createElement("td");
          td.textContent = v;
          tr.appendChild(td);
        });
        tbody.appendChild(tr);
      });
      tbl.appendChild(tbody);
    }

    function applyLang() {
      const t = I18N[lang];
      document.getElementById("title-main").textContent = t.title;
      document.getElementById("subtitle-main").textContent = t.subtitle;
      document.getElementById("sec-kpi").textContent = t.secKpi;
      document.getElementById("sec-uimport").textContent = t.secUImport;
      document.getElementById("sec-uslice").textContent = t.secUSlice;
      document.getElementById("sec-stage8").textContent = t.secStage8;
      document.getElementById("sec-compare").textContent = t.secCompare;
      document.getElementById("sec-steps").textContent = t.secSteps;
      document.getElementById("sec-gallery").textContent = t.secGallery;
      document.getElementById("sec-table").textContent = t.secTable;
      document.getElementById("leg-base").textContent = t.legBase;
      document.getElementById("leg-curr").textContent = t.legCurr;
      renderCompStatus();
      renderUnifiedCli();
      renderStage8Owzx();
      renderGallery();
    }

    document.getElementById("btn-lang").onclick = () => {
      lang = lang === "en" ? "zh" : "en";
      applyLang();
    };
    document.getElementById("btn-copy").onclick = async () => {
      const btn = document.getElementById("btn-copy");
      try {
        await navigator.clipboard.writeText(JSON.stringify(REPORT_DATA, null, 2));
        btn.textContent = "Copied!";
        setTimeout(() => { btn.textContent = "Copy JSON"; }, 1600);
      } catch {
        btn.textContent = "See latest.json";
      }
    };

    renderEnv();
    renderKpis();
    renderComparator();
    renderSteps();
    renderTable();
    applyLang();
  </script>
</body>
</html>
"""
    showcase_dir = Path(os.path.relpath(REPO_ROOT / "docs" / "assets" / "showcase", out_path.parent))
    html_out = (html_doc.replace("__REPORT_JSON__", report_js)
                .replace("__BASELINE_JSON__", baseline_js)
                .replace("__METRIC_ROWS__", _safe_json_for_script(dashboard_metrics(report, baseline)))
                .replace("__MODEL_LAYERS__", _safe_json_for_script(model_layers(report)))
                .replace("__SHOWCASE_DIR__", showcase_dir.as_posix()))
    out_path.write_text(html_out, encoding="utf-8")


def generate_dashboard(
    report: dict[str, Any], out_dir: Path, baseline: dict[str, Any] | None
) -> None:
    charts_dir = out_dir / "charts"
    charts_dir.mkdir(parents=True, exist_ok=True)
    generate_owzx_vs_orca_unified_svg(report, charts_dir / "owzx_vs_orca_unified.svg")
    generate_pipeline_stages_svg(report, charts_dir / "pipeline_stages.svg")
    generate_large_model_scaling_svg(report, charts_dir / "large_model_scaling.svg")
    generate_slice_step_profile_svg(report, charts_dir / "slice_step_profile.svg")
    generate_optimization_tracker_svg(report, baseline, charts_dir / "optimization_tracker.svg")
    render_markdown(report, baseline, out_dir / "README.md")
    generate_html_dashboard(report, baseline, out_dir / "index.html")


def main() -> int:
    parser = argparse.ArgumentParser(description="OWzx Slicer Performance Benchmark Dashboard Generator")
    parser.add_argument(
        "--tiers",
        default="400k,2m,5m,grid,tower,jumbo,orca_real,multiplate",
        help="Comma-separated PerfBench tiers",
    )
    parser.add_argument("--models-dir", default=str(BUILD_DIR / "perf_models"), help="Directory containing benchmark STLs")
    parser.add_argument("--perfbench", default=None, help="Path to PerfBench executable")
    parser.add_argument("--owzx-cli", default=None, help="Path to the OWzx CLI for paired slicing trials")
    parser.add_argument("--out-dir", default=str(BUILD_DIR / "perf_out" / "dashboard"), help="Dashboard output directory")
    parser.add_argument("--baseline", default=None, help="Baseline JSON to compute Before-vs-After deltas")
    parser.add_argument("--save-baseline", action="store_true", help="Also save result as baseline_pre_opt.json")
    parser.add_argument("--orca-bin", default=None, help="Path to OrcaSlicer binary for same-machine comparison")
    parser.add_argument("--cli-repeats", type=int, default=2, help="Alternating CLI repeats per model")
    parser.add_argument("--cli-tiers", nargs="+", choices=tuple(CLI_MODELS), default=DEFAULT_TIERS)
    parser.add_argument("--cli-timeout", type=float, default=240, help="Per CLI process timeout in seconds")
    parser.add_argument("--with-render", action="store_true", help="Run live OWzxSlicer 5M orbit window swap FPS probe")
    parser.add_argument("--with-startup", action="store_true", help="Run live OWzxSlicer home log marker probe")
    parser.add_argument("--render-only", default=None, help="Re-render SVGs + README from an existing JSON report")
    args = parser.parse_args()
    if args.cli_repeats < 1 or not math.isfinite(args.cli_timeout) or args.cli_timeout <= 0:
        parser.error("--cli-repeats and --cli-timeout must be positive")
    if len(set(args.cli_tiers)) != len(args.cli_tiers):
        parser.error("--cli-tiers must contain unique models")

    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    baseline_data: dict[str, Any] | None = None
    if args.baseline:
        bp = Path(args.baseline).resolve()
        if not bp.is_file():
            parser.error(f"baseline file not found at {bp}")
        baseline_data = json.loads(bp.read_text(encoding="utf-8"))

    if args.render_only:
        src = Path(args.render_only).resolve()
        report = json.loads(src.read_text(encoding="utf-8"))
        generate_dashboard(report, out_dir, baseline_data)
        print(f"[bench] re-rendered dashboard from {src} -> {out_dir}")
        return 0

    models_dir = Path(args.models_dir).resolve()
    tiers_list = [t.strip() for t in args.tiers.split(",") if t.strip()]
    try:
        perfbench = find_perfbench(args.perfbench)
        owzx_cli_bin = find_owzx_cli_bin(args.owzx_cli)
        orca_bin = find_orca_bin(args.orca_bin)
    except OSError as exc:
        parser.error(str(exc))
    if args.orca_bin and not owzx_cli_bin:
        parser.error("--orca-bin requires an OWzx CLI")
    ensure_models(models_dir, list(dict.fromkeys(tiers_list + (
        list(args.cli_tiers) if orca_bin and owzx_cli_bin else []
    ))))
    competitor_bins: dict[str, Path | None] = {"orca": orca_bin}
    env_meta = collect_environment(competitor_bins)

    perf_report = run_perfbench(perfbench, models_dir, args.tiers)
    models_data = perf_report.get("models", {})
    if isinstance(models_data, dict):
        for entry in models_data.values():
            if isinstance(entry, dict):
                entry.pop("slice_output_path", None)
    report: dict[str, Any] = {
        "schema_version": 3,
        "environment": env_meta,
        "perfbench": file_record(perfbench),
        "models": models_data,
    }

    if orca_bin is not None and owzx_cli_bin is not None:
        print(f"[bench] running paired OWzx and OrcaSlicer CLI trials for {', '.join(args.cli_tiers)}")
        try:
            comparison = benchmark(owzx_cli_bin, orca_bin, models_dir, out_dir,
                                   tuple(args.cli_tiers), args.cli_repeats, args.cli_timeout)
            report["unified_cli"] = comparison
            inspection_sources = {
                key: models_dir / TIER_TO_FILENAME[key] for key in tiers_list if key in TIER_TO_FILENAME
            }
            if "orca_real" in tiers_list:
                inspection_sources["orca_real"] = ORCA_REAL_MODEL_PATH
            if inspection_sources:
                comparison["import_probes"] = benchmark_model_inspection(
                    owzx_cli_bin, orca_bin, inspection_sources,
                    Path(comparison["artifact_root"]) / "model-inspection", args.cli_repeats,
                    args.cli_timeout,
                )
        except (OSError, ValueError) as exc:
            print(f"[bench] {exc}", file=sys.stderr)
            report["unified_cli"] = {"status": "failed", "error": str(exc), "models": {}}

    gui_bin = find_owzx_gui_bin()
    if args.with_startup:
        if gui_bin is None:
            report["startup"] = {"status": "missing application"}
        else:
            print(f"[bench] running home log marker probe ({gui_bin.name})...")
            report["startup"] = run_startup_probe(gui_bin, out_dir)

    if args.with_render:
        report["render_probe"] = None
        if gui_bin is not None:
            print(f"[bench] running 5M sphere orbit window swap FPS probe ({gui_bin.name})...")
            report["render_probe"] = run_render_probe(gui_bin, models_dir)

    latest_path = out_dir / "latest.json"
    latest_path.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"[bench] wrote {latest_path}")

    cli = report.get("unified_cli", {})
    startup = report.get("startup")
    failed = (cli.get("status") == "failed"
              or cli.get("import_probes", {}).get("status") == "failed"
              or (startup is not None and startup["status"] != "ok")
              or (args.with_render and (report.get("render_probe") or {}).get("sphere_5m_orbit_fps") is None))
    if args.save_baseline and not failed:
        base_path = out_dir / "baseline_pre_opt.json"
        try:
            with base_path.open("x", encoding="utf-8") as stream:
                stream.write(json.dumps(report, indent=2) + "\n")
        except FileExistsError:
            parser.error(f"baseline already exists at {base_path}")
        print(f"[bench] saved pre-opt baseline {base_path}")

    generate_dashboard(report, out_dir, baseline_data)
    print(f"[bench] dashboard updated at {out_dir / 'README.md'} and {out_dir / 'index.html'}")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())

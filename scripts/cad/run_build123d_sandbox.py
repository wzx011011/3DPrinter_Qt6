#!/usr/bin/env python3
"""
Sandboxed build123d parametric CAD runner for OWzx Slicer.

Responsibilities:
1. Static AST security validation (allowlist imports only: build123d, math,
   dataclasses, typing; reject dangerous builtins, dunder attribute traversal,
   filesystem/process/network access).
2. Extract PARAMS values & slider schema (from PARAMS, optional PARAM_SCHEMA,
   or inline `# min=..., max=..., step=..., unit=..., label=...` comments),
   and inject parameter overrides cleanly after PARAMS assignment.
3. Execute inside a restricted builtins + import-hook namespace, capture
   stdout/stderr, and format user-script tracebacks for AI self-repair.
4. Export high-precision watertight .stl and exact B-Rep .step, and compute
   structured geometric checks (bbox, dimensions mm, volume mm3/cm3, surface
   area, B-Rep validity/manifoldness, and binary STL edge-watertightness).
"""

from __future__ import annotations

import argparse
import ast
import contextlib
import copy
import functools
import io
import json
import math
import os
import re
import struct
import sys
import time
import traceback
import types
from typing import Any

ALLOWED_IMPORTS = frozenset({"build123d", "math", "dataclasses", "typing"})

FORBIDDEN_NAMES = frozenset(
    {
        "open",
        "eval",
        "exec",
        "compile",
        "__import__",
        "getattr",
        "setattr",
        "delattr",
        "globals",
        "locals",
        "vars",
        "dir",
        "breakpoint",
        "input",
        "memoryview",
        "exit",
        "quit",
        "help",
        "os",
        "sys",
        "subprocess",
        "shutil",
        "pathlib",
        "socket",
        "ctypes",
        "importlib",
        "builtins",
        "__builtins__",
        "__loader__",
        "__spec__",
        "__file__",
    }
)

INLINE_META_RE = re.compile(
    r"#\s*(.+)$"
)
KV_TOKEN_RE = re.compile(
    r"(min|max|step|unit|label)\s*[:=]\s*([^,#]+)"
)


def _write_result(result_path: str | None, payload: dict[str, Any]) -> None:
    text = json.dumps(payload, ensure_ascii=False)
    if result_path:
        parent = os.path.dirname(os.path.abspath(result_path))
        if parent:
            os.makedirs(parent, exist_ok=True)
        with open(result_path, "w", encoding="utf-8") as f:
            f.write(text)
    sys.stdout.write(text + "\n")
    sys.stdout.flush()


class _AstSecurityVisitor(ast.NodeVisitor):
    def __init__(self) -> None:
        self.violations: list[str] = []

    def _add(self, node: ast.AST, msg: str) -> None:
        line = getattr(node, "lineno", 0)
        self.violations.append(f"Line {line}: {msg}" if line else msg)

    def visit_Import(self, node: ast.Import) -> None:
        for alias in node.names:
            root = alias.name.split(".", 1)[0]
            if root not in ALLOWED_IMPORTS:
                self._add(
                    node,
                    f"forbidden import '{alias.name}' (allowed: {', '.join(sorted(ALLOWED_IMPORTS))})",
                )
        self.generic_visit(node)

    def visit_ImportFrom(self, node: ast.ImportFrom) -> None:
        if node.level and node.level > 0:
            self._add(node, "relative imports are forbidden in CAD sandbox")
            return
        if not node.module:
            self._add(node, "empty import module is forbidden")
            return
        root = node.module.split(".", 1)[0]
        if root not in ALLOWED_IMPORTS:
            self._add(
                node,
                f"forbidden import from '{node.module}' (allowed: {', '.join(sorted(ALLOWED_IMPORTS))})",
            )
        self.generic_visit(node)

    def visit_Name(self, node: ast.Name) -> None:
        if node.id in FORBIDDEN_NAMES:
            self._add(node, f"forbidden identifier '{node.id}'")
        self.generic_visit(node)

    def visit_Attribute(self, node: ast.Attribute) -> None:
        if node.attr.startswith("__") and node.attr.endswith("__"):
            self._add(node, f"forbidden dunder attribute access '.{node.attr}'")
        elif node.attr in FORBIDDEN_NAMES:
            self._add(node, f"forbidden attribute '.{node.attr}'")
        self.generic_visit(node)

    def visit_Global(self, node: ast.Global) -> None:
        for name in node.names:
            if name in FORBIDDEN_NAMES:
                self._add(node, f"forbidden global '{name}'")
        self.generic_visit(node)


def _eval_simple_ast(node: ast.AST) -> Any:
    """Safely evaluate simple literal / arithmetic-negated constants."""
    if isinstance(node, ast.Constant):
        return node.value
    if isinstance(node, ast.UnaryOp) and isinstance(node.op, (ast.UAdd, ast.USub)):
        val = _eval_simple_ast(node.operand)
        if isinstance(val, (int, float)) and not isinstance(val, bool):
            return +val if isinstance(node.op, ast.UAdd) else -val
    if isinstance(node, ast.BinOp) and isinstance(node.op, (ast.Add, ast.Sub, ast.Mult, ast.Div)):
        lhs = _eval_simple_ast(node.left)
        rhs = _eval_simple_ast(node.right)
        if isinstance(lhs, (int, float)) and isinstance(rhs, (int, float)) and not isinstance(lhs, bool) and not isinstance(rhs, bool):
            if isinstance(node.op, ast.Add):
                return lhs + rhs
            if isinstance(node.op, ast.Sub):
                return lhs - rhs
            if isinstance(node.op, ast.Mult):
                return lhs * rhs
            if rhs != 0:
                return lhs / rhs
    if isinstance(node, ast.Dict):
        out: dict[str, Any] = {}
        for k_node, v_node in zip(node.keys, node.values):
            if k_node is None:
                raise ValueError("dict unpacking not supported in PARAMS")
            k = _eval_simple_ast(k_node)
            if not isinstance(k, str):
                raise ValueError("PARAMS keys must be strings")
            out[k] = _eval_simple_ast(v_node)
        return out
    if isinstance(node, (ast.List, ast.Tuple)):
        return [_eval_simple_ast(elt) for elt in node.elts]
    raise ValueError(f"unsupported PARAMS literal node: {type(node).__name__}")


def _parse_inline_comment(line_text: str) -> dict[str, Any]:
    m = INLINE_META_RE.search(line_text)
    if not m:
        return {}
    comment = m.group(1)
    meta: dict[str, Any] = {}
    for km in KV_TOKEN_RE.finditer(comment):
        key = km.group(1).strip()
        raw = km.group(2).strip().strip("\"'")
        if key in ("min", "max", "step"):
            try:
                num = float(raw)
                meta[key] = int(num) if num.is_integer() and "." not in raw else num
            except ValueError:
                pass
        else:
            meta[key] = raw
    return meta


def _infer_bounds(val: int | float, is_int: bool) -> tuple[int | float, int | float, int | float]:
    if is_int:
        ival = int(val)
        if ival > 0:
            lo = max(1, int(round(ival * 0.2)))
            hi = max(ival * 3, ival + 10)
            if lo >= ival:
                lo = max(0, ival - 1)
        elif ival == 0:
            lo, hi = 0, 20
        else:
            lo, hi = ival * 3, abs(ival) * 3
        return lo, hi, 1

    fval = float(val)
    if fval > 0.0:
        lo = round(max(0.1, fval * 0.2), 3)
        if lo >= fval:
            lo = round(fval * 0.1, 3)
        hi = round(max(fval * 3.0, fval + 10.0), 3)
        step = 0.25 if fval < 5.0 else (0.5 if fval < 25.0 else 1.0)
    elif fval == 0.0:
        lo, hi, step = -20.0, 20.0, 0.5
    else:
        lo, hi = round(fval * 3.0, 3), round(abs(fval) * 3.0, 3)
        step = 0.5
    return lo, hi, step


def _extract_params_and_schema(
    tree: ast.Module, source_lines: list[str]
) -> tuple[dict[str, Any], dict[str, dict[str, Any]], int | None, bool]:
    raw_params: dict[str, Any] = {}
    explicit_schema: dict[str, dict[str, Any]] = {}
    inline_meta: dict[str, dict[str, Any]] = {}
    params_stmt_idx: int | None = None
    uses_dict_entries = False

    for idx, stmt in enumerate(tree.body):
        target_name = None
        value_node = None
        if isinstance(stmt, ast.Assign) and len(stmt.targets) == 1 and isinstance(stmt.targets[0], ast.Name):
            target_name = stmt.targets[0].id
            value_node = stmt.value
        elif isinstance(stmt, ast.AnnAssign) and isinstance(stmt.target, ast.Name):
            target_name = stmt.target.id
            value_node = stmt.value

        if target_name == "PARAMS" and value_node is not None:
            params_stmt_idx = idx
            if isinstance(value_node, ast.Dict):
                for k_node, v_node in zip(value_node.keys, value_node.values):
                    if k_node is None:
                        continue
                    try:
                        k = _eval_simple_ast(k_node)
                        v = _eval_simple_ast(v_node)
                    except ValueError:
                        continue
                    if isinstance(k, str):
                        raw_params[k] = v
                        line_no = getattr(v_node, "lineno", 0)
                        if 1 <= line_no <= len(source_lines):
                            meta = _parse_inline_comment(source_lines[line_no - 1])
                            if meta:
                                inline_meta[k] = meta
        elif target_name == "PARAM_SCHEMA" and value_node is not None:
            try:
                parsed = _eval_simple_ast(value_node)
                if isinstance(parsed, dict):
                    for k, v in parsed.items():
                        if isinstance(k, str) and isinstance(v, dict):
                            explicit_schema[k] = v
            except ValueError:
                pass

    scalar_params: dict[str, Any] = {}
    schema_by_name: dict[str, dict[str, Any]] = {}

    for key, raw_val in raw_params.items():
        meta: dict[str, Any] = {}
        if isinstance(raw_val, dict):
            uses_dict_entries = True
            val = raw_val.get("value", raw_val.get("default", 0.0))
            for mk in ("min", "max", "step", "unit", "label"):
                if mk in raw_val:
                    meta[mk] = raw_val[mk]
        else:
            val = raw_val

        if key in inline_meta:
            meta.update(inline_meta[key])
        if key in explicit_schema:
            meta.update(explicit_schema[key])

        scalar_params[key] = val

        entry: dict[str, Any] = {"name": key, "value": val}
        if isinstance(val, bool):
            entry["type"] = "boolean"
            entry["inferredBounds"] = False
        elif isinstance(val, int):
            entry["type"] = "integer"
            lo, hi, st = _infer_bounds(val, is_int=True)
            has_bounds = "min" in meta and "max" in meta
            entry["min"] = int(meta.get("min", lo))
            entry["max"] = int(meta.get("max", hi))
            entry["step"] = int(meta.get("step", st))
            entry["unit"] = str(meta.get("unit", "mm"))
            entry["inferredBounds"] = not has_bounds
        elif isinstance(val, float):
            entry["type"] = "number"
            lo, hi, st = _infer_bounds(val, is_int=False)
            has_bounds = "min" in meta and "max" in meta
            entry["min"] = float(meta.get("min", lo))
            entry["max"] = float(meta.get("max", hi))
            entry["step"] = float(meta.get("step", st))
            entry["unit"] = str(meta.get("unit", "mm"))
            entry["inferredBounds"] = not has_bounds
        else:
            entry["type"] = "string"
            entry["value"] = str(val)
            entry["inferredBounds"] = False
            if "unit" in meta:
                entry["unit"] = str(meta["unit"])

        if "label" in meta and str(meta["label"]).strip():
            entry["label"] = str(meta["label"]).strip()
        else:
            entry["label"] = key

        schema_by_name[key] = entry

    return scalar_params, schema_by_name, params_stmt_idx, uses_dict_entries


def _coerce_param_overrides(
    base_params: dict[str, Any],
    schema_by_name: dict[str, dict[str, Any]],
    overrides: dict[str, Any],
) -> tuple[dict[str, Any], list[dict[str, Any]], str | None]:
    if not overrides:
        return copy.deepcopy(base_params), list(schema_by_name.values()), None

    effective = copy.deepcopy(base_params)
    updated_schema = copy.deepcopy(schema_by_name)

    for key, new_val in overrides.items():
        if key not in effective:
            return (
                {},
                [],
                f"Unknown parameter '{key}'. Available PARAMS keys: {', '.join(effective.keys())}",
            )
        cur_val = effective[key]
        if isinstance(cur_val, bool):
            if isinstance(new_val, bool):
                coerced = new_val
            elif isinstance(new_val, str) and new_val.lower() in ("true", "false", "1", "0"):
                coerced = new_val.lower() in ("true", "1")
            elif isinstance(new_val, (int, float)):
                coerced = bool(new_val)
            else:
                return {}, [], f"Parameter '{key}' expects boolean, got {type(new_val).__name__}"
        elif isinstance(cur_val, int) and not isinstance(cur_val, bool):
            if isinstance(new_val, bool) or not isinstance(new_val, (int, float)):
                return {}, [], f"Parameter '{key}' expects integer, got {type(new_val).__name__}"
            if not math.isfinite(float(new_val)):
                return {}, [], f"Parameter '{key}' must be finite"
            coerced = int(round(float(new_val)))
        elif isinstance(cur_val, float):
            if isinstance(new_val, bool) or not isinstance(new_val, (int, float)):
                return {}, [], f"Parameter '{key}' expects number, got {type(new_val).__name__}"
            f = float(new_val)
            if not math.isfinite(f):
                return {}, [], f"Parameter '{key}' must be finite"
            coerced = f
        else:
            coerced = str(new_val)

        effective[key] = coerced
        if key in updated_schema:
            updated_schema[key]["value"] = coerced

    return effective, list(updated_schema.values()), None


def _inject_param_overrides(
    tree: ast.Module,
    params_stmt_idx: int | None,
    uses_dict_entries: bool,
) -> ast.Module:
    if params_stmt_idx is None:
        return tree

    injected: list[ast.stmt] = []
    if uses_dict_entries:
        norm_code = (
            "for __owzx_k, __owzx_v in list(PARAMS.items()):\n"
            "    if isinstance(__owzx_v, dict):\n"
            "        PARAMS[__owzx_k] = __owzx_v.get('value', __owzx_v.get('default', 0.0))\n"
        )
        injected.extend(ast.parse(norm_code).body)

    update_code = "PARAMS.update(__OWZX_PARAM_OVERRIDES__)\n"
    injected.extend(ast.parse(update_code).body)

    new_body = (
        tree.body[: params_stmt_idx + 1]
        + injected
        + tree.body[params_stmt_idx + 1 :]
    )
    tree.body = new_body
    ast.fix_missing_locations(tree)
    return tree


def _safe_import(
    name: str,
    globals_dict: dict[str, Any] | None = None,
    locals_dict: dict[str, Any] | None = None,
    fromlist: tuple[str, ...] = (),
    level: int = 0,
    module_overrides: dict[str, Any] | None = None,
) -> Any:
    if level != 0:
        raise ImportError("Relative imports are forbidden in CAD sandbox")
    root = name.split(".", 1)[0]
    if root not in ALLOWED_IMPORTS:
        raise ImportError(
            f"Module '{name}' is forbidden in CAD sandbox (allowed: {', '.join(sorted(ALLOWED_IMPORTS))})"
        )
    if module_overrides and name in module_overrides:
        return module_overrides[name]
    return __import__(name, globals_dict, locals_dict, fromlist, level)


def _build_safe_builtins(module_overrides: dict[str, Any] | None = None) -> dict[str, Any]:
    def _import_hook(
        name: str,
        globals_dict: dict[str, Any] | None = None,
        locals_dict: dict[str, Any] | None = None,
        fromlist: tuple[str, ...] = (),
        level: int = 0,
    ) -> Any:
        return _safe_import(name, globals_dict, locals_dict, fromlist, level, module_overrides)

    return {
        "abs": abs,
        "all": all,
        "any": any,
        "bool": bool,
        "complex": complex,
        "dict": dict,
        "divmod": divmod,
        "enumerate": enumerate,
        "filter": filter,
        "float": float,
        "format": format,
        "frozenset": frozenset,
        "int": int,
        "isinstance": isinstance,
        "issubclass": issubclass,
        "len": len,
        "list": list,
        "map": map,
        "max": max,
        "min": min,
        "pow": pow,
        "print": print,
        "range": range,
        "repr": repr,
        "reversed": reversed,
        "round": round,
        "set": set,
        "slice": slice,
        "sorted": sorted,
        "str": str,
        "sum": sum,
        "tuple": tuple,
        "type": type,
        "zip": zip,
        "Exception": Exception,
        "ValueError": ValueError,
        "TypeError": TypeError,
        "RuntimeError": RuntimeError,
        "ZeroDivisionError": ZeroDivisionError,
        "IndexError": IndexError,
        "KeyError": KeyError,
        "AssertionError": AssertionError,
        "NotImplementedError": NotImplementedError,
        "True": True,
        "False": False,
        "None": None,
        "__import__": _import_hook,
    }


def _count_explicit_step_calls(tree: ast.AST) -> int:
    count = 0
    for node in ast.walk(tree):
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "STEP":
            count += 1
    return count


def _read_stl_triangle_count(stl_path: str) -> int:
    try:
        with open(stl_path, "rb") as f:
            hdr = f.read(84)
        if len(hdr) < 84:
            return 0
        return int(struct.unpack_from("<I", hdr, 80)[0])
    except Exception:
        return 0


def _format_user_traceback(exc: BaseException, script_label: str) -> tuple[str, int]:
    tb_entries = traceback.extract_tb(exc.__traceback__)
    filtered = [f for f in tb_entries if f.filename == script_label]
    if not filtered:
        filtered = tb_entries
    err_line = filtered[-1].lineno if filtered else 0
    lines = ["Traceback (most recent call last):"]
    for frame in filtered:
        lines.append(f'  File "{frame.filename}", line {frame.lineno}, in {frame.name}')
        if frame.line:
            lines.append(f"    {frame.line}")
    lines.append(f"{type(exc).__name__}: {exc}")
    return "\n".join(lines), err_line


def _inspect_binary_stl(stl_path: str) -> tuple[int, int, int]:
    """
    Verify binary STL structure and count open / non-manifold edges.
    Returns (triangle_count, open_edges, non_manifold_edges).
    """
    with open(stl_path, "rb") as f:
        data = f.read()
    if len(data) < 84:
        return 0, 0, 0
    tri_count = struct.unpack_from("<I", data, 80)[0]
    expected_len = 84 + tri_count * 50
    if tri_count <= 0 or len(data) < expected_len:
        return 0, 0, 0

    half_edges: dict[tuple[bytes, bytes], int] = {}
    offset = 84
    for _ in range(tri_count):
        # Skip 12-byte normal; read 3 vertices of 12 bytes each.
        v0 = data[offset + 12 : offset + 24]
        v1 = data[offset + 24 : offset + 36]
        v2 = data[offset + 36 : offset + 48]
        offset += 50
        for a, b in ((v0, v1), (v1, v2), (v2, v0)):
            if a == b:
                continue
            edge = (a, b)
            half_edges[edge] = half_edges.get(edge, 0) + 1

    open_edges = 0
    non_manifold_edges = 0
    for (a, b), count in half_edges.items():
        rev_count = half_edges.get((b, a), 0)
        if count != 1 or rev_count != 1:
            if rev_count == 0:
                open_edges += count
            else:
                non_manifold_edges += 1
    return tri_count, open_edges, non_manifold_edges


def _sanitize_filename_stem(name: str) -> str:
    cleaned = re.sub(r"[^A-Za-z0-9_-]+", "_", name.strip()).strip("_")
    return cleaned if cleaned else "parametric_part"


def run_sandbox(args: argparse.Namespace) -> int:
    script_path = os.path.abspath(args.script)
    out_dir = os.path.abspath(args.out_dir)
    os.makedirs(out_dir, exist_ok=True)
    result_path = args.result_json or os.path.join(out_dir, "cad_result.json")

    if not os.path.isfile(script_path):
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "environment_error",
                "error": f"Script file not found: {script_path}",
                "stderr": f"Script file not found: {script_path}",
            },
        )
        return 1

    with open(script_path, "r", encoding="utf-8") as f:
        source = f.read()

    if not source.strip():
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "syntax_error",
                "error": "Script is empty",
                "stderr": "SyntaxError: script is empty",
                "errorLine": 1,
            },
        )
        return 1

    script_label = "<cad_script>"
    try:
        tree = ast.parse(source, filename=script_label)
    except SyntaxError as exc:
        tb_msg = f'File "{script_label}", line {exc.lineno or 1}\n  {exc.text or ""}\nSyntaxError: {exc.msg}'
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "syntax_error",
                "error": f"SyntaxError at line {exc.lineno or 1}: {exc.msg}",
                "stderr": tb_msg,
                "errorLine": int(exc.lineno or 1),
            },
        )
        return 1

    visitor = _AstSecurityVisitor()
    visitor.visit(tree)
    if visitor.violations:
        msg = "Sandbox security violation: " + "; ".join(visitor.violations[:5])
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "security_violation",
                "error": msg,
                "stderr": "\n".join(visitor.violations),
                "securityViolations": visitor.violations,
            },
        )
        return 1

    source_lines = source.splitlines()
    base_params, schema_by_name, params_stmt_idx, uses_dict_entries = _extract_params_and_schema(
        tree, source_lines
    )

    overrides: dict[str, Any] = {}
    if args.params_file:
        with open(args.params_file, "r", encoding="utf-8") as pf:
            loaded = json.load(pf)
            if isinstance(loaded, dict):
                overrides = loaded
    elif args.params_json:
        loaded = json.loads(args.params_json)
        if isinstance(loaded, dict):
            overrides = loaded

    effective_params, param_schema, param_err = _coerce_param_overrides(
        base_params, schema_by_name, overrides
    )
    if param_err:
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "runtime_error",
                "error": param_err,
                "stderr": param_err,
                "params": base_params,
                "paramSchema": list(schema_by_name.values()),
            },
        )
        return 1

    if args.check_only:
        _write_result(
            result_path,
            {
                "ok": True,
                "name": args.name,
                "partLocal": bool(getattr(args, "part_local", False)),
                "params": effective_params,
                "paramSchema": param_schema,
            },
        )
        return 0

    try:
        import build123d as bd
        from build123d import BuildPart, Shape, export_step, export_stl
    except Exception as exc:
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "environment_error",
                "error": f"Failed to import build123d: {exc}",
                "stderr": traceback.format_exc(),
            },
        )
        return 1

    has_explicit_steps = _count_explicit_step_calls(tree) >= 2
    tree = _inject_param_overrides(tree, params_stmt_idx, uses_dict_entries)
    try:
        compiled = compile(tree, script_label, "exec")
    except Exception as exc:
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "syntax_error",
                "error": f"Compilation failed: {exc}",
                "stderr": traceback.format_exc(),
            },
        )
        return 1

    steps_dir = os.path.join(out_dir, "steps")
    build_steps: list[dict[str, Any]] = []
    last_sig: list[tuple[Any, ...] | None] = [None]
    op_depth = [0]
    exec_start_ns = time.monotonic_ns()

    def _solid_signature(part_obj: Any) -> tuple[Any, ...] | None:
        if part_obj is None:
            return None
        try:
            solids_list = part_obj.solids()
            if not solids_list:
                return None
            vol = float(part_obj.volume)
            if not math.isfinite(vol) or vol <= 1e-6:
                return None
            face_cnt = len(part_obj.faces())
            bb_obj = part_obj.bounding_box()
            return (
                round(vol, 4),
                face_cnt,
                round(float(bb_obj.min.X), 3),
                round(float(bb_obj.min.Y), 3),
                round(float(bb_obj.min.Z), 3),
                round(float(bb_obj.max.X), 3),
                round(float(bb_obj.max.Y), 3),
                round(float(bb_obj.max.Z), 3),
            )
        except Exception:
            return None

    def _capture_step(title: str, explicit_shape: Any = None, replace_same_auto: bool = False) -> None:
        if len(build_steps) >= 12 and not replace_same_auto:
            return
        part_obj = explicit_shape
        if part_obj is None:
            try:
                ctx = BuildPart._get_context()
            except Exception:
                ctx = None
            if not isinstance(ctx, BuildPart):
                return
            part_obj = ctx.part

        sig = _solid_signature(part_obj)
        if sig is None:
            return
        if sig == last_sig[0]:
            if replace_same_auto and build_steps and build_steps[-1].get("_auto"):
                clean_title = str(title or "").strip()
                if clean_title:
                    build_steps[-1]["title"] = clean_title
                build_steps[-1]["_auto"] = False
            return
        if len(build_steps) >= 12:
            return
        try:
            if not bool(part_obj.is_valid):
                return
        except Exception:
            return

        idx = len(build_steps)
        os.makedirs(steps_dir, exist_ok=True)
        step_stl = os.path.join(steps_dir, f"step_{idx + 1:02d}.stl")
        try:
            ok = bool(
                export_stl(
                    part_obj,
                    step_stl,
                    tolerance=0.05,
                    angular_tolerance=0.25,
                    ascii_format=False,
                )
            )
        except Exception:
            return
        if not ok or not os.path.isfile(step_stl):
            return
        tri_cnt = _read_stl_triangle_count(step_stl)
        if tri_cnt <= 0:
            return
        elapsed_ms = int((time.monotonic_ns() - exec_start_ns) // 1_000_000)
        clean_title = str(title or "").strip() or f"步骤 {idx + 1}"
        build_steps.append(
            {
                "index": idx,
                "title": clean_title,
                "stlPath": step_stl,
                "triangleCount": tri_cnt,
                "volumeCm3": round(float(part_obj.volume) / 1000.0, 4),
                "elapsedMs": elapsed_ms,
                "_auto": not replace_same_auto,
            }
        )
        last_sig[0] = sig

    def _step_helper(title: str, shape_arg: Any = None) -> None:
        _capture_step(title, explicit_shape=shape_arg, replace_same_auto=True)

    def _auto_step_title(op_name: str, mode_val: Any, existing_count: int) -> str:
        if mode_val == bd.Mode.SUBTRACT:
            return "布尔切除"
        if mode_val == bd.Mode.INTERSECT:
            return "布尔相交"
        if op_name == "extrude":
            return "拉伸主体" if existing_count == 0 else "拉伸特征"
        if op_name == "revolve":
            return "旋转特征"
        if op_name == "loft":
            return "放样成形"
        if op_name == "sweep":
            return "扫掠成形"
        if op_name == "fillet":
            return "倒圆角"
        if op_name == "chamfer":
            return "倒角"
        if op_name == "Hole":
            return "钻孔"
        return "添加几何体" if existing_count == 0 else "布尔合并"

    def _wrap_build123d_op(op_name: str, fn: Any) -> Any:
        @functools.wraps(fn)
        def _wrapped(*op_args: Any, **op_kwargs: Any) -> Any:
            op_depth[0] += 1
            try:
                res = fn(*op_args, **op_kwargs)
            finally:
                op_depth[0] -= 1
            if op_depth[0] == 0 and not has_explicit_steps:
                mode_val = op_kwargs.get("mode")
                if mode_val is None:
                    for arg in op_args:
                        if isinstance(arg, bd.Mode):
                            mode_val = arg
                            break
                _capture_step(
                    _auto_step_title(op_name, mode_val, len(build_steps)),
                    replace_same_auto=False,
                )
            return res

        return _wrapped

    tracked_ops = (
        "extrude",
        "revolve",
        "loft",
        "sweep",
        "fillet",
        "chamfer",
        "Hole",
        "Box",
        "Cylinder",
        "Sphere",
        "Cone",
        "Torus",
        "Wedge",
    )
    bd_proxy = types.ModuleType("build123d")
    bd_proxy.__dict__.update(bd.__dict__)
    for op_name in tracked_ops:
        if hasattr(bd, op_name):
            setattr(bd_proxy, op_name, _wrap_build123d_op(op_name, getattr(bd, op_name)))

    exec_globals: dict[str, Any] = {
        "__builtins__": _build_safe_builtins({"build123d": bd_proxy}),
        "__name__": "__owzx_cad__",
        "__OWZX_PARAM_OVERRIDES__": effective_params,
        "STEP": _step_helper,
    }
    for op_name in tracked_ops:
        if hasattr(bd_proxy, op_name):
            exec_globals[op_name] = getattr(bd_proxy, op_name)
    if params_stmt_idx is None and effective_params:
        exec_globals["PARAMS"] = effective_params

    stdout_buf = io.StringIO()
    stderr_buf = io.StringIO()
    try:
        with contextlib.redirect_stdout(stdout_buf), contextlib.redirect_stderr(stderr_buf):
            exec(compiled, exec_globals, exec_globals)
    except Exception as exc:
        tb_text, err_line = _format_user_traceback(exc, script_label)
        captured_err = stderr_buf.getvalue().strip()
        full_stderr = f"{captured_err}\n{tb_text}".strip() if captured_err else tb_text
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "runtime_error",
                "error": f"{type(exc).__name__}: {exc}",
                "stderr": full_stderr,
                "stdout": stdout_buf.getvalue(),
                "errorLine": err_line,
                "params": effective_params,
                "paramSchema": param_schema,
            },
        )
        return 1

    # Resolve resulting shape.
    candidate: Any = None
    for key in ("RESULT", "result", "part", "model", "shape", "solid"):
        if key in exec_globals and exec_globals[key] is not None:
            candidate = exec_globals[key]
            break

    if candidate is None:
        for val in reversed(list(exec_globals.values())):
            if isinstance(val, (BuildPart, Shape)):
                candidate = val
                break

    if isinstance(candidate, BuildPart):
        candidate = candidate.part

    if not isinstance(candidate, Shape):
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "geometry_error",
                "error": "Script did not produce a valid build123d Shape/Part (assign final part to RESULT).",
                "stderr": "No build123d Shape or BuildPart found in RESULT/result/part.",
                "stdout": stdout_buf.getvalue(),
                "params": effective_params,
                "paramSchema": param_schema,
            },
        )
        return 1

    shape: Shape = candidate
    try:
        solids = shape.solids()
        shells = shape.shells()
        solid_count = len(solids)
        shell_count = len(shells)
        brep_valid = bool(shape.is_valid)
        brep_manifold = bool(shape.is_manifold)
        volume_mm3 = float(shape.volume)
        area_mm2 = float(shape.area)
        bb = shape.bounding_box()
        bbox_min = [float(bb.min.X), float(bb.min.Y), float(bb.min.Z)]
        bbox_max = [float(bb.max.X), float(bb.max.Y), float(bb.max.Z)]
        size_mm = {
            "x": float(bb.size.X),
            "y": float(bb.size.Y),
            "z": float(bb.size.Z),
        }
    except Exception as exc:
        tb_text, err_line = _format_user_traceback(exc, script_label)
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "geometry_error",
                "error": f"Failed to inspect generated B-Rep geometry: {exc}",
                "stderr": tb_text,
                "stdout": stdout_buf.getvalue(),
                "errorLine": err_line,
                "params": effective_params,
                "paramSchema": param_schema,
            },
        )
        return 1

    if solid_count <= 0 or volume_mm3 <= 1e-6 or not brep_valid:
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "geometry_error",
                "error": (
                    f"Generated geometry is invalid or non-solid "
                    f"(brepValid={brep_valid}, solidCount={solid_count}, volumeMm3={volume_mm3:.6f})"
                ),
                "stderr": (
                    f"Geometry check failed: brepValid={brep_valid}, "
                    f"brepManifold={brep_manifold}, solidCount={solid_count}, volumeMm3={volume_mm3}"
                ),
                "stdout": stdout_buf.getvalue(),
                "params": effective_params,
                "paramSchema": param_schema,
            },
        )
        return 1

    stem = _sanitize_filename_stem(args.name)
    step_path = os.path.join(out_dir, f"{stem}.step")
    stl_path = os.path.join(out_dir, f"{stem}.stl")

    try:
        step_ok = bool(export_step(shape, step_path))
        stl_ok = bool(
            export_stl(
                shape,
                stl_path,
                tolerance=float(args.stl_tolerance),
                angular_tolerance=float(args.stl_angular_tolerance),
                ascii_format=False,
            )
        )
    except Exception as exc:
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "geometry_error",
                "error": f"STEP/STL export failed: {exc}",
                "stderr": traceback.format_exc(),
                "stdout": stdout_buf.getvalue(),
                "params": effective_params,
                "paramSchema": param_schema,
            },
        )
        return 1

    if not step_ok or not stl_ok or not os.path.isfile(step_path) or not os.path.isfile(stl_path):
        _write_result(
            result_path,
            {
                "ok": False,
                "errorType": "geometry_error",
                "error": f"Export did not write expected STEP/STL files (step_ok={step_ok}, stl_ok={stl_ok})",
                "stderr": f"STEP exists={os.path.isfile(step_path)}, STL exists={os.path.isfile(stl_path)}",
                "stdout": stdout_buf.getvalue(),
                "params": effective_params,
                "paramSchema": param_schema,
            },
        )
        return 1

    tri_count, open_edges, non_manifold_edges = _inspect_binary_stl(stl_path)
    mesh_watertight = tri_count > 0 and open_edges == 0 and non_manifold_edges == 0
    watertight = brep_valid and brep_manifold and solid_count > 0 and mesh_watertight

    total_elapsed_ms = int((time.monotonic_ns() - exec_start_ns) // 1_000_000)
    final_sig = _solid_signature(shape)
    if build_steps:
        if final_sig is not None and last_sig[0] == final_sig:
            build_steps[-1]["stlPath"] = stl_path
            build_steps[-1]["triangleCount"] = tri_count
            build_steps[-1]["volumeCm3"] = round(volume_mm3 / 1000.0, 4)
            build_steps[-1]["elapsedMs"] = total_elapsed_ms
        elif len(build_steps) < 12:
            build_steps.append(
                {
                    "index": len(build_steps),
                    "title": "最终模型",
                    "stlPath": stl_path,
                    "triangleCount": tri_count,
                    "volumeCm3": round(volume_mm3 / 1000.0, 4),
                    "elapsedMs": total_elapsed_ms,
                }
            )
        else:
            build_steps[-1]["stlPath"] = stl_path
            build_steps[-1]["triangleCount"] = tri_count
            build_steps[-1]["volumeCm3"] = round(volume_mm3 / 1000.0, 4)
            build_steps[-1]["elapsedMs"] = total_elapsed_ms
    else:
        build_steps.append(
            {
                "index": 0,
                "title": "完整模型",
                "stlPath": stl_path,
                "triangleCount": tri_count,
                "volumeCm3": round(volume_mm3 / 1000.0, 4),
                "elapsedMs": total_elapsed_ms,
            }
        )

    cleaned_steps = [
        {
            "index": i,
            "title": s["title"],
            "stlPath": s["stlPath"],
            "triangleCount": s["triangleCount"],
            "volumeCm3": s["volumeCm3"],
            "elapsedMs": s["elapsedMs"],
        }
        for i, s in enumerate(build_steps)
    ]

    runtime_params = exec_globals.get("PARAMS")
    if isinstance(runtime_params, dict):
        for k in list(effective_params.keys()):
            if k in runtime_params:
                effective_params[k] = runtime_params[k]
                for entry in param_schema:
                    if entry.get("name") == k:
                        entry["value"] = runtime_params[k]

    _write_result(
        result_path,
        {
            "ok": True,
            "name": args.name or stem,
            "partLocal": bool(getattr(args, "part_local", False)),
            "build123dVersion": getattr(bd, "__version__", "unknown"),
            "stepPath": step_path,
            "stlPath": stl_path,
            "params": effective_params,
            "paramSchema": param_schema,
            "buildSteps": cleaned_steps,
            "geometry": {
                "bboxMinMm": bbox_min,
                "bboxMaxMm": bbox_max,
                "sizeMm": size_mm,
                "volumeMm3": volume_mm3,
                "volumeCm3": volume_mm3 / 1000.0,
                "surfaceAreaMm2": area_mm2,
                "solidCount": solid_count,
                "shellCount": shell_count,
                "triangleCount": tri_count,
                "openEdges": open_edges,
                "nonManifoldEdges": non_manifold_edges,
                "brepValid": brep_valid,
                "brepManifold": brep_manifold,
                "meshWatertight": mesh_watertight,
                "watertight": watertight,
            },
            "stdout": stdout_buf.getvalue(),
        },
    )
    return 0


def _apply_resource_limits() -> None:
    """Kernel-level backstop caps before any user code runs.

    The parent applies the same caps via the sandbox wrapper and the OS
    sandbox profile; re-applying here covers setups where the wrapper is
    bypassed (e.g. direct runner invocation in tests). Values arrive through
    the whitelisted child environment set by CadSandboxRunner.
    """
    try:
        import resource
        import signal
    except ImportError:  # pragma: no cover - non-POSIX
        return

    def _env_int(name: str) -> int:
        try:
            return int(os.environ.get(name, "0") or "0")
        except ValueError:
            return 0

    fsize = _env_int("OWZX_RLIMIT_FSIZE_BYTES")
    cpu_seconds = _env_int("OWZX_RLIMIT_CPU_SECONDS")
    nofile = _env_int("OWZX_RLIMIT_NOFILE")
    try:
        if fsize > 0:
            resource.setrlimit(resource.RLIMIT_FSIZE, (fsize, fsize))
        if cpu_seconds > 0:
            resource.setrlimit(resource.RLIMIT_CPU, (cpu_seconds, cpu_seconds))
        if nofile > 0:
            soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
            resource.setrlimit(resource.RLIMIT_NOFILE, (min(nofile, hard), hard))
    except (OSError, ValueError):
        pass

    def _raise_rlimit(signum: int, frame: Any) -> None:
        raise RuntimeError(f"CAD sandbox resource limit hit (signal {signum})")

    for sig_name in ("SIGXFSZ", "SIGXCPU"):
        sig = getattr(signal, sig_name, None)
        if sig is None:
            continue
        try:
            signal.signal(sig, _raise_rlimit)
        except (OSError, ValueError):
            pass


def main() -> int:
    _apply_resource_limits()
    parser = argparse.ArgumentParser(description="OWzx build123d sandboxed CAD runner")
    parser.add_argument("--script", required=True, help="Path to user/AI CAD Python script")
    parser.add_argument("--out-dir", required=True, help="Output directory for STEP/STL/result")
    parser.add_argument("--name", default="parametric_part", help="Model name")
    parser.add_argument("--params-json", default="", help="JSON dict of PARAMS overrides")
    parser.add_argument("--params-file", default="", help="Path to JSON file of PARAMS overrides")
    parser.add_argument("--stl-tolerance", type=float, default=0.005, help="STL linear tolerance (mm)")
    parser.add_argument("--stl-angular-tolerance", type=float, default=0.1, help="STL angular tolerance (rad)")
    parser.add_argument("--result-json", default="", help="Optional output JSON result path")
    parser.add_argument("--part-local", action="store_true", help="Preserve part-local coordinates without bed alignment")
    parser.add_argument("--check-only", action="store_true", help="Only run AST security and PARAMS parse")
    args = parser.parse_args()
    return run_sandbox(args)


if __name__ == "__main__":
    sys.exit(main())

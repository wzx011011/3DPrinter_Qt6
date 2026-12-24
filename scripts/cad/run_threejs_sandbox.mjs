#!/usr/bin/env node
/**
 * Sandboxed Three.js + Manifold3D parametric CAD runner for OWzx Slicer.
 *
 * CLI contract mirrors scripts/cad/run_build123d_sandbox.py:
 *   --script <path>
 *   --out-dir <dir>
 *   --name <name>
 *   --params-json <json>
 *   --params-file <path>
 *   --stl-tolerance <float>
 *   --stl-angular-tolerance <float>
 *   --result-json <path>
 *   --part-local
 *   --check-only
 *   --timeout-ms <int>
 */

import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import vm from "node:vm";

const __filename = fileURLToPath(import.meta.url);
const __dirname = path.dirname(__filename);

const FORBIDDEN_IDENTIFIERS = new Set([
  "require",
  "import",
  "process",
  "fs",
  "child_process",
  "fetch",
  "eval",
  "Function",
  "globalThis",
  "global",
  "window",
  "self",
  "Buffer",
  "Reflect",
  "Proxy",
  "WebAssembly",
  "SharedArrayBuffer",
  "Atomics",
  "setTimeout",
  "setInterval",
  "setImmediate",
  "queueMicrotask",
  "Deno",
  "Bun",
  "__dirname",
  "__filename",
  "module",
  "exports",
  "constructor",
  "__proto__",
  "__defineGetter__",
  "__defineSetter__",
  "__lookupGetter__",
  "__lookupSetter__",
]);

const FORBIDDEN_BRACKET_STRINGS = new Set([
  "constructor",
  "__proto__",
  "prototype",
  "__defineGetter__",
  "__defineSetter__",
  "__lookupGetter__",
  "__lookupSetter__",
]);

const REGEX_PREV_KEYWORDS = new Set([
  "return",
  "throw",
  "case",
  "default",
  "delete",
  "void",
  "typeof",
  "instanceof",
  "in",
  "of",
  "new",
  "else",
  "do",
  "yield",
  "await",
]);

function parseArgs(argv) {
  const args = {
    script: "",
    outDir: "",
    name: "parametric_part",
    paramsJson: "",
    paramsFile: "",
    stlTolerance: 0.005,
    stlAngularTolerance: 0.1,
    resultJson: "",
    partLocal: false,
    checkOnly: false,
    timeoutMs: 25000,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--script" && i + 1 < argv.length) args.script = argv[++i];
    else if (a === "--out-dir" && i + 1 < argv.length) args.outDir = argv[++i];
    else if (a === "--name" && i + 1 < argv.length) args.name = argv[++i];
    else if (a === "--params-json" && i + 1 < argv.length) args.paramsJson = argv[++i];
    else if (a === "--params-file" && i + 1 < argv.length) args.paramsFile = argv[++i];
    else if (a === "--stl-tolerance" && i + 1 < argv.length) args.stlTolerance = Number(argv[++i]) || 0.005;
    else if (a === "--stl-angular-tolerance" && i + 1 < argv.length) args.stlAngularTolerance = Number(argv[++i]) || 0.1;
    else if (a === "--result-json" && i + 1 < argv.length) args.resultJson = argv[++i];
    else if (a === "--part-local") args.partLocal = true;
    else if (a === "--check-only") args.checkOnly = true;
    else if (a === "--timeout-ms" && i + 1 < argv.length) args.timeoutMs = Math.max(50, Number(argv[++i]) || 25000);
  }
  return args;
}

function writeResult(resultPath, payload) {
  const out = { engine: "threejs", ...payload };
  const text = JSON.stringify(out);
  if (resultPath) {
    const parent = path.dirname(path.resolve(resultPath));
    if (parent) fs.mkdirSync(parent, { recursive: true });
    fs.writeFileSync(resultPath, text, "utf8");
  }
  process.stdout.write(text + "\n");
}

function sanitizeFilenameStem(name) {
  const cleaned = String(name || "")
    .trim()
    .replace(/[^A-Za-z0-9_-]+/g, "_")
    .replace(/^_+|_+$/g, "");
  return cleaned || "parametric_part";
}

function resolveNodeModulesDir() {
  const candidates = [];
  if (process.env.OWZX_THREEJS_NODE_MODULES) {
    const envVal = path.resolve(process.env.OWZX_THREEJS_NODE_MODULES);
    candidates.push(envVal);
    candidates.push(path.join(envVal, "node_modules"));
  }
  if (process.env.OWZX_THREEJS_SANDBOX_DIR) {
    candidates.push(path.join(path.resolve(process.env.OWZX_THREEJS_SANDBOX_DIR), "node_modules"));
  }
  // Packaged app: the lean node_modules ships next to this runner script
  // (EmberSlice.app/Contents/Resources/scripts/cad/node_modules) and takes
  // priority over the shared user cache.
  candidates.push(path.join(__dirname, "node_modules"));
  candidates.push(path.join(os.homedir(), ".cache", "owzx-threejs-sandbox", "node_modules"));
  candidates.push(path.resolve(__dirname, "..", "threejs-sandbox", "node_modules"));
  candidates.push(path.resolve(__dirname, "..", "..", "node_modules"));

  for (const dir of candidates) {
    const threeEntry = path.join(dir, "three", "build", "three.module.js");
    const manifoldEntry = path.join(dir, "manifold-3d", "manifold.js");
    if (fs.existsSync(threeEntry) && fs.existsSync(manifoldEntry)) {
      return { dir, threeEntry, manifoldEntry };
    }
  }
  return null;
}

/**
 * Tokenize JS source cleanly while preserving line numbers and scanning
 * template literal `${...}` interpolations recursively.
 */
function scanSecurityViolations(source) {
  const violations = [];
  const n = source.length;
  let i = 0;
  let line = 1;
  let prevTokenType = "start";
  let prevTokenVal = "";
  const templateBraceStack = [];

  // Joined-string bracket-index tracking: catches ["con"+"structor"] and
  // `${"const"}${"ructor"}` reconstructions of forbidden property names that
  // the single-literal check misses. String-literal index expressions are
  // accumulated across "+" joins (and statically-known template chunks);
  // any dynamic ingredient (ident, number, call, nested interpolation of
  // unknown value) resets the accumulation conservatively.
  let bracketAccum = "";
  let bracketUsed = false;
  let bracketPlus = false;
  let bracketFresh = false;  // true right after "[" until a non-index token
  // Per open template / interpolation frame: statically known chunk chars
  // (chunk), whether any ingredient is dynamic (dynamic), and whether the
  // next literal continues a "+" concatenation (plus).
  const templateFrames = [];

  const addViolation = (ln, msg) => {
    violations.push(`Line ${ln}: ${msg}`);
  };

  const resetBracketAccum = () => {
    bracketAccum = "";
    bracketUsed = false;
    bracketPlus = false;
    bracketFresh = false;
  };

  const noteStringLikeToken = (val, startLine, kind) => {
    if (templateFrames.length > 0) {
      const frame = templateFrames[templateFrames.length - 1];
      if (frame.plus || frame.chunk === "") {
        frame.chunk += val;
        frame.plus = false;
      } else {
        frame.dynamic = true;
      }
      return;  // the bracket side is resolved when the template closes
    }
    if (prevTokenType === "punct" && prevTokenVal === "[" &&
        FORBIDDEN_BRACKET_STRINGS.has(val)) {
      addViolation(startLine, `forbidden bracket property access [${kind}'${val}']`);
    }
    if (bracketUsed && bracketPlus) {
      bracketAccum += val;
      bracketPlus = false;
    } else if (!bracketUsed && prevTokenType === "punct" && prevTokenVal === "[") {
      bracketAccum = val;
      bracketUsed = true;
    } else if (bracketUsed) {
      resetBracketAccum();
    }
  };

  const isIdentStart = (ch) => /[A-Za-z_$]/.test(ch);
  const isIdentPart = (ch) => /[A-Za-z0-9_$]/.test(ch);

  const scanString = (quote) => {
    const startLine = line;
    i++; // skip opening quote
    let val = "";
    while (i < n) {
      const ch = source[i];
      if (ch === "\\") {
        i += 2;
        continue;
      }
      if (ch === quote) {
        i++;
        break;
      }
      if (ch === "\n") {
        line++;
        break;
      }
      val += ch;
      i++;
    }
    noteStringLikeToken(val, startLine, "'");
    prevTokenType = "string";
    prevTokenVal = val;
  };

  const continueTemplate = () => {
    while (i < n) {
      const ch = source[i];
      if (ch === "\\") {
        if (source[i + 1] === "\n") line++;
        i += 2;
        const frame = templateFrames[templateFrames.length - 1];
        if (frame) {
          frame.chunk += "?";
          frame.dynamic = true;  // escape sequences: value not statically known
        }
        continue;
      }
      if (ch === "`") {
        i++;
        const closed = templateFrames.pop();
        if (closed && templateFrames.length > 0) {
          // nested template inside an interpolation: feed its value upward
          const parent = templateFrames[templateFrames.length - 1];
          if (closed.dynamic) parent.dynamic = true;
          else parent.chunk += closed.chunk;
          parent.plus = false;
          prevTokenType = "string";
          prevTokenVal = "`";
          return;
        }
        const val = closed && !closed.dynamic ? closed.chunk : null;
        if (val === null) {
          resetBracketAccum();
        } else {
          const first = !bracketUsed && bracketFresh;
          const wasPlus = bracketUsed && bracketPlus;
          if (first && FORBIDDEN_BRACKET_STRINGS.has(val)) {
            addViolation(line, `forbidden bracket property access [\`${val}\`]`);
          }
          if (first) {
            bracketAccum = val;
            bracketUsed = true;
            bracketPlus = false;
          } else if (wasPlus) {
            bracketAccum += val;
            bracketUsed = true;
            bracketPlus = false;
          } else if (bracketUsed) {
            resetBracketAccum();
          }
        }
        prevTokenType = "string";
        prevTokenVal = "`";
        return;
      }
      if (ch === "$" && source[i + 1] === "{") {
        i += 2;
        templateBraceStack.push(1);
        templateFrames.push({ chunk: "", dynamic: false, plus: false });
        prevTokenType = "punct";
        prevTokenVal = "${";
        return;
      }
      if (ch === "\n") line++;
      i++;
      const frame = templateFrames[templateFrames.length - 1];
      if (frame) frame.chunk += ch;
    }
  };

  while (i < n) {
    const ch = source[i];
    if (ch === "\n") {
      line++;
      i++;
      continue;
    }
    if (ch === " " || ch === "\t" || ch === "\r" || ch === "\f" || ch === "\v") {
      i++;
      continue;
    }
    if (ch === "/" && source[i + 1] === "/") {
      i += 2;
      while (i < n && source[i] !== "\n") i++;
      continue;
    }
    if (ch === "/" && source[i + 1] === "*") {
      i += 2;
      while (i < n && !(source[i] === "*" && source[i + 1] === "/")) {
        if (source[i] === "\n") line++;
        i++;
      }
      if (i < n) i += 2;
      continue;
    }
    if (ch === "'" || ch === '"') {
      scanString(ch);
      continue;
    }
    if (ch === "`") {
      templateFrames.push({ chunk: "", dynamic: false, plus: false });
      i++;
      continueTemplate();
      continue;
    }
    if (ch === "/" && source[i + 1] !== "/" && source[i + 1] !== "*") {
      const canBeRegex =
        prevTokenType === "start" ||
        (prevTokenType === "punct" && !(")]}".includes(prevTokenVal))) ||
        (prevTokenType === "ident" && REGEX_PREV_KEYWORDS.has(prevTokenVal));
      if (canBeRegex) {
        i++;
        let inClass = false;
        while (i < n) {
          const rc = source[i];
          if (rc === "\\") {
            i += 2;
            continue;
          }
          if (rc === "[") inClass = true;
          else if (rc === "]") inClass = false;
          else if (rc === "/" && !inClass) {
            i++;
            while (i < n && /[a-z]/i.test(source[i])) i++;
            break;
          } else if (rc === "\n") {
            line++;
            break;
          }
          i++;
        }
        if (templateFrames.length > 0) {
          templateFrames[templateFrames.length - 1].dynamic = true;
        }
        if (bracketUsed) {
          resetBracketAccum();
        }
        prevTokenType = "regex";
        prevTokenVal = "//";
        continue;
      }
    }

    if (templateBraceStack.length > 0) {
      if (ch === "{") {
        templateBraceStack[templateBraceStack.length - 1]++;
      } else if (ch === "}") {
        templateBraceStack[templateBraceStack.length - 1]--;
        if (templateBraceStack[templateBraceStack.length - 1] === 0) {
          templateBraceStack.pop();
          const closedFrame = templateFrames.pop();
          const parent = templateFrames[templateFrames.length - 1];
          if (closedFrame && parent) {
            if (closedFrame.dynamic) parent.dynamic = true;
            else parent.chunk += closedFrame.chunk;
            parent.plus = false;
          }
          i++;
          continueTemplate();
          continue;
        }
      }
    }

    if (isIdentStart(ch)) {
      const start = i;
      const startLine = line;
      i++;
      while (i < n && isIdentPart(source[i])) i++;
      const ident = source.slice(start, i);

      if (FORBIDDEN_IDENTIFIERS.has(ident)) {
        if (ident === "constructor" || ident === "__proto__") {
          addViolation(startLine, `forbidden prototype/constructor access '${ident}'`);
        } else if (prevTokenType === "punct" && prevTokenVal === ".") {
          if (ident === "eval" || ident === "exec") {
            addViolation(startLine, `forbidden method '.${ident}'`);
          }
        } else {
          addViolation(startLine, `forbidden identifier '${ident}'`);
        }
      }
      if (templateFrames.length > 0) {
        templateFrames[templateFrames.length - 1].dynamic = true;
      }
      if (bracketUsed) {
        resetBracketAccum();
      }
      prevTokenType = "ident";
      prevTokenVal = ident;
      continue;
    }

    if (/[0-9]/.test(ch)) {
      while (i < n && /[0-9A-Za-z._]/.test(source[i])) i++;
      if (templateFrames.length > 0) {
        templateFrames[templateFrames.length - 1].dynamic = true;
      }
      if (bracketUsed) {
        resetBracketAccum();
      }
      prevTokenType = "number";
      prevTokenVal = "0";
      continue;
    }

    if (ch === "[") {
      resetBracketAccum();
      bracketFresh = true;
    } else if (ch === "]") {
      if (bracketUsed && FORBIDDEN_BRACKET_STRINGS.has(bracketAccum)) {
        addViolation(line, `forbidden bracket property access ['${bracketAccum}'] (joined string literals)`);
      }
      resetBracketAccum();
    } else if (ch === "+") {
      if (templateFrames.length > 0) {
        const frame = templateFrames[templateFrames.length - 1];
        if (frame.chunk !== "" && !frame.dynamic) frame.plus = true;
        else frame.dynamic = true;
      }
      if (bracketUsed) bracketPlus = true;
    } else {
      if (templateFrames.length > 0) {
        templateFrames[templateFrames.length - 1].dynamic = true;
      }
      if (bracketUsed) {
        resetBracketAccum();
      }
    }
    prevTokenType = "punct";
    prevTokenVal = ch;
    i++;
  }

  return violations;
}

function parseInlineMeta(commentText) {
  const meta = {};
  if (!commentText) return meta;
  const re = /(min|max|step|unit|label)\s*[:=]\s*([^,#\n]+)/g;
  let m;
  while ((m = re.exec(commentText)) !== null) {
    const key = m[1].trim();
    const raw = m[2].trim().replace(/^["']|["']$/g, "");
    if (key === "min" || key === "max" || key === "step") {
      const num = Number(raw);
      if (Number.isFinite(num)) meta[key] = num;
    } else {
      meta[key] = raw;
    }
  }
  return meta;
}

function inferBounds(val, isInt) {
  if (isInt) {
    const ival = Math.round(val);
    let lo, hi;
    if (ival > 0) {
      lo = Math.max(1, Math.round(ival * 0.2));
      hi = Math.max(ival * 3, ival + 10);
      if (lo >= ival) lo = Math.max(0, ival - 1);
    } else if (ival === 0) {
      lo = 0;
      hi = 20;
    } else {
      lo = ival * 3;
      hi = Math.abs(ival) * 3;
    }
    return [lo, hi, 1];
  }

  const fval = Number(val);
  let lo, hi, step;
  if (fval > 0) {
    lo = Number(Math.max(0.1, fval * 0.2).toFixed(3));
    if (lo >= fval) lo = Number((fval * 0.1).toFixed(3));
    hi = Number(Math.max(fval * 3.0, fval + 10.0).toFixed(3));
    step = fval < 5.0 ? 0.25 : fval < 25.0 ? 0.5 : 1.0;
  } else if (fval === 0) {
    lo = -20.0;
    hi = 20.0;
    step = 0.5;
  } else {
    lo = Number((fval * 3.0).toFixed(3));
    hi = Number((Math.abs(fval) * 3.0).toFixed(3));
    step = 0.5;
  }
  return [lo, hi, step];
}

/**
 * Find matching `{ ... }` block for `PARAMS = { ... }` or `PARAM_SCHEMA = { ... }`.
 */
function findTopLevelObjectAssignment(source, varName) {
  const re = new RegExp(`(?:^|\\n)\\s*(?:(?:const|let|var)\\s+)?${varName}\\s*=\\s*\\{`, "g");
  let match;
  while ((match = re.exec(source)) !== null) {
    const braceStart = source.indexOf("{", match.index);
    if (braceStart < 0) continue;
    let depth = 0;
    let i = braceStart;
    while (i < source.length) {
      const ch = source[i];
      if (ch === "/" && source[i + 1] === "/") {
        while (i < source.length && source[i] !== "\n") i++;
        continue;
      }
      if (ch === "/" && source[i + 1] === "*") {
        i += 2;
        while (i < source.length && !(source[i] === "*" && source[i + 1] === "/")) i++;
        i += 2;
        continue;
      }
      if (ch === "'" || ch === '"' || ch === "`") {
        const q = ch;
        i++;
        while (i < source.length) {
          if (source[i] === "\\") {
            i += 2;
            continue;
          }
          if (source[i] === q) {
            i++;
            break;
          }
          i++;
        }
        continue;
      }
      if (ch === "{") depth++;
      else if (ch === "}") {
        depth--;
        if (depth === 0) {
          let stmtEnd = i + 1;
          while (stmtEnd < source.length && (source[stmtEnd] === " " || source[stmtEnd] === "\t")) stmtEnd++;
          if (source[stmtEnd] === ";") stmtEnd++;
          return {
            objText: source.slice(braceStart, i + 1),
            braceStart,
            braceEnd: i + 1,
            stmtEnd,
          };
        }
      }
      i++;
    }
  }
  return null;
}

function evalObjectLiteralSafe(objText) {
  const sandbox = Object.create(null);
  sandbox.Math = Math;
  const ctx = vm.createContext(sandbox, {
    codeGeneration: { strings: false, wasm: false },
  });
  const s = new vm.Script(`(${objText})`);
  return s.runInContext(ctx, { timeout: 500 });
}

function extractInlineCommentsForParams(source, objBlock) {
  const metaMap = {};
  const inner = source.slice(objBlock.braceStart + 1, objBlock.braceEnd - 1);
  const lines = inner.split("\n");
  for (const ln of lines) {
    const commentIdx = ln.indexOf("//");
    if (commentIdx < 0) continue;
    const before = ln.slice(0, commentIdx);
    const keyMatch = before.match(/^\s*(?:["']([^"']+)["']|([A-Za-z_$][A-Za-z0-9_$]*))\s*:/);
    if (!keyMatch) continue;
    const key = keyMatch[1] || keyMatch[2];
    const meta = parseInlineMeta(ln.slice(commentIdx + 2));
    if (Object.keys(meta).length > 0) {
      metaMap[key] = meta;
    }
  }
  return metaMap;
}

function extractParamsAndSchema(source) {
  const paramsBlock = findTopLevelObjectAssignment(source, "PARAMS");
  const schemaBlock = findTopLevelObjectAssignment(source, "PARAM_SCHEMA");

  let rawParams = {};
  let inlineMeta = {};
  let explicitSchema = {};
  let usesDictEntries = false;

  if (paramsBlock) {
    try {
      const parsed = evalObjectLiteralSafe(paramsBlock.objText);
      if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) {
        rawParams = parsed;
      }
    } catch {
      rawParams = {};
    }
    inlineMeta = extractInlineCommentsForParams(source, paramsBlock);
  }

  if (schemaBlock) {
    try {
      const parsed = evalObjectLiteralSafe(schemaBlock.objText);
      if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) {
        explicitSchema = parsed;
      }
    } catch {
      explicitSchema = {};
    }
  }

  const scalarParams = {};
  const schemaByName = {};

  for (const [key, rawVal] of Object.entries(rawParams)) {
    const meta = {};
    let val = rawVal;
    if (rawVal && typeof rawVal === "object" && !Array.isArray(rawVal)) {
      usesDictEntries = true;
      val = rawVal.value !== undefined ? rawVal.value : rawVal.default !== undefined ? rawVal.default : 0.0;
      for (const mk of ["min", "max", "step", "unit", "label"]) {
        if (rawVal[mk] !== undefined) meta[mk] = rawVal[mk];
      }
    }
    if (inlineMeta[key]) Object.assign(meta, inlineMeta[key]);
    if (explicitSchema[key] && typeof explicitSchema[key] === "object") {
      Object.assign(meta, explicitSchema[key]);
    }

    scalarParams[key] = val;
    const entry = { name: key, value: val };

    if (typeof val === "boolean") {
      entry.type = "boolean";
      entry.inferredBounds = false;
    } else if (typeof val === "number" && Number.isFinite(val)) {
      // Match Python semantics: treat integer-valued sliders with integer min/max/step or explicit integer hint,
      // otherwise number. Note in JS all numbers are IEEE-754 floats; preserve integer descriptor if val is integer
      // AND (meta.step === undefined || Number.isInteger(meta.step)) AND no decimal dot on default unless step is int.
      const isInt =
        Number.isInteger(val) &&
        (meta.step === undefined || Number.isInteger(meta.step)) &&
        (meta.min === undefined || Number.isInteger(meta.min)) &&
        (meta.max === undefined || Number.isInteger(meta.max)) &&
        meta.step !== 0.5 &&
        meta.step !== 0.25 &&
        meta.step !== 0.1;
      const [lo, hi, st] = inferBounds(val, isInt);
      const hasBounds = meta.min !== undefined && meta.max !== undefined;
      if (isInt) {
        entry.type = "integer";
        entry.min = Math.round(meta.min !== undefined ? meta.min : lo);
        entry.max = Math.round(meta.max !== undefined ? meta.max : hi);
        entry.step = Math.round(meta.step !== undefined ? meta.step : st);
      } else {
        entry.type = "number";
        entry.min = Number(meta.min !== undefined ? meta.min : lo);
        entry.max = Number(meta.max !== undefined ? meta.max : hi);
        entry.step = Number(meta.step !== undefined ? meta.step : st);
      }
      entry.unit = String(meta.unit !== undefined ? meta.unit : "mm");
      entry.inferredBounds = !hasBounds;
    } else {
      entry.type = "string";
      entry.value = String(val);
      entry.inferredBounds = false;
      if (meta.unit !== undefined) entry.unit = String(meta.unit);
    }

    entry.label = meta.label !== undefined && String(meta.label).trim() ? String(meta.label).trim() : key;
    schemaByName[key] = entry;
  }

  return {
    baseParams: scalarParams,
    schemaByName,
    paramsBlock,
    usesDictEntries,
  };
}

function coerceParamOverrides(baseParams, schemaByName, overrides) {
  const effective = { ...baseParams };
  const updatedSchema = {};
  for (const [k, v] of Object.entries(schemaByName)) {
    updatedSchema[k] = { ...v };
  }

  if (!overrides || Object.keys(overrides).length === 0) {
    return { effective, paramSchema: Object.values(updatedSchema), error: null };
  }

  for (const [key, newVal] of Object.entries(overrides)) {
    if (!(key in effective)) {
      return {
        effective: {},
        paramSchema: [],
        error: `Unknown parameter '${key}'. Available PARAMS keys: ${Object.keys(effective).join(", ")}`,
      };
    }
    const curVal = effective[key];
    const schemaEntry = updatedSchema[key];
    let coerced;

    if (typeof curVal === "boolean") {
      if (typeof newVal === "boolean") coerced = newVal;
      else if (typeof newVal === "string" && ["true", "false", "1", "0"].includes(newVal.toLowerCase())) {
        coerced = ["true", "1"].includes(newVal.toLowerCase());
      } else if (typeof newVal === "number") {
        coerced = Boolean(newVal);
      } else {
        return { effective: {}, paramSchema: [], error: `Parameter '${key}' expects boolean, got ${typeof newVal}` };
      }
    } else if (typeof curVal === "number") {
      if (typeof newVal !== "number" || !Number.isFinite(newVal)) {
        return { effective: {}, paramSchema: [], error: `Parameter '${key}' expects finite number` };
      }
      coerced = schemaEntry && schemaEntry.type === "integer" ? Math.round(newVal) : newVal;
    } else {
      coerced = String(newVal);
    }

    effective[key] = coerced;
    if (schemaEntry) schemaEntry.value = coerced;
  }

  return { effective, paramSchema: Object.values(updatedSchema), error: null };
}

function injectParamOverridesSingleLine(source, paramsBlock, usesDictEntries) {
  if (!paramsBlock) return source;
  // Insert on the exact same line right after PARAMS = {...}; so line numbers remain 100% unchanged.
  let injection = ";";
  if (usesDictEntries) {
    injection +=
      "for(const __k of Object.keys(PARAMS)){if(PARAMS[__k]&&typeof PARAMS[__k]==='object'){PARAMS[__k]=PARAMS[__k].value!==undefined?PARAMS[__k].value:(PARAMS[__k].default!==undefined?PARAMS[__k].default:0);}}";
  }
  injection += "Object.assign(PARAMS,__OWZX_PARAM_OVERRIDES__);";
  return source.slice(0, paramsBlock.stmtEnd) + injection + source.slice(paramsBlock.stmtEnd);
}

function extractErrorLineFromStack(stackStr, scriptLabel, maxUserLine) {
  if (!stackStr) return 0;
  const escaped = scriptLabel.replace(/[.*+?^${}()|[\]\\]/g, "\\$&");
  const re = new RegExp(`${escaped}:(\\d+)`, "g");
  let m;
  while ((m = re.exec(stackStr)) !== null) {
    const ln = Number(m[1]);
    if (ln >= 1 && ln <= maxUserLine) return ln;
  }
  const fallbackRe = new RegExp(`${escaped}:(\\d+)`);
  const fm = stackStr.match(fallbackRe);
  return fm ? Math.min(maxUserLine, Math.max(1, Number(fm[1]))) : 0;
}

/**
 * Weld vertices via spatial hash quantization (1e-4 mm), ensure outward winding,
 * auto-cap simple open boundary loops if present, and build a Manifold.
 * Falls back to raw triangles if Manifold construction rejects a defective mesh.
 */
function convertMeshToManifoldOrFallback(THREE, wasm, mesh) {
  const geom = mesh.geometry;
  if (!geom || !geom.attributes || !geom.attributes.position) return null;

  const pos = geom.attributes.position;
  const idx = geom.index;
  const triCountRaw = idx ? Math.floor(idx.count / 3) : Math.floor(pos.count / 3);
  if (triCountRaw <= 0) return null;

  const mat = mesh.matrixWorld;
  const flipWindingByDet = mat.determinant() < 0;
  const vec = new THREE.Vector3();
  const QUANT = 10000; // 1e-4 mm grid quantization

  const vertMap = new Map();
  const verts = []; // flat [x, y, z, ...]

  const snapZero = (x) => (Math.abs(x) < 1e-7 ? 0 : x);

  const getWeldedIndex = (vIdx) => {
    vec.fromBufferAttribute(pos, vIdx).applyMatrix4(mat);
    if (!Number.isFinite(vec.x) || !Number.isFinite(vec.y) || !Number.isFinite(vec.z)) {
      return -1;
    }
    const qx = Math.round(vec.x * QUANT);
    const qy = Math.round(vec.y * QUANT);
    const qz = Math.round(vec.z * QUANT);
    const key = `${qx},${qy},${qz}`;
    let id = vertMap.get(key);
    if (id === undefined) {
      id = verts.length / 3;
      vertMap.set(key, id);
      verts.push(snapZero(vec.x), snapZero(vec.y), snapZero(vec.z));
    }
    return id;
  };

  const tris = [];
  for (let t = 0; t < triCountRaw; t++) {
    const i0 = idx ? idx.getX(t * 3) : t * 3;
    let i1 = idx ? idx.getX(t * 3 + 1) : t * 3 + 1;
    let i2 = idx ? idx.getX(t * 3 + 2) : t * 3 + 2;
    if (flipWindingByDet) {
      const tmp = i1;
      i1 = i2;
      i2 = tmp;
    }
    const a = getWeldedIndex(i0);
    const b = getWeldedIndex(i1);
    const c = getWeldedIndex(i2);
    if (a < 0 || b < 0 || c < 0) continue;
    if (a === b || b === c || c === a) continue;
    tris.push(a, b, c);
  }

  if (tris.length === 0) return null;

  // Attempt boundary-loop fan capping if the mesh has open boundaries and no non-manifold edges.
  autoCapOpenBoundaryLoops(verts, tris);

  // Ensure outward orientation via signed volume sum.
  let signedVol6 = 0;
  for (let t = 0; t < tris.length; t += 3) {
    const ia = tris[t] * 3;
    const ib = tris[t + 1] * 3;
    const ic = tris[t + 2] * 3;
    const ax = verts[ia], ay = verts[ia + 1], az = verts[ia + 2];
    const bx = verts[ib], by = verts[ib + 1], bz = verts[ib + 2];
    const cx = verts[ic], cy = verts[ic + 1], cz = verts[ic + 2];
    signedVol6 +=
      ax * (by * cz - bz * cy) -
      ay * (bx * cz - bz * cx) +
      az * (bx * cy - by * cx);
  }
  if (signedVol6 < 0) {
    for (let t = 0; t < tris.length; t += 3) {
      const tmp = tris[t + 1];
      tris[t + 1] = tris[t + 2];
      tris[t + 2] = tmp;
    }
  }

  const buildManifoldFromArrays = (vArr, tArr, useMerge = false) => {
    const meshObj = new wasm.Mesh({
      numProp: 3,
      vertProperties: new Float32Array(vArr),
      triVerts: new Uint32Array(tArr),
    });
    const inputMesh = useMerge ? meshObj.merge(1e-3) : meshObj;
    const m = new wasm.Manifold(inputMesh);
    if (m.status() !== "NoError" || m.isEmpty()) {
      m.delete();
      return null;
    }
    return m;
  };

  try {
    const m = buildManifoldFromArrays(verts, tris, false);
    if (m) return { manifold: m, raw: null };
  } catch {
    // retry with tolerance merge below
  }

  try {
    const m = buildManifoldFromArrays(verts, tris, true);
    if (m) return { manifold: m, raw: null };
  } catch {
    // fall back to raw triangle soup
  }

  return {
    manifold: null,
    raw: { verts, tris },
  };
}

function autoCapOpenBoundaryLoops(verts, tris) {
  const halfEdges = new Map();
  for (let t = 0; t < tris.length; t += 3) {
    const a = tris[t], b = tris[t + 1], c = tris[t + 2];
    for (const [u, v] of [[a, b], [b, c], [c, a]]) {
      const key = `${u},${v}`;
      halfEdges.set(key, (halfEdges.get(key) || 0) + 1);
    }
  }

  const neededCapEdges = new Map(); // u -> [v, ...] where (v -> u) exists without (u -> v)
  let openCount = 0;
  for (const [key, count] of halfEdges.entries()) {
    if (count > 1) return; // non-manifold; skip heuristic capping
    const comma = key.indexOf(",");
    const u = Number(key.slice(0, comma));
    const v = Number(key.slice(comma + 1));
    if (!halfEdges.has(`${v},${u}`)) {
      openCount++;
      if (!neededCapEdges.has(v)) neededCapEdges.set(v, []);
      neededCapEdges.get(v).push(u);
    }
  }

  if (openCount === 0) return;

  // Trace closed boundary loops.
  while (neededCapEdges.size > 0) {
    const start = neededCapEdges.keys().next().value;
    const loop = [start];
    let curr = start;
    let guard = 0;
    while (guard++ < openCount + 4) {
      const outs = neededCapEdges.get(curr);
      if (!outs || outs.length === 0) break;
      const next = outs.pop();
      if (outs.length === 0) neededCapEdges.delete(curr);
      if (next === start) break;
      loop.push(next);
      curr = next;
    }
    if (loop.length >= 3) {
      let cx = 0, cy = 0, cz = 0;
      for (const vid of loop) {
        cx += verts[vid * 3];
        cy += verts[vid * 3 + 1];
        cz += verts[vid * 3 + 2];
      }
      cx /= loop.length;
      cy /= loop.length;
      cz /= loop.length;
      const centerIdx = verts.length / 3;
      verts.push(cx, cy, cz);
      for (let i = 0; i < loop.length; i++) {
        const a = loop[i];
        const b = loop[(i + 1) % loop.length];
        tris.push(a, b, centerIdx);
      }
    }
  }
}

function collectMeshes(THREE, rootObj) {
  rootObj.updateMatrixWorld(true);
  const meshes = [];
  rootObj.traverse((node) => {
    if (node.visible === false) return;
    if (node.isMesh && node.geometry && node.geometry.attributes && node.geometry.attributes.position) {
      meshes.push(node);
    }
  });
  return meshes;
}

function solidifyObject3D(THREE, wasm, rootObj, yUp) {
  const meshes = collectMeshes(THREE, rootObj);
  if (meshes.length === 0) {
    return { ok: false, error: "Object3D contains no visible Mesh with position geometry." };
  }

  const manifolds = [];
  const rawFallbacks = [];
  for (const mesh of meshes) {
    const conv = convertMeshToManifoldOrFallback(THREE, wasm, mesh);
    if (!conv) continue;
    if (conv.manifold) manifolds.push(conv.manifold);
    else if (conv.raw) rawFallbacks.push(conv.raw);
  }

  if (manifolds.length === 0 && rawFallbacks.length === 0) {
    return { ok: false, error: "All child meshes produced empty or invalid geometry." };
  }

  let unioned = null;
  if (manifolds.length === 1) {
    unioned = manifolds[0];
  } else if (manifolds.length > 1) {
    unioned = wasm.Manifold.union(manifolds);
    for (const m of manifolds) m.delete();
    if (unioned.status() !== "NoError" || unioned.isEmpty()) {
      const st = unioned.status();
      unioned.delete();
      return { ok: false, error: `Manifold.union failed with status: ${st}` };
    }
  }

  if (unioned && yUp) {
    const rotated = unioned.rotate([90, 0, 0]);
    unioned.delete();
    unioned = rotated;
  }

  return {
    ok: true,
    manifold: unioned,
    rawFallbacks,
    yUp,
  };
}

function transformRawFallbacks(rawFallbacks, yUp, dx, dy, dz, preMatrix = null) {
  const outVerts = [];
  const outTris = [];
  let vertOffset = 0;
  const m = preMatrix ? preMatrix.elements : null;
  for (const fb of rawFallbacks) {
    const { verts, tris } = fb;
    for (let i = 0; i < verts.length; i += 3) {
      let x = verts[i];
      let y = verts[i + 1];
      let z = verts[i + 2];
      if (m) {
        const tx = m[0] * x + m[4] * y + m[8] * z + m[12];
        const ty = m[1] * x + m[5] * y + m[9] * z + m[13];
        const tz = m[2] * x + m[6] * y + m[10] * z + m[14];
        x = tx;
        y = ty;
        z = tz;
      }
      if (yUp) {
        const ny = -z;
        const nz = y;
        y = ny;
        z = nz;
      }
      outVerts.push(x + dx, y + dy, z + dz);
    }
    for (let t = 0; t < tris.length; t++) {
      outTris.push(tris[t] + vertOffset);
    }
    vertOffset += verts.length / 3;
  }
  return { verts: outVerts, tris: outTris };
}

function computeRawFallbackBounds(rawFallbacks, yUp) {
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
  for (const fb of rawFallbacks) {
    const { verts } = fb;
    for (let i = 0; i < verts.length; i += 3) {
      let x = verts[i];
      let y = verts[i + 1];
      let z = verts[i + 2];
      if (yUp) {
        const ny = -z;
        const nz = y;
        y = ny;
        z = nz;
      }
      if (x < minX) minX = x;
      if (y < minY) minY = y;
      if (z < minZ) minZ = z;
      if (x > maxX) maxX = x;
      if (y > maxY) maxY = y;
      if (z > maxZ) maxZ = z;
    }
  }
  return { min: [minX, minY, minZ], max: [maxX, maxY, maxZ] };
}

function writeBinaryStlFromBuffers(stlPath, vertSources) {
  // vertSources: array of { vertProperties, numProp, triVerts }
  let totalTris = 0;
  for (const src of vertSources) {
    totalTris += Math.floor(src.triVerts.length / 3);
  }

  const headerSize = 84;
  const buf = Buffer.allocUnsafe(headerSize + totalTris * 50);
  buf.fill(0, 0, 80);
  buf.write("OWzx Slicer Three.js+Manifold3D Binary STL", 0, "ascii");
  buf.writeUInt32LE(totalTris, 80);

  let offset = 84;
  const normVal = (v) => (v === 0 ? 0 : v);

  for (const src of vertSources) {
    const { vertProperties, numProp, triVerts } = src;
    const nTri = Math.floor(triVerts.length / 3);
    for (let t = 0; t < nTri; t++) {
      const i0 = triVerts[t * 3] * numProp;
      const i1 = triVerts[t * 3 + 1] * numProp;
      const i2 = triVerts[t * 3 + 2] * numProp;

      const x0 = normVal(vertProperties[i0]);
      const y0 = normVal(vertProperties[i0 + 1]);
      const z0 = normVal(vertProperties[i0 + 2]);
      const x1 = normVal(vertProperties[i1]);
      const y1 = normVal(vertProperties[i1 + 1]);
      const z1 = normVal(vertProperties[i1 + 2]);
      const x2 = normVal(vertProperties[i2]);
      const y2 = normVal(vertProperties[i2 + 1]);
      const z2 = normVal(vertProperties[i2 + 2]);

      const ux = x1 - x0, uy = y1 - y0, uz = z1 - z0;
      const vx = x2 - x0, vy = y2 - y0, vz = z2 - z0;
      let nx = uy * vz - uz * vy;
      let ny = uz * vx - ux * vz;
      let nz = ux * vy - uy * vx;
      const nLen = Math.hypot(nx, ny, nz);
      if (nLen > 1e-12) {
        nx /= nLen;
        ny /= nLen;
        nz /= nLen;
      } else {
        nx = 0;
        ny = 0;
        nz = 0;
      }

      buf.writeFloatLE(nx, offset);
      buf.writeFloatLE(ny, offset + 4);
      buf.writeFloatLE(nz, offset + 8);
      buf.writeFloatLE(x0, offset + 12);
      buf.writeFloatLE(y0, offset + 16);
      buf.writeFloatLE(z0, offset + 20);
      buf.writeFloatLE(x1, offset + 24);
      buf.writeFloatLE(y1, offset + 28);
      buf.writeFloatLE(z1, offset + 32);
      buf.writeFloatLE(x2, offset + 36);
      buf.writeFloatLE(y2, offset + 40);
      buf.writeFloatLE(z2, offset + 44);
      buf.writeUInt16LE(0, offset + 48);
      offset += 50;
    }
  }

  fs.mkdirSync(path.dirname(path.resolve(stlPath)), { recursive: true });
  fs.writeFileSync(stlPath, buf);
  return totalTris;
}

/**
 * Inspect binary STL directly on disk for edge watertightness and manifoldness.
 * Matches _inspect_binary_stl in run_build123d_sandbox.py.
 */
function inspectBinaryStl(stlPath) {
  const data = fs.readFileSync(stlPath);
  if (data.length < 84) return { triCount: 0, openEdges: 0, nonManifoldEdges: 0 };
  const triCount = data.readUInt32LE(80);
  if (triCount <= 0 || data.length < 84 + triCount * 50) {
    return { triCount: 0, openEdges: 0, nonManifoldEdges: 0 };
  }

  const halfEdges = new Map();
  let offset = 84;
  for (let t = 0; t < triCount; t++) {
    const v0 = data.subarray(offset + 12, offset + 24).toString("latin1");
    const v1 = data.subarray(offset + 24, offset + 36).toString("latin1");
    const v2 = data.subarray(offset + 36, offset + 48).toString("latin1");
    offset += 50;

    const edges = [[v0, v1], [v1, v2], [v2, v0]];
    for (const [a, b] of edges) {
      if (a === b) continue;
      const key = a + "|" + b;
      halfEdges.set(key, (halfEdges.get(key) || 0) + 1);
    }
  }

  let openEdges = 0;
  let nonManifoldEdges = 0;
  for (const [key, count] of halfEdges.entries()) {
    const a = key.slice(0, 12);
    const b = key.slice(13);
    const revCount = halfEdges.get(b + "|" + a) || 0;
    if (count !== 1 || revCount !== 1) {
      if (revCount === 0) openEdges += count;
      else nonManifoldEdges += 1;
    }
  }

  return { triCount, openEdges, nonManifoldEdges };
}

function computeStatsFromBuffers(vertSources) {
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
  let signedVol6 = 0;
  let area = 0;
  for (const src of vertSources) {
    const { vertProperties, numProp, triVerts } = src;
    for (let t = 0; t < triVerts.length; t += 3) {
      const ia = triVerts[t] * numProp;
      const ib = triVerts[t + 1] * numProp;
      const ic = triVerts[t + 2] * numProp;
      const ax = vertProperties[ia], ay = vertProperties[ia + 1], az = vertProperties[ia + 2];
      const bx = vertProperties[ib], by = vertProperties[ib + 1], bz = vertProperties[ib + 2];
      const cx = vertProperties[ic], cy = vertProperties[ic + 1], cz = vertProperties[ic + 2];
      for (const [x, y, z] of [[ax, ay, az], [bx, by, bz], [cx, cy, cz]]) {
        if (x < minX) minX = x;
        if (y < minY) minY = y;
        if (z < minZ) minZ = z;
        if (x > maxX) maxX = x;
        if (y > maxY) maxY = y;
        if (z > maxZ) maxZ = z;
      }
      signedVol6 += ax * (by * cz - bz * cy) - ay * (bx * cz - bz * cx) + az * (bx * cy - by * cx);
      const ux = bx - ax, uy = by - ay, uz = bz - az;
      const vx = cx - ax, vy = cy - ay, vz = cz - az;
      area += 0.5 * Math.hypot(uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx);
    }
  }
  return {
    bboxMin: [minX, minY, minZ],
    bboxMax: [maxX, maxY, maxZ],
    volumeMm3: Math.abs(signedVol6) / 6.0,
    areaMm2: area,
  };
}

async function main() {
  const args = parseArgs(process.argv.slice(2));
  if (!args.script || !args.outDir) {
    process.stderr.write("Usage: run_threejs_sandbox.mjs --script <path> --out-dir <dir> [options]\n");
    process.exit(1);
  }

  const scriptPath = path.resolve(args.script);
  const outDir = path.resolve(args.outDir);
  fs.mkdirSync(outDir, { recursive: true });
  const resultPath = args.resultJson ? path.resolve(args.resultJson) : path.join(outDir, "cad_result.json");

  if (!fs.existsSync(scriptPath)) {
    writeResult(resultPath, {
      ok: false,
      errorType: "environment_error",
      error: `Script file not found: ${scriptPath}`,
      stderr: `Script file not found: ${scriptPath}`,
    });
    process.exit(1);
  }

  const source = fs.readFileSync(scriptPath, "utf8");
  if (!source.trim()) {
    writeResult(resultPath, {
      ok: false,
      errorType: "syntax_error",
      error: "Script is empty",
      stderr: "SyntaxError: script is empty",
      errorLine: 1,
    });
    process.exit(1);
  }

  // 1. Static security check before compilation/execution.
  const securityViolations = scanSecurityViolations(source);
  if (securityViolations.length > 0) {
    const msg = "Sandbox security violation: " + securityViolations.slice(0, 5).join("; ");
    writeResult(resultPath, {
      ok: false,
      errorType: "security_violation",
      error: msg,
      stderr: securityViolations.join("\n"),
      securityViolations,
    });
    process.exit(1);
  }

  // 2. Extract PARAMS & schema and apply overrides.
  const { baseParams, schemaByName, paramsBlock, usesDictEntries } = extractParamsAndSchema(source);
  let overrides = {};
  try {
    if (args.paramsFile) {
      const loaded = JSON.parse(fs.readFileSync(args.paramsFile, "utf8"));
      if (loaded && typeof loaded === "object" && !Array.isArray(loaded)) overrides = loaded;
    } else if (args.paramsJson) {
      const loaded = JSON.parse(args.paramsJson);
      if (loaded && typeof loaded === "object" && !Array.isArray(loaded)) overrides = loaded;
    }
  } catch (err) {
    writeResult(resultPath, {
      ok: false,
      errorType: "runtime_error",
      error: `Failed to parse parameter overrides JSON: ${err.message}`,
      stderr: String(err.stack || err.message),
      params: baseParams,
      paramSchema: Object.values(schemaByName),
    });
    process.exit(1);
  }

  const { effective: effectiveParams, paramSchema, error: paramErr } = coerceParamOverrides(
    baseParams,
    schemaByName,
    overrides
  );
  if (paramErr) {
    writeResult(resultPath, {
      ok: false,
      errorType: "runtime_error",
      error: paramErr,
      stderr: paramErr,
      params: baseParams,
      paramSchema: Object.values(schemaByName),
    });
    process.exit(1);
  }

  if (args.checkOnly) {
    // Also validate JS syntax in check-only mode.
    const scriptLabel = "<cad_script>";
    const userLineCount = source.split("\n").length;
    try {
      new vm.Script(source, { filename: scriptLabel });
    } catch (err) {
      const line = extractErrorLineFromStack(String(err.stack || ""), scriptLabel, userLineCount) || 1;
      writeResult(resultPath, {
        ok: false,
        errorType: "syntax_error",
        error: `SyntaxError at line ${line}: ${err.message}`,
        stderr: String(err.stack || err.message),
        errorLine: line,
      });
      process.exit(1);
    }
    writeResult(resultPath, {
      ok: true,
      name: args.name,
      params: effectiveParams,
      paramSchema,
    });
    process.exit(0);
  }

  // 3. Load three + manifold-3d.
  const pkgPaths = resolveNodeModulesDir();
  if (!pkgPaths) {
    writeResult(resultPath, {
      ok: false,
      errorType: "environment_error",
      error:
        "three / manifold-3d not found. Run scripts/cad/setup_threejs_sandbox.sh or set OWZX_THREEJS_NODE_MODULES.",
      stderr: "Missing three and manifold-3d in ~/.cache/owzx-threejs-sandbox",
    });
    process.exit(1);
  }

  let THREE, wasm;
  let threeVersion = "unknown";
  let manifoldVersion = "unknown";
  try {
    THREE = await import(pathToFileURL(pkgPaths.threeEntry).href);
    const ManifoldModule = (await import(pathToFileURL(pkgPaths.manifoldEntry).href)).default;
    wasm = await ManifoldModule();
    wasm.setup();
    try {
      const tPkg = JSON.parse(fs.readFileSync(path.join(pkgPaths.dir, "three", "package.json"), "utf8"));
      threeVersion = tPkg.version || threeVersion;
    } catch {}
    try {
      const mPkg = JSON.parse(fs.readFileSync(path.join(pkgPaths.dir, "manifold-3d", "package.json"), "utf8"));
      manifoldVersion = mPkg.version || manifoldVersion;
    } catch {}
  } catch (err) {
    writeResult(resultPath, {
      ok: false,
      errorType: "environment_error",
      error: `Failed to initialize three / manifold-3d: ${err.message}`,
      stderr: String(err.stack || err.message),
    });
    process.exit(1);
  }

  // 4. Prepare isolated VM context and compile script.
  const scriptLabel = "<cad_script>";
  const userLineCount = source.split("\n").length;
  const injectedSource = injectParamOverridesSingleLine(source, paramsBlock, usesDictEntries);
  const wrappedSource =
    injectedSource +
    "\n;(typeof __OWZX_CAPTURE__==='function'&&__OWZX_CAPTURE__({" +
    "RESULT:typeof RESULT!=='undefined'?RESULT:undefined," +
    "result:typeof result!=='undefined'?result:undefined," +
    "scene:typeof scene!=='undefined'?scene:undefined," +
    "group:typeof group!=='undefined'?group:undefined," +
    "model:typeof model!=='undefined'?model:undefined," +
    "mesh:typeof mesh!=='undefined'?mesh:undefined," +
    "part:typeof part!=='undefined'?part:undefined," +
    "PARAMS:typeof PARAMS!=='undefined'?PARAMS:undefined," +
    "Y_UP:typeof Y_UP!=='undefined'?Y_UP:undefined" +
    "}));\n";

  let compiledScript;
  try {
    compiledScript = new vm.Script(wrappedSource, { filename: scriptLabel });
  } catch (err) {
    const line = extractErrorLineFromStack(String(err.stack || ""), scriptLabel, userLineCount) || 1;
    writeResult(resultPath, {
      ok: false,
      errorType: "syntax_error",
      error: `SyntaxError at line ${line}: ${err.message}`,
      stderr: String(err.stack || err.message),
      errorLine: line,
    });
    process.exit(1);
  }

  const stdoutChunks = [];
  const stderrChunks = [];
  const formatConsole = (items) =>
    items
      .map((x) => {
        if (typeof x === "string") return x;
        try {
          return JSON.stringify(x);
        } catch {
          return String(x);
        }
      })
      .join(" ");

  const safeConsole = Object.freeze({
    log: (...a) => stdoutChunks.push(formatConsole(a)),
    info: (...a) => stdoutChunks.push(formatConsole(a)),
    warn: (...a) => stderrChunks.push(formatConsole(a)),
    error: (...a) => stderrChunks.push(formatConsole(a)),
  });

  const capturedSteps = [];
  const execStartNs = process.hrtime.bigint();
  let capturedBindings = {};

  const stepFn = (title, obj3d) => {
    if (capturedSteps.length >= 12) return;
    if (!obj3d || !(obj3d instanceof THREE.Object3D)) return;
    obj3d.updateWorldMatrix(true, false);
    const capturedMatrix = obj3d.matrixWorld.clone();
    const solid = solidifyObject3D(THREE, wasm, obj3d, false);
    if (!solid.ok) return;
    const elapsedMs = Number((process.hrtime.bigint() - execStartNs) / 1000000n);
    capturedSteps.push({
      index: capturedSteps.length,
      title: String(title || "").trim() || `步骤 ${capturedSteps.length + 1}`,
      manifold: solid.manifold,
      rawFallbacks: solid.rawFallbacks,
      elapsedMs,
      obj3d,
      capturedMatrix,
    });
  };

  // LLM-compatibility helper: models occasionally hallucinate a CSG helper
  // named `manifoldUnion`. The real Manifold3D union already runs inside
  // solidifyObject3D on every mesh of the captured group, so this shim only
  // flattens nested arrays / THREE.Object3D / THREE.Group arguments into a
  // fresh THREE.Group and returns it. Built exclusively from the
  // sandbox-visible THREE namespace — no host objects, globals or prototypes
  // leak into the VM.
  const manifoldUnion = (...args) => {
    const group = new THREE.Group();
    const flat = (items) => {
      for (const item of items) {
        if (Array.isArray(item)) {
          flat(item);
        } else if (item && item instanceof THREE.Object3D) {
          group.add(item);
        }
      }
    };
    flat(args);
    return group;
  };

  const sandbox = {
    THREE,
    PARAMS: { ...effectiveParams },
    STEP: stepFn,
    manifoldUnion,
    console: safeConsole,
    __OWZX_PARAM_OVERRIDES__: effectiveParams,
    __OWZX_CAPTURE__: (b) => {
      if (b && typeof b === "object") capturedBindings = b;
    },
  };

  const cleanupSteps = () => {
    for (const s of capturedSteps) {
      if (s.manifold) {
        try {
          s.manifold.delete();
        } catch {}
        s.manifold = null;
      }
    }
  };

  const vmContext = vm.createContext(sandbox, {
    name: "OWzxThreejsSandbox",
    codeGeneration: { strings: false, wasm: false },
  });

  try {
    compiledScript.runInContext(vmContext, {
      timeout: args.timeoutMs,
      breakOnSigint: true,
    });
  } catch (err) {
    cleanupSteps();
    if (err && err.code === "ERR_SCRIPT_EXECUTION_TIMEOUT") {
      writeResult(resultPath, {
        ok: false,
        errorType: "timeout",
        error: `Three.js CAD script timed out after ${args.timeoutMs} ms`,
        stderr: String(err.stack || err.message),
        stdout: stdoutChunks.join("\n"),
        params: effectiveParams,
        paramSchema,
      });
      process.exit(1);
    }
    const line = extractErrorLineFromStack(String(err && err.stack ? err.stack : ""), scriptLabel, userLineCount);
    const errMsg = err && err.message ? `${err.name || "Error"}: ${err.message}` : String(err);
    const errStack = String(err && err.stack ? err.stack : errMsg);
    writeResult(resultPath, {
      ok: false,
      errorType: "runtime_error",
      error: errMsg,
      stderr: [stderrChunks.join("\n"), errStack].filter(Boolean).join("\n"),
      stdout: stdoutChunks.join("\n"),
      errorLine: line,
      params: effectiveParams,
      paramSchema,
    });
    process.exit(1);
  }

  // 5. Resolve resulting Object3D.
  let candidate = null;
  for (const key of ["RESULT", "result", "scene", "group", "model", "mesh", "part"]) {
    const val = capturedBindings[key] !== undefined ? capturedBindings[key] : sandbox[key];
    if (val && val instanceof THREE.Object3D) {
      candidate = val;
      break;
    }
  }

  if (!candidate) {
    cleanupSteps();
    writeResult(resultPath, {
      ok: false,
      errorType: "geometry_error",
      error: "Script did not produce a valid THREE.Object3D / Group / Mesh (assign final model to RESULT).",
      stderr: "No THREE.Object3D found in RESULT/result/scene/group/model/mesh/part.",
      stdout: stdoutChunks.join("\n"),
      params: effectiveParams,
      paramSchema,
    });
    process.exit(1);
  }

  // Y-up is the DEFAULT: LLM-authored Three.js scripts use standard Y-up
  // coordinates even when they forget to declare Y_UP. An explicit
  // `const Y_UP = false;` (captured binding) still preserves Z-up unchanged.
  const yUp = capturedBindings.Y_UP !== undefined
    ? Boolean(capturedBindings.Y_UP)
    : (sandbox.Y_UP !== undefined ? Boolean(sandbox.Y_UP) : true);
  const finalSolid = solidifyObject3D(THREE, wasm, candidate, yUp);
  if (!finalSolid.ok) {
    cleanupSteps();
    writeResult(resultPath, {
      ok: false,
      errorType: "geometry_error",
      error: finalSolid.error,
      stderr: finalSolid.error,
      stdout: stdoutChunks.join("\n"),
      params: effectiveParams,
      paramSchema,
    });
    process.exit(1);
  }

  // Compute global print-bed alignment offset: center XY on origin, Z_min == 0.
  let minX = Infinity, minY = Infinity, minZ = Infinity;
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity;
  if (finalSolid.manifold) {
    const bb = finalSolid.manifold.boundingBox();
    minX = Math.min(minX, bb.min[0]);
    minY = Math.min(minY, bb.min[1]);
    minZ = Math.min(minZ, bb.min[2]);
    maxX = Math.max(maxX, bb.max[0]);
    maxY = Math.max(maxY, bb.max[1]);
    maxZ = Math.max(maxZ, bb.max[2]);
  }
  if (finalSolid.rawFallbacks.length > 0) {
    const fbb = computeRawFallbackBounds(finalSolid.rawFallbacks, yUp);
    minX = Math.min(minX, fbb.min[0]);
    minY = Math.min(minY, fbb.min[1]);
    minZ = Math.min(minZ, fbb.min[2]);
    maxX = Math.max(maxX, fbb.max[0]);
    maxY = Math.max(maxY, fbb.max[1]);
    maxZ = Math.max(maxZ, fbb.max[2]);
  }

  // A registered accessory shares its target's local origin, including negative Z.
  const dx = args.partLocal ? 0 : -0.5 * (minX + maxX);
  const dy = args.partLocal ? 0 : -0.5 * (minY + maxY);
  const dz = args.partLocal ? 0 : -minZ;

  let alignedManifold = null;
  if (finalSolid.manifold) {
    alignedManifold = finalSolid.manifold.translate([dx, dy, dz]);
    finalSolid.manifold.delete();
    finalSolid.manifold = null;
  }
  const alignedFallbacks =
    finalSolid.rawFallbacks.length > 0
      ? transformRawFallbacks(finalSolid.rawFallbacks, yUp, dx, dy, dz)
      : null;

  const vertSources = [];
  let manifoldMesh = null;
  if (alignedManifold) {
    manifoldMesh = alignedManifold.getMesh();
    vertSources.push({
      vertProperties: manifoldMesh.vertProperties,
      numProp: manifoldMesh.numProp,
      triVerts: manifoldMesh.triVerts,
    });
  }
  if (alignedFallbacks) {
    vertSources.push({
      vertProperties: new Float32Array(alignedFallbacks.verts),
      numProp: 3,
      triVerts: new Uint32Array(alignedFallbacks.tris),
    });
  }

  const stem = sanitizeFilenameStem(args.name);
  const stlPath = path.join(outDir, `${stem}.stl`);
  const writtenTris = writeBinaryStlFromBuffers(stlPath, vertSources);
  if (writtenTris <= 0 || !fs.existsSync(stlPath)) {
    if (alignedManifold) alignedManifold.delete();
    cleanupSteps();
    writeResult(resultPath, {
      ok: false,
      errorType: "geometry_error",
      error: "Exported STL has 0 triangles.",
      stderr: "STL export produced 0 triangles.",
      stdout: stdoutChunks.join("\n"),
      params: effectiveParams,
      paramSchema,
    });
    process.exit(1);
  }

  // Inspect the exact written binary STL on disk.
  const { triCount, openEdges, nonManifoldEdges } = inspectBinaryStl(stlPath);
  const meshWatertight = triCount > 0 && openEdges === 0 && nonManifoldEdges === 0;
  const watertight = meshWatertight;

  let bboxMin, bboxMax, volumeMm3, areaMm2, solidCount, shellCount;
  if (alignedManifold && !alignedFallbacks) {
    const bb = alignedManifold.boundingBox();
    bboxMin = [bb.min[0], bb.min[1], bb.min[2]];
    bboxMax = [bb.max[0], bb.max[1], bb.max[2]];
    volumeMm3 = alignedManifold.volume();
    areaMm2 = alignedManifold.surfaceArea();
    const parts = alignedManifold.decompose();
    solidCount = parts.length;
    shellCount = parts.length;
    for (const p of parts) p.delete();
  } else {
    const st = computeStatsFromBuffers(vertSources);
    bboxMin = st.bboxMin;
    bboxMax = st.bboxMax;
    volumeMm3 = st.volumeMm3;
    areaMm2 = st.areaMm2;
    solidCount = alignedManifold ? 1 : 0;
    shellCount = solidCount;
  }

  const sizeMm = {
    x: bboxMax[0] - bboxMin[0],
    y: bboxMax[1] - bboxMin[1],
    z: bboxMax[2] - bboxMin[2],
  };

  if (alignedManifold) {
    alignedManifold.delete();
    alignedManifold = null;
  }

  // Write STEP() timeline snapshots in the exact same world alignment.
  // If a script transforms or scales the root RESULT group after calling
  // STEP(..., group), apply the post-STEP root transform delta so every
  // timeline stage stays dimensionally consistent with the final model.
  candidate.updateWorldMatrix(true, false);
  const finalCandidateMatrix = candidate.matrixWorld.clone();
  const isIdentityMatrix = (mat) => {
    const e = mat.elements;
    const id = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
    for (let k = 0; k < 16; k++) {
      if (Math.abs(e[k] - id[k]) > 1e-6) return false;
    }
    return true;
  };
  const stepsDir = path.join(outDir, "steps");
  const buildSteps = [];
  for (let idx = 0; idx < capturedSteps.length; idx++) {
    const st = capturedSteps[idx];
    let postDelta = null;
    if (st.obj3d === candidate && st.capturedMatrix &&
        Math.abs(st.capturedMatrix.determinant()) > 1e-12) {
      const delta = finalCandidateMatrix.clone().multiply(st.capturedMatrix.clone().invert());
      if (!isIdentityMatrix(delta) && Math.abs(delta.determinant()) > 1e-12) {
        postDelta = delta;
      }
    }
    let stepManifold = st.manifold;
    if (stepManifold && postDelta) {
      const xf = stepManifold.transform(postDelta.elements);
      stepManifold.delete();
      stepManifold = xf;
    }
    if (stepManifold && yUp) {
      const r = stepManifold.rotate([90, 0, 0]);
      stepManifold.delete();
      stepManifold = r;
    }
    let alignedStep = null;
    if (stepManifold) {
      alignedStep = stepManifold.translate([dx, dy, dz]);
      stepManifold.delete();
      st.manifold = null;
    }
    const stepSources = [];
    if (alignedStep) {
      const sm = alignedStep.getMesh();
      stepSources.push({
        vertProperties: sm.vertProperties,
        numProp: sm.numProp,
        triVerts: sm.triVerts,
      });
    }
    if (st.rawFallbacks && st.rawFallbacks.length > 0) {
      const fb = transformRawFallbacks(st.rawFallbacks, yUp, dx, dy, dz, postDelta);
      stepSources.push({
        vertProperties: new Float32Array(fb.verts),
        numProp: 3,
        triVerts: new Uint32Array(fb.tris),
      });
    }
    const stepStlPath = path.join(stepsDir, `step_${String(idx + 1).padStart(2, "0")}.stl`);
    const stepTris = writeBinaryStlFromBuffers(stepStlPath, stepSources);
    const stepVolCm3 = alignedStep
      ? Number((alignedStep.volume() / 1000.0).toFixed(4))
      : Number((computeStatsFromBuffers(stepSources).volumeMm3 / 1000.0).toFixed(4));
    if (alignedStep) alignedStep.delete();

    if (stepTris > 0 && fs.existsSync(stepStlPath)) {
      buildSteps.push({
        index: buildSteps.length,
        title: st.title,
        stlPath: stepStlPath,
        triangleCount: stepTris,
        volumeCm3: stepVolCm3,
        elapsedMs: st.elapsedMs,
      });
    }
  }

  const totalElapsedMs = Number((process.hrtime.bigint() - execStartNs) / 1000000n);
  const finalVolCm3 = Number((volumeMm3 / 1000.0).toFixed(4));
  if (buildSteps.length > 0) {
    const last = buildSteps[buildSteps.length - 1];
    if (last.triangleCount === triCount && Math.abs(last.volumeCm3 - finalVolCm3) < 0.01) {
      last.stlPath = stlPath;
      last.elapsedMs = totalElapsedMs;
    } else if (buildSteps.length < 12) {
      buildSteps.push({
        index: buildSteps.length,
        title: "最终模型",
        stlPath,
        triangleCount: triCount,
        volumeCm3: finalVolCm3,
        elapsedMs: totalElapsedMs,
      });
    } else {
      last.stlPath = stlPath;
      last.triangleCount = triCount;
      last.volumeCm3 = finalVolCm3;
      last.elapsedMs = totalElapsedMs;
    }
  } else {
    buildSteps.push({
      index: 0,
      title: "完整模型",
      stlPath,
      triangleCount: triCount,
      volumeCm3: finalVolCm3,
      elapsedMs: totalElapsedMs,
    });
  }

  const runtimeParams = capturedBindings.PARAMS && typeof capturedBindings.PARAMS === "object"
    ? capturedBindings.PARAMS
    : sandbox.PARAMS;
  if (runtimeParams && typeof runtimeParams === "object") {
    for (const k of Object.keys(effectiveParams)) {
      if (k in runtimeParams) {
        effectiveParams[k] = runtimeParams[k];
        for (const entry of paramSchema) {
          if (entry.name === k) entry.value = runtimeParams[k];
        }
      }
    }
  }

  writeResult(resultPath, {
    ok: true,
    name: args.name || stem,
    partLocal: args.partLocal,
    engineVersion: `three@${threeVersion} + manifold-3d@${manifoldVersion}`,
    stepPath: "",
    stlPath,
    params: effectiveParams,
    paramSchema,
    buildSteps,
    geometry: {
      bboxMinMm: bboxMin,
      bboxMaxMm: bboxMax,
      sizeMm,
      volumeMm3,
      volumeCm3: volumeMm3 / 1000.0,
      surfaceAreaMm2: areaMm2,
      solidCount,
      shellCount,
      triangleCount: triCount,
      openEdges,
      nonManifoldEdges,
      brepValid: false,
      brepManifold: false,
      meshWatertight,
      watertight,
    },
    stdout: stdoutChunks.join("\n"),
  });
  process.exit(0);
}

main().catch((err) => {
  process.stderr.write(String(err && err.stack ? err.stack : err) + "\n");
  process.exit(1);
});

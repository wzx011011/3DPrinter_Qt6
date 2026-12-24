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

function getFirstMaterial(obj3d) {
  if (!obj3d) return null;
  if (obj3d.isMaterial) return obj3d;
  if (obj3d.isMesh && obj3d.material) {
    return Array.isArray(obj3d.material) ? obj3d.material[0] : obj3d.material;
  }
  let found = null;
  if (typeof obj3d.traverse === "function") {
    obj3d.traverse((node) => {
      if (found) return;
      if (node.isMesh && node.material) {
        found = Array.isArray(node.material) ? node.material[0] : node.material;
      }
    });
  }
  return found;
}

function cloneMaterialOrDefault(THREE, source, fallbackColor) {
  const mat = getFirstMaterial(source);
  if (mat && typeof mat.clone === "function") {
    return mat.clone();
  }
  return new THREE.MeshStandardMaterial({
    color: fallbackColor !== undefined ? fallbackColor : 0xffffff,
  });
}

function manifoldToThreeMesh(THREE, manifold, materialSource, name) {
  const m = manifold.getMesh();
  const numProp = m.numProp || 3;
  const numVert = Math.floor(m.vertProperties.length / numProp);
  const positions = new Float32Array(numVert * 3);
  for (let i = 0; i < numVert; i++) {
    positions[i * 3] = m.vertProperties[i * numProp];
    positions[i * 3 + 1] = m.vertProperties[i * numProp + 1];
    positions[i * 3 + 2] = m.vertProperties[i * numProp + 2];
  }
  const indices = new Uint32Array(m.triVerts);
  const geom = new THREE.BufferGeometry();
  geom.setAttribute("position", new THREE.BufferAttribute(positions, 3));
  geom.setIndex(new THREE.BufferAttribute(indices, 1));
  geom.computeVertexNormals();

  const mat = cloneMaterialOrDefault(THREE, materialSource);
  const mesh = new THREE.Mesh(geom, mat);
  if (name) {
    mesh.name = String(name);
  } else if (materialSource && typeof materialSource.name === "string" && materialSource.name) {
    mesh.name = materialSource.name;
  }
  return mesh;
}

function object3DToManifold(THREE, wasm, obj3d) {
  if (!obj3d || !(obj3d instanceof THREE.Object3D)) {
    throw new Error("Expected a THREE.Object3D / Mesh / Group");
  }
  const meshes = collectMeshes(THREE, obj3d);
  if (meshes.length === 0) {
    throw new Error("Object3D contains no visible Mesh with position geometry");
  }
  const manifolds = [];
  try {
    for (const mesh of meshes) {
      const conv = convertMeshToManifoldOrFallback(THREE, wasm, mesh);
      if (conv && conv.manifold) {
        manifolds.push(conv.manifold);
      }
    }
    if (manifolds.length === 0) {
      throw new Error("Object3D could not be converted to a valid watertight Manifold");
    }
    if (manifolds.length === 1) {
      return manifolds[0];
    }
    const unioned = wasm.Manifold.union(manifolds);
    for (const m of manifolds) m.delete();
    manifolds.length = 0;
    if (unioned.status() !== "NoError") {
      const st = unioned.status();
      unioned.delete();
      throw new Error(`Manifold.union failed with status: ${st}`);
    }
    return unioned;
  } catch (err) {
    for (const m of manifolds) {
      try { m.delete(); } catch {}
    }
    throw err;
  }
}

function normalizePoint3(p) {
  if (Array.isArray(p)) {
    return [Number(p[0]) || 0, Number(p[1]) || 0, Number(p[2]) || 0];
  }
  if (p && typeof p === "object") {
    return [Number(p.x) || 0, Number(p.y) || 0, Number(p.z) || 0];
  }
  return [0, 0, 0];
}

function resampleClosedLoop3D(loop, targetCount) {
  const pts = loop.map(normalizePoint3);
  const n = pts.length;
  if (n === targetCount) return pts;
  const cumLen = [0];
  let total = 0;
  for (let i = 0; i < n; i++) {
    const a = pts[i];
    const b = pts[(i + 1) % n];
    total += Math.hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]);
    cumLen.push(total);
  }
  if (total < 1e-12) {
    return Array.from({ length: targetCount }, () => [...pts[0]]);
  }
  const out = [];
  for (let k = 0; k < targetCount; k++) {
    const dist = (k / targetCount) * total;
    let seg = 0;
    while (seg < n - 1 && cumLen[seg + 1] < dist) seg++;
    const segLen = cumLen[seg + 1] - cumLen[seg];
    const t = segLen > 1e-12 ? (dist - cumLen[seg]) / segLen : 0;
    const a = pts[seg];
    const b = pts[(seg + 1) % n];
    out.push([
      a[0] + (b[0] - a[0]) * t,
      a[1] + (b[1] - a[1]) * t,
      a[2] + (b[2] - a[2]) * t,
    ]);
  }
  return out;
}

function buildFritschCarlson1D(xs, ys) {
  const n = xs.length;
  if (n === 1) return () => ys[0];
  if (n === 2) {
    const dx = xs[1] - xs[0];
    const slope = Math.abs(dx) > 1e-12 ? (ys[1] - ys[0]) / dx : 0;
    return (x) => {
      if (x <= xs[0]) return ys[0];
      if (x >= xs[1]) return ys[1];
      return ys[0] + slope * (x - xs[0]);
    };
  }

  const deltas = new Array(n - 1);
  for (let k = 0; k < n - 1; k++) {
    const h = xs[k + 1] - xs[k];
    deltas[k] = Math.abs(h) > 1e-12 ? (ys[k + 1] - ys[k]) / h : 0;
  }

  const m = new Array(n);
  m[0] = deltas[0];
  m[n - 1] = deltas[n - 2];
  for (let k = 1; k < n - 1; k++) {
    if (deltas[k - 1] * deltas[k] <= 0) {
      m[k] = 0;
    } else {
      m[k] = 0.5 * (deltas[k - 1] + deltas[k]);
    }
  }

  for (let k = 0; k < n - 1; k++) {
    const d = deltas[k];
    if (Math.abs(d) < 1e-12) {
      m[k] = 0;
      m[k + 1] = 0;
    } else {
      const a = m[k] / d;
      const b = m[k + 1] / d;
      const r2 = a * a + b * b;
      if (r2 > 9) {
        const tau = 3 / Math.sqrt(r2);
        m[k] = tau * a * d;
        m[k + 1] = tau * b * d;
      }
    }
  }

  return (x) => {
    if (x <= xs[0]) return ys[0];
    if (x >= xs[n - 1]) return ys[n - 1];
    let lo = 0;
    let hi = n - 2;
    while (lo <= hi) {
      const mid = (lo + hi) >> 1;
      if (x < xs[mid]) hi = mid - 1;
      else if (x > xs[mid + 1]) lo = mid + 1;
      else {
        lo = mid;
        break;
      }
    }
    const k = Math.min(Math.max(lo, 0), n - 2);
    const h = xs[k + 1] - xs[k];
    if (Math.abs(h) < 1e-12) return ys[k];
    const t = (x - xs[k]) / h;
    const t2 = t * t;
    const t3 = t2 * t;
    const h00 = 2 * t3 - 3 * t2 + 1;
    const h10 = t3 - 2 * t2 + t;
    const h01 = -2 * t3 + 3 * t2;
    const h11 = t3 - t2;
    return h00 * ys[k] + h10 * h * m[k] + h01 * ys[k + 1] + h11 * h * m[k + 1];
  };
}

function createCadNamespace(THREE, wasm) {
  const cad = Object.create(null);

  cad.spline = (points) => {
    if (!Array.isArray(points) || points.length === 0) {
      throw new Error("CAD.spline requires a non-empty array of [x, y] or [x, y, z] points");
    }
    const is3D = Array.isArray(points[0]) ? points[0].length >= 3 : (points[0] && points[0].z !== undefined);
    const sorted = points
      .map((p) =>
        Array.isArray(p)
          ? [Number(p[0]) || 0, Number(p[1]) || 0, is3D ? (Number(p[2]) || 0) : 0]
          : [Number(p.x) || 0, Number(p.y) || 0, is3D ? (Number(p.z) || 0) : 0]
      )
      .sort((a, b) => a[0] - b[0]);

    // Deduplicate identical x values (keep last entry at same x).
    const dedup = [];
    for (const pt of sorted) {
      if (dedup.length > 0 && Math.abs(pt[0] - dedup[dedup.length - 1][0]) < 1e-9) {
        dedup[dedup.length - 1] = pt;
      } else {
        dedup.push(pt);
      }
    }

    const xs = dedup.map((p) => p[0]);
    const ys = dedup.map((p) => p[1]);
    const evalY = buildFritschCarlson1D(xs, ys);
    if (!is3D) {
      return (x) => evalY(Number(x));
    }
    const zs = dedup.map((p) => p[2]);
    const evalZ = buildFritschCarlson1D(xs, zs);
    return (x) => {
      const nx = Number(x);
      return [evalY(nx), evalZ(nx)];
    };
  };

  cad.catmullRom = (points, samples = 48, closed = false) => {
    if (!Array.isArray(points) || points.length < 2) {
      throw new Error("CAD.catmullRom requires at least 2 points");
    }
    const vecs = points.map((p) => {
      const [x, y, z] = normalizePoint3(p);
      return new THREE.Vector3(x, y, z);
    });
    const curve = new THREE.CatmullRomCurve3(vecs, Boolean(closed), "centripetal");
    const count = Math.max(2, Math.round(Number(samples) || 48));
    if (closed) {
      const out = [];
      for (let i = 0; i < count; i++) {
        const pt = curve.getPoint(i / count);
        out.push([pt.x, pt.y, pt.z]);
      }
      return out;
    }
    return curve.getPoints(count).map((pt) => [pt.x, pt.y, pt.z]);
  };

  cad.smooth = (obj3d, opts = {}) => {
    const o = opts && typeof opts === "object" ? opts : {};
    const angle = o.angle !== undefined ? Number(o.angle) : 35;
    const refineN = o.refine !== undefined ? Math.round(Number(o.refine)) : 0;
    const tolerance = o.tolerance !== undefined ? Number(o.tolerance) : 0.25;

    let baseM = null;
    let withNormals = null;
    let smoothed = null;
    let refined = null;
    try {
      baseM = object3DToManifold(THREE, wasm, obj3d);
      withNormals = baseM.calculateNormals(angle);
      smoothed = withNormals.smoothByNormals();
      refined = refineN > 1 ? smoothed.refine(refineN) : smoothed.refineToTolerance(Math.max(1e-3, tolerance));
      return manifoldToThreeMesh(THREE, refined, obj3d, o.name || (obj3d && obj3d.name));
    } finally {
      if (refined) try { refined.delete(); } catch {}
      if (smoothed) try { smoothed.delete(); } catch {}
      if (withNormals) try { withNormals.delete(); } catch {}
      if (baseM) try { baseM.delete(); } catch {}
    }
  };

  cad.loft = (sections, opts = {}) => {
    if (!Array.isArray(sections) || sections.length < 2) {
      throw new Error("CAD.loft requires at least 2 cross-section point loops");
    }
    const o = opts && typeof opts === "object" ? opts : {};
    const closed = Boolean(o.closed);
    let maxN = 0;
    for (const sec of sections) {
      if (!Array.isArray(sec) || sec.length < 3) {
        throw new Error("Each section in CAD.loft must contain at least 3 points");
      }
      if (sec.length > maxN) maxN = sec.length;
    }
    const loops = sections.map((sec) => resampleClosedLoop3D(sec, maxN));
    const M = loops.length;
    const N = maxN;

    const verts = [];
    for (let s = 0; s < M; s++) {
      for (let i = 0; i < N; i++) {
        const p = loops[s][i];
        verts.push(p[0], p[1], p[2]);
      }
    }

    const tris = [];
    const ringPairs = closed ? M : M - 1;
    for (let s = 0; s < ringPairs; s++) {
      const sNext = (s + 1) % M;
      const baseA = s * N;
      const baseB = sNext * N;
      for (let i = 0; i < N; i++) {
        const iNext = (i + 1) % N;
        const a0 = baseA + i;
        const a1 = baseA + iNext;
        const b0 = baseB + i;
        const b1 = baseB + iNext;
        tris.push(a0, a1, b1);
        tris.push(a0, b1, b0);
      }
    }

    if (!closed) {
      // Cap start section (s = 0)
      let cx0 = 0, cy0 = 0, cz0 = 0;
      for (let i = 0; i < N; i++) {
        cx0 += loops[0][i][0];
        cy0 += loops[0][i][1];
        cz0 += loops[0][i][2];
      }
      const startCenter = verts.length / 3;
      verts.push(cx0 / N, cy0 / N, cz0 / N);
      for (let i = 0; i < N; i++) {
        const iNext = (i + 1) % N;
        tris.push(startCenter, iNext, i);
      }

      // Cap end section (s = M - 1)
      let cx1 = 0, cy1 = 0, cz1 = 0;
      const lastBase = (M - 1) * N;
      for (let i = 0; i < N; i++) {
        cx1 += loops[M - 1][i][0];
        cy1 += loops[M - 1][i][1];
        cz1 += loops[M - 1][i][2];
      }
      const endCenter = verts.length / 3;
      verts.push(cx1 / N, cy1 / N, cz1 / N);
      for (let i = 0; i < N; i++) {
        const iNext = (i + 1) % N;
        tris.push(endCenter, lastBase + i, lastBase + iNext);
      }
    }

    // Ensure outward winding via signed volume.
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

    const geom = new THREE.BufferGeometry();
    geom.setAttribute("position", new THREE.BufferAttribute(new Float32Array(verts), 3));
    geom.setIndex(new THREE.BufferAttribute(new Uint32Array(tris), 1));
    geom.computeVertexNormals();

    const mat =
      o.material && o.material.isMaterial
        ? o.material
        : new THREE.MeshStandardMaterial({ color: o.color !== undefined ? o.color : 0xffffff });
    const mesh = new THREE.Mesh(geom, mat);
    if (o.name) mesh.name = String(o.name);

    const wantsSmooth = (o.smoothAngle !== undefined && Number(o.smoothAngle) > 0) ||
                        (o.refine !== undefined && Number(o.refine) > 0);
    if (wantsSmooth) {
      return cad.smooth(mesh, {
        angle: o.smoothAngle !== undefined ? Number(o.smoothAngle) : 35,
        refine: o.refine !== undefined ? Number(o.refine) : 0,
        tolerance: o.tolerance !== undefined ? Number(o.tolerance) : 0.2,
        name: o.name,
      });
    }
    return mesh;
  };

  cad.sweep = (curvePoints, profileFn, opts = {}) => {
    if (!Array.isArray(curvePoints) || curvePoints.length < 2) {
      throw new Error("CAD.sweep requires at least 2 spine points");
    }
    const o = opts && typeof opts === "object" ? opts : {};
    const closed = Boolean(o.closed);
    const spine = curvePoints.map((p) => {
      const [x, y, z] = normalizePoint3(p);
      return new THREE.Vector3(x, y, z);
    });
    const M = spine.length;

    // Compute unit tangents along the spine.
    const tangents = new Array(M);
    for (let i = 0; i < M; i++) {
      let prev, next;
      if (closed) {
        prev = spine[(i - 1 + M) % M];
        next = spine[(i + 1) % M];
      } else {
        prev = i === 0 ? spine[0] : spine[i - 1];
        next = i === M - 1 ? spine[M - 1] : spine[i + 1];
      }
      const t = next.clone().sub(prev);
      if (t.lengthSq() < 1e-12) {
        t.set(0, 0, 1);
      } else {
        t.normalize();
      }
      tangents[i] = t;
    }

    // Parallel-transport (rotation-minimizing) frames.
    const normals = new Array(M);
    const binormals = new Array(M);
    const refAxis = Math.abs(tangents[0].y) < 0.9 ? new THREE.Vector3(0, 1, 0) : new THREE.Vector3(1, 0, 0);
    const n0 = refAxis.clone().addScaledVector(tangents[0], -refAxis.dot(tangents[0])).normalize();
    normals[0] = n0;
    binormals[0] = new THREE.Vector3().crossVectors(tangents[0], n0).normalize();

    const q = new THREE.Quaternion();
    for (let i = 1; i < M; i++) {
      q.setFromUnitVectors(tangents[i - 1], tangents[i]);
      const ni = normals[i - 1].clone().applyQuaternion(q);
      ni.addScaledVector(tangents[i], -ni.dot(tangents[i]));
      if (ni.lengthSq() < 1e-12) {
        ni.copy(normals[i - 1]);
      } else {
        ni.normalize();
      }
      normals[i] = ni;
      binormals[i] = new THREE.Vector3().crossVectors(tangents[i], ni).normalize();
    }

    // If closed spine, distribute any closure twist smoothly across all frames.
    if (closed && M >= 3) {
      q.setFromUnitVectors(tangents[M - 1], tangents[0]);
      const nBack = normals[M - 1].clone().applyQuaternion(q);
      nBack.addScaledVector(tangents[0], -nBack.dot(tangents[0])).normalize();
      const cosA = Math.max(-1, Math.min(1, nBack.dot(normals[0])));
      const sinA = binormals[0].dot(nBack);
      const twist = Math.atan2(sinA, cosA);
      if (Math.abs(twist) > 1e-6) {
        for (let i = 1; i < M; i++) {
          const angle = -twist * (i / M);
          q.setFromAxisAngle(tangents[i], angle);
          normals[i].applyQuaternion(q).normalize();
          binormals[i].crossVectors(tangents[i], normals[i]).normalize();
        }
      }
    }

    const sections = [];
    for (let i = 0; i < M; i++) {
      const tParam = closed ? i / M : i / (M - 1);
      const prof = typeof profileFn === "function" ? profileFn(tParam, i) : profileFn;
      if (!Array.isArray(prof) || prof.length < 3) {
        throw new Error("CAD.sweep profileFn must return an array of at least 3 [u, v] points");
      }
      const p = spine[i];
      const nVec = normals[i];
      const bVec = binormals[i];
      const ring = prof.map((uv) => {
        const u = Array.isArray(uv) ? Number(uv[0]) || 0 : Number(uv.x) || 0;
        const v = Array.isArray(uv) ? Number(uv[1]) || 0 : Number(uv.y) || 0;
        return [
          p.x + u * nVec.x + v * bVec.x,
          p.y + u * nVec.y + v * bVec.y,
          p.z + u * nVec.z + v * bVec.z,
        ];
      });
      sections.push(ring);
    }

    return cad.loft(sections, o);
  };

  const flattenObjects = (items) => {
    const out = [];
    const walk = (arr) => {
      for (const item of arr) {
        if (Array.isArray(item)) walk(item);
        else if (item !== undefined && item !== null) out.push(item);
      }
    };
    walk(items);
    return out;
  };

  cad.subtract = (base, ...cutters) => {
    const cutterObjs = flattenObjects(cutters).filter((x) => x instanceof THREE.Object3D);
    if (cutterObjs.length === 0) {
      let baseM = null;
      try {
        baseM = object3DToManifold(THREE, wasm, base);
        return manifoldToThreeMesh(THREE, baseM, base);
      } finally {
        if (baseM) try { baseM.delete(); } catch {}
      }
    }
    let baseM = null;
    const cutterMs = [];
    let cutterUnion = null;
    let diff = null;
    try {
      baseM = object3DToManifold(THREE, wasm, base);
      for (const c of cutterObjs) {
        cutterMs.push(object3DToManifold(THREE, wasm, c));
      }
      cutterUnion = cutterMs.length === 1 ? cutterMs[0] : wasm.Manifold.union(cutterMs);
      diff = baseM.subtract(cutterUnion);
      if (diff.isEmpty()) {
        const empty = new THREE.Group();
        if (base && base.name) empty.name = base.name;
        return empty;
      }
      return manifoldToThreeMesh(THREE, diff, base);
    } finally {
      if (diff) try { diff.delete(); } catch {}
      if (cutterUnion && cutterMs.length > 1) try { cutterUnion.delete(); } catch {}
      for (const m of cutterMs) try { m.delete(); } catch {}
      if (baseM) try { baseM.delete(); } catch {}
    }
  };

  cad.intersect = (...objs) => {
    const list = flattenObjects(objs).filter((x) => x instanceof THREE.Object3D);
    if (list.length === 0) {
      throw new Error("CAD.intersect requires at least 1 Object3D");
    }
    const ms = [];
    let inter = null;
    try {
      for (const o of list) ms.push(object3DToManifold(THREE, wasm, o));
      inter = ms.length === 1 ? ms[0] : wasm.Manifold.intersection(ms);
      if (inter.isEmpty()) {
        const empty = new THREE.Group();
        if (list[0] && list[0].name) empty.name = list[0].name;
        return empty;
      }
      return manifoldToThreeMesh(THREE, inter, list[0]);
    } finally {
      if (inter && ms.length > 1) try { inter.delete(); } catch {}
      for (const m of ms) try { m.delete(); } catch {}
    }
  };

  cad.union = (...objs) => {
    const list = flattenObjects(objs).filter((x) => x instanceof THREE.Object3D);
    if (list.length === 0) {
      throw new Error("CAD.union requires at least 1 Object3D");
    }
    const ms = [];
    let uni = null;
    try {
      for (const o of list) ms.push(object3DToManifold(THREE, wasm, o));
      uni = ms.length === 1 ? ms[0] : wasm.Manifold.union(ms);
      return manifoldToThreeMesh(THREE, uni, list[0]);
    } finally {
      if (uni && ms.length > 1) try { uni.delete(); } catch {}
      for (const m of ms) try { m.delete(); } catch {}
    }
  };

  cad.hull = (...objs) => {
    const list = flattenObjects(objs);
    if (list.length === 0) {
      throw new Error("CAD.hull requires at least 1 Object3D or point array");
    }
    const ms = [];
    const hullInputs = [];
    let firstObj = null;
    let hulled = null;
    try {
      for (const item of list) {
        if (item instanceof THREE.Object3D) {
          if (!firstObj) firstObj = item;
          const m = object3DToManifold(THREE, wasm, item);
          ms.push(m);
          hullInputs.push(m);
        } else if (Array.isArray(item) && item.length >= 3 && typeof item[0] === "number") {
          hullInputs.push([Number(item[0]), Number(item[1]), Number(item[2])]);
        }
      }
      if (hullInputs.length === 0) {
        throw new Error("CAD.hull received no valid Object3D or 3D points");
      }
      hulled = wasm.Manifold.hull(hullInputs);
      return manifoldToThreeMesh(THREE, hulled, firstObj);
    } finally {
      if (hulled) try { hulled.delete(); } catch {}
      for (const m of ms) try { m.delete(); } catch {}
    }
  };

  cad.mirrorX = (obj3d) => {
    if (!obj3d || !(obj3d instanceof THREE.Object3D)) {
      throw new Error("CAD.mirrorX requires a THREE.Object3D");
    }
    const meshes = collectMeshes(THREE, obj3d);
    const buildMirroredMesh = (srcMesh) => {
      const srcGeom = srcMesh.geometry;
      const srcPos = srcGeom.attributes.position;
      const srcIdx = srcGeom.index;
      const matW = srcMesh.matrixWorld;
      const flipByDet = matW.determinant() < 0;
      const v = new THREE.Vector3();

      const positions = new Float32Array(srcPos.count * 3);
      for (let i = 0; i < srcPos.count; i++) {
        v.fromBufferAttribute(srcPos, i).applyMatrix4(matW);
        positions[i * 3] = -v.x;
        positions[i * 3 + 1] = v.y;
        positions[i * 3 + 2] = v.z;
      }

      const triCount = srcIdx ? Math.floor(srcIdx.count / 3) : Math.floor(srcPos.count / 3);
      const indices = new Uint32Array(triCount * 3);
      // Mirroring across X=0 reverses orientation, so flip winding unless determinant was already negative.
      const shouldFlip = !flipByDet;
      for (let t = 0; t < triCount; t++) {
        const a = srcIdx ? srcIdx.getX(t * 3) : t * 3;
        const b = srcIdx ? srcIdx.getX(t * 3 + 1) : t * 3 + 1;
        const c = srcIdx ? srcIdx.getX(t * 3 + 2) : t * 3 + 2;
        if (shouldFlip) {
          indices[t * 3] = a;
          indices[t * 3 + 1] = c;
          indices[t * 3 + 2] = b;
        } else {
          indices[t * 3] = a;
          indices[t * 3 + 1] = b;
          indices[t * 3 + 2] = c;
        }
      }

      const geom = new THREE.BufferGeometry();
      geom.setAttribute("position", new THREE.BufferAttribute(positions, 3));
      geom.setIndex(new THREE.BufferAttribute(indices, 1));
      geom.computeVertexNormals();

      const mesh = new THREE.Mesh(geom, cloneMaterialOrDefault(THREE, srcMesh));
      mesh.name = srcMesh.name || "";
      return mesh;
    };

    if (obj3d.isMesh && meshes.length === 1) {
      return buildMirroredMesh(meshes[0]);
    }
    const grp = new THREE.Group();
    grp.name = obj3d.name || "";
    for (const m of meshes) {
      grp.add(buildMirroredMesh(m));
    }
    return grp;
  };

  cad.warp = (obj3d, warpFn) => {
    if (typeof warpFn !== "function") {
      throw new Error("CAD.warp requires a warpFn(v) function");
    }
    let baseM = null;
    let warped = null;
    try {
      baseM = object3DToManifold(THREE, wasm, obj3d);
      warped = baseM.warp((v) => {
        const ret = warpFn(v);
        if (Array.isArray(ret) && ret.length >= 3) {
          v[0] = Number(ret[0]);
          v[1] = Number(ret[1]);
          v[2] = Number(ret[2]);
        }
      });
      return manifoldToThreeMesh(THREE, warped, obj3d);
    } finally {
      if (warped) try { warped.delete(); } catch {}
      if (baseM) try { baseM.delete(); } catch {}
    }
  };

  cad.part = (obj3d, name, hexColor) => {
    if (!obj3d || !(obj3d instanceof THREE.Object3D)) {
      throw new Error("CAD.part requires a THREE.Object3D");
    }
    if (name !== undefined && name !== null && String(name).trim()) {
      obj3d.name = String(name).trim();
    }
    if (hexColor !== undefined && hexColor !== null) {
      const mat = new THREE.MeshStandardMaterial({ color: hexColor });
      obj3d.traverse((node) => {
        if (node.isMesh) {
          node.material = mat;
        }
      });
    }
    return obj3d;
  };

  return Object.freeze(cad);
}

function getMeshHexColor(mesh) {
  const mat = Array.isArray(mesh.material) ? mesh.material[0] : mesh.material;
  if (mat && mat.color && typeof mat.color.getHexString === "function") {
    return "#" + mat.color.getHexString().toUpperCase();
  }
  return "#FFFFFF";
}

function hexToRgb(hex) {
  const clean = hex.replace(/^#/, "");
  const num = parseInt(clean, 16);
  return [(num >> 16) & 255, (num >> 8) & 255, num & 255];
}

function rgbToHex(r, g, b) {
  const clamp = (v) => Math.max(0, Math.min(255, Math.round(v)));
  return (
    "#" +
    clamp(r).toString(16).padStart(2, "0") +
    clamp(g).toString(16).padStart(2, "0") +
    clamp(b).toString(16).padStart(2, "0")
  ).toUpperCase();
}

function rgbSaturation(r, g, b) {
  const rn = r / 255;
  const gn = g / 255;
  const bn = b / 255;
  const mx = Math.max(rn, gn, bn);
  const mn = Math.min(rn, gn, bn);
  return mx > 1e-6 ? (mx - mn) / mx : 0;
}

function getMeshReadableName(mesh, rootObj) {
  let curr = mesh;
  while (curr && curr !== rootObj) {
    if (typeof curr.name === "string" && curr.name.trim()) {
      return curr.name.trim();
    }
    curr = curr.parent;
  }
  return "";
}

function clusterColorGroups(rawGroups, maxColorParts = 8, mergeDist = 22) {
  // rawGroups: [{ hex, rgb, sat, volume, names: Set<string>, manifolds: Manifold[], rawFallbacks: [] }]
  const clusters = rawGroups.map((g) => ({
    members: [g],
    rgb: [...g.rgb],
    sat: g.sat,
    volume: g.volume,
  }));

  const recomputeCluster = (c) => {
    let totalVol = 0;
    let wr = 0, wg = 0, wb = 0;
    let maxSat = 0;
    for (const m of c.members) {
      const w = Math.max(m.volume, 1e-3);
      totalVol += m.volume;
      wr += m.rgb[0] * w;
      wg += m.rgb[1] * w;
      wb += m.rgb[2] * w;
      if (m.sat > maxSat) maxSat = m.sat;
    }
    const wSum = c.members.reduce((acc, m) => acc + Math.max(m.volume, 1e-3), 0);
    c.volume = totalVol;
    c.rgb = [wr / wSum, wg / wSum, wb / wSum];
    c.sat = maxSat;
  };

  const clusterDist = (a, b) => {
    const d = Math.hypot(a.rgb[0] - b.rgb[0], a.rgb[1] - b.rgb[1], a.rgb[2] - b.rgb[2]);
    // Keep vivid accents separate from dark/neutral shades unless forced by cap.
    const aVivid = a.sat >= 0.35;
    const bVivid = b.sat >= 0.35;
    const aNeutral = a.sat < 0.15;
    const bNeutral = b.sat < 0.15;
    const penalty = (aVivid && bNeutral) || (bVivid && aNeutral) ? 45 : 0;
    return { raw: d, eff: d + penalty };
  };

  // Phase 1: merge near-identical shades (< mergeDist).
  while (clusters.length > 1) {
    let bestI = -1, bestJ = -1, bestEff = Infinity;
    for (let i = 0; i < clusters.length; i++) {
      for (let j = i + 1; j < clusters.length; j++) {
        const { raw, eff } = clusterDist(clusters[i], clusters[j]);
        if (raw < mergeDist && eff < mergeDist && eff < bestEff) {
          bestEff = eff;
          bestI = i;
          bestJ = j;
        }
      }
    }
    if (bestI < 0) break;
    clusters[bestI].members.push(...clusters[bestJ].members);
    recomputeCluster(clusters[bestI]);
    clusters.splice(bestJ, 1);
  }

  // Phase 2: enforce maxColorParts cap.
  while (clusters.length > maxColorParts) {
    let bestI = 0, bestJ = 1, bestEff = Infinity;
    for (let i = 0; i < clusters.length; i++) {
      for (let j = i + 1; j < clusters.length; j++) {
        const { eff } = clusterDist(clusters[i], clusters[j]);
        if (eff < bestEff) {
          bestEff = eff;
          bestI = i;
          bestJ = j;
        }
      }
    }
    clusters[bestI].members.push(...clusters[bestJ].members);
    recomputeCluster(clusters[bestI]);
    clusters.splice(bestJ, 1);
  }

  return clusters.map((c, idx) => {
    // Representative color: highest-saturation member for vivid accents, else volume-weighted hex.
    let repHex;
    const vividMembers = c.members.filter((m) => m.sat >= 0.45);
    if (vividMembers.length > 0) {
      vividMembers.sort((a, b) => (b.sat - a.sat) || (b.volume - a.volume));
      repHex = vividMembers[0].hex;
    } else if (c.members.length === 1) {
      repHex = c.members[0].hex;
    } else {
      repHex = rgbToHex(c.rgb[0], c.rgb[1], c.rgb[2]);
    }

    const nameCounts = new Map();
    for (const m of c.members) {
      for (const nm of m.names) {
        if (nm) nameCounts.set(nm, (nameCounts.get(nm) || 0) + 1);
      }
    }
    let name = `Color ${idx + 1}`;
    if (nameCounts.size > 0) {
      const sortedNames = [...nameCounts.entries()]
        .sort((a, b) => (b[1] - a[1]) || (a[0].length - b[0].length));
      name = sortedNames.slice(0, 2).map((x) => x[0]).join(" / ");
    }

    const manifolds = [];
    const rawFallbacks = [];
    for (const m of c.members) {
      manifolds.push(...m.manifolds);
      rawFallbacks.push(...m.rawFallbacks);
    }
    return {
      color: repHex,
      name,
      manifolds,
      rawFallbacks,
    };
  });
}

function buildSolidAndColorParts(THREE, wasm, rootObj, yUp) {
  const meshes = collectMeshes(THREE, rootObj);
  if (meshes.length === 0) {
    return { ok: false, error: "Object3D contains no visible Mesh with position geometry." };
  }

  const rawByHex = new Map();
  const allManifolds = [];
  const allRawFallbacks = [];

  for (const mesh of meshes) {
    const conv = convertMeshToManifoldOrFallback(THREE, wasm, mesh);
    if (!conv) continue;
    const hex = getMeshHexColor(mesh);
    let grp = rawByHex.get(hex);
    if (!grp) {
      const rgb = hexToRgb(hex);
      grp = {
        hex,
        rgb,
        sat: rgbSaturation(rgb[0], rgb[1], rgb[2]),
        volume: 0,
        names: new Set(),
        manifolds: [],
        rawFallbacks: [],
      };
      rawByHex.set(hex, grp);
    }
    const nm = getMeshReadableName(mesh, rootObj);
    if (nm) grp.names.add(nm);
    if (conv.manifold) {
      grp.manifolds.push(conv.manifold);
      grp.volume += Math.max(0, conv.manifold.volume());
      allManifolds.push(conv.manifold);
    } else if (conv.raw) {
      grp.rawFallbacks.push(conv.raw);
      allRawFallbacks.push(conv.raw);
    }
  }

  if (allManifolds.length === 0 && allRawFallbacks.length === 0) {
    return { ok: false, error: "All child meshes produced empty or invalid geometry." };
  }

  const distinctHexCount = rawByHex.size;
  if (distinctHexCount < 2) {
    let unioned = null;
    if (allManifolds.length === 1) {
      unioned = allManifolds[0];
    } else if (allManifolds.length > 1) {
      unioned = wasm.Manifold.union(allManifolds);
      for (const m of allManifolds) m.delete();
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
      rawFallbacks: allRawFallbacks,
      yUp,
      disjointColorClusters: [],
    };
  }

  // Multi-color path: cluster colors (max 8), union per cluster, order smallest -> largest,
  // subtract higher-priority accents from larger underlying volumes so parts are strictly disjoint.
  const clusters = clusterColorGroups([...rawByHex.values()], 8, 22);
  const unionedClusters = [];
  for (const cl of clusters) {
    let m = null;
    if (cl.manifolds.length === 1) {
      m = cl.manifolds[0];
    } else if (cl.manifolds.length > 1) {
      m = wasm.Manifold.union(cl.manifolds);
      for (const item of cl.manifolds) item.delete();
      if (m.status() !== "NoError" || m.isEmpty()) {
        m.delete();
        m = null;
      }
    }
    if (m || cl.rawFallbacks.length > 0) {
      unionedClusters.push({
        color: cl.color,
        name: cl.name,
        manifold: m,
        rawFallbacks: cl.rawFallbacks,
        volume: m ? Math.max(0, m.volume()) : 0,
      });
    }
  }

  // Smallest-volume fine accents first -> largest-volume main body last.
  unionedClusters.sort((a, b) => a.volume - b.volume);

  let acc = null;
  const disjointColorClusters = [];
  for (const cl of unionedClusters) {
    let clean = null;
    if (cl.manifold) {
      if (!acc) {
        clean = cl.manifold;
        acc = clean.translate([0, 0, 0]);
      } else {
        clean = cl.manifold.subtract(acc);
        cl.manifold.delete();
        if (clean.status() === "NoError" && !clean.isEmpty() && clean.volume() > 1e-6) {
          const nextAcc = acc.add(clean);
          acc.delete();
          acc = nextAcc;
        } else {
          clean.delete();
          clean = null;
        }
      }
      cl.manifold = null;
    }
    if (clean || cl.rawFallbacks.length > 0) {
      disjointColorClusters.push({
        color: cl.color,
        name: cl.name,
        manifold: clean,
        rawFallbacks: cl.rawFallbacks,
      });
    }
  }

  // If clustering collapsed everything into <= 1 surviving part, drop colorParts splitting.
  let finalDisjoint = disjointColorClusters;
  if (disjointColorClusters.length < 2) {
    for (const p of disjointColorClusters) {
      if (p.manifold) p.manifold.delete();
    }
    finalDisjoint = [];
  } else if (yUp) {
    for (const p of finalDisjoint) {
      if (p.manifold) {
        const rot = p.manifold.rotate([90, 0, 0]);
        p.manifold.delete();
        p.manifold = rot;
      }
    }
  }

  let unioned = acc;
  if (unioned && yUp) {
    const rotated = unioned.rotate([90, 0, 0]);
    unioned.delete();
    unioned = rotated;
  }

  return {
    ok: true,
    manifold: unioned,
    rawFallbacks: allRawFallbacks,
    yUp,
    disjointColorClusters: finalDisjoint,
  };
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

  const CAD = createCadNamespace(THREE, wasm);

  const sandbox = {
    THREE,
    CAD,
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
  const finalSolid = buildSolidAndColorParts(THREE, wasm, candidate, yUp);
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

  const cleanupColorClusters = () => {
    if (finalSolid.disjointColorClusters) {
      for (const cl of finalSolid.disjointColorClusters) {
        if (cl.manifold) {
          try { cl.manifold.delete(); } catch {}
          cl.manifold = null;
        }
      }
    }
  };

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
    cleanupColorClusters();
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

  // Export strictly disjoint per-color STL parts in the exact same coordinate frame.
  const colorParts = [];
  if (finalSolid.disjointColorClusters && finalSolid.disjointColorClusters.length >= 2) {
    const partsDir = path.join(outDir, "parts");
    for (let idx = 0; idx < finalSolid.disjointColorClusters.length; idx++) {
      const cl = finalSolid.disjointColorClusters[idx];
      let alignedPart = null;
      if (cl.manifold) {
        alignedPart = cl.manifold.translate([dx, dy, dz]);
        cl.manifold.delete();
        cl.manifold = null;
      }
      const partSources = [];
      if (alignedPart) {
        const pm = alignedPart.getMesh();
        partSources.push({
          vertProperties: pm.vertProperties,
          numProp: pm.numProp,
          triVerts: pm.triVerts,
        });
      }
      if (cl.rawFallbacks && cl.rawFallbacks.length > 0) {
        const fb = transformRawFallbacks(cl.rawFallbacks, yUp, dx, dy, dz);
        partSources.push({
          vertProperties: new Float32Array(fb.verts),
          numProp: 3,
          triVerts: new Uint32Array(fb.tris),
        });
      }
      const partStlPath = path.join(partsDir, `color_${String(colorParts.length + 1).padStart(2, "0")}.stl`);
      const partTris = writeBinaryStlFromBuffers(partStlPath, partSources);
      const partVolCm3 = alignedPart
        ? Number((alignedPart.volume() / 1000.0).toFixed(4))
        : Number((computeStatsFromBuffers(partSources).volumeMm3 / 1000.0).toFixed(4));
      if (alignedPart) alignedPart.delete();

      if (partTris > 0 && fs.existsSync(partStlPath)) {
        colorParts.push({
          index: colorParts.length,
          name: cl.name,
          color: cl.color,
          stlPath: partStlPath,
          triangleCount: partTris,
          volumeCm3: partVolCm3,
        });
      }
    }
  }
  cleanupColorClusters();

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
    colorParts,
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

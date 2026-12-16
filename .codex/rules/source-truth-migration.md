# Source-Truth Migration Rules

This repository is an OrcaSlicer-to-Qt6/QML migration project for OWzx Slicer.

## Source Truth

- Active upstream behavior source: `third_party/OrcaSlicer`.
- Qt6/QML code must match upstream user-visible behavior and workflow semantics.
- Do not invent product behavior unless it is explicitly documented as an OWzx-only decision.
- Historical CrealityPrint-era documents are evidence only. New source-truth work must cite OrcaSlicer upstream paths unless the task is explicitly about legacy compatibility cleanup.

## Scope and compatibility

- Select the assigned workflow from `docs/源码对照迁移任务追踪.md`. For new implementation work, record the scope and acceptance test before editing. Keep audit-only requests read-only. Product decisions in section 6.1 override outdated backlog descriptions within their stated scope.
- Keep OrcaSlicer semantics in slicing, paths and G-code. CrealityPrint file compatibility belongs at the input boundary. Identify each compatibility exception with `CP-DIALECT`, cite the upstream behavior and derive defaults from it. Verify native input, imported files and round trips. For new engine settings check both PrintConfig definitions and FullPrintConfig static members.
- Use the pinned source for expected behavior and report any effects of local patches separately. Keep engine changes in the reviewed patch series. Do not edit the submodule in place to bypass the patch workflow.
- Implementation may improve concurrency, data ownership and performance while preserving the observable contract. For OWzx-only capabilities cite the approved requirement and its acceptance test. Keep performance comparisons separate from parity findings.

## Screenshot And Source Dual Truth

- When a milestone is screenshot-driven, screenshots under `shotScreen/` define visual layout truth, while OrcaSlicer source defines behavior truth.
- Screenshot-visible controls are not complete until their upstream behavior, Qt target surface, status, and verification path are mapped.
- Every restored module must record the screenshot region, upstream source files, Qt/QML targets, required behavior list, remaining gaps, and verification method.
- If screenshot evidence and upstream behavior appear to disagree, stop and classify the gap before implementing product behavior.

## Optimal Solution & High-Quality Engineering (No Shortcuts)

- Always design and implement the **architecturally and engineering-wise optimal solution**; never simplify, cut corners, or settle for a degraded/workaround implementation unless the user explicitly asks for one.
- Fix structural debt at its root (monolithic classes, inverted module dependencies, heavy binary payloads crossing QML bindings, coarse catch-all signals, parallel dual sources of truth, main-thread blocking work) rather than layering patches on top of flawed abstractions.
- Treat software quality as non-negotiable: enforce strict one-way module boundaries, minimize redundant copies, handle edge/error states completely, and lock behavior with real behavioral tests rather than superficial checks.

## Completeness Over Legacy Compatibility

- Future milestones must implement the complete target behavior for their declared scope, not an MVP or partial compatibility layer unless the user explicitly asks for an MVP.
- If an existing Qt implementation is simplified, mock, legacy, or semantically wrong for the milestone target, replace or rewrite it instead of preserving the old behavior for compatibility.
- Keep old behavior only when it is still source-truth-correct, or when it is explicitly documented as a temporary fallback with a status classification, removal condition, and follow-up owner.
- Do not build parallel old/new logic paths merely to avoid changing callers. Update callers to the correct source-truth contract.
- If a page or component is materially off-design and not worth repairing, create a replacement and remove the old files, registrations, routes, tests, imports, and resource entries in the same milestone.
- Do not keep `legacy`, `old`, `unused`, `deprecated`, or disconnected UI code paths after a replacement lands.
- Tests should lock the intended complete behavior, including rejecting the old incorrect behavior when that behavior previously existed.

## Implementation Boundaries

- Preserve libslic3r slicing behavior. Do not modify slicing algorithms as part of GUI migration work unless a task explicitly authorizes it.
- Business logic, validation, persistence, and upstream behavior mapping belong in C++ services/viewmodels under `src/core/`.
- QML is for presentation, layout, state binding, and interaction wiring.
- If QML logic becomes durable business behavior, move it into C++ or document it as migration debt.

## Text Encoding And Comments

- New or modified source comments must be English and ASCII-only.
- Do not add Chinese text to comments, planning-facing source annotations, TODOs, or inline migration notes.
- User-visible Chinese belongs in `qsTr()` strings and translation files, not in comments.
- When touching a file that already contains mojibake comments, replace only the comments whose intent is clear from code or source-truth context; do not guess lost text.
- Preserve UTF-8 without BOM for all text files.

## Upstream Mapping

For each migrated workflow:

1. Identify the relevant upstream OrcaSlicer GUI or libslic3r files.
2. Identify the Qt6 target service/viewmodel/QML surface.
3. Establish the failing behavior or missing coverage, then implement a complete, independently verifiable workflow within the agreed scope.
4. Classify the implementation using the status terms below. Record evidence and remaining gaps separately using `.agents/skills/evidence.md`.
5. Verify before marking the requirement complete.

## Status Terms

- `Real`: source-truth behavior is implemented and verified.
- `Hybrid`: a real path exists, but fallback/mock behavior remains or verification is incomplete.
- `Mock`: local simulation only.
- `Blocked` requires a concrete unmet prerequisite. Follow the [project quality bar](../../AGENTS.md#engineering-quality-bar最优方案铁律) first. Resolve missing dependencies within scope, request any required human review or approval promptly, and continue independent work. Record the remaining prerequisite and the check that will verify it once available.
- `Placeholder`: visible UI or enum exists without meaningful backend behavior.

Do not mark a workflow complete merely because a UI surface, class, or enum exists.

## Required Verification

- Follow [verification by change](build-rules.md#verification-by-change). During implementation reuse or extend relevant behavioral checks. Run the host gate once per integrated delivery and verify the actual candidate for release. Keep pending integration visible in the tracker.
- Each scenario needs evidence. One check may cover several requirements when its assertions distinguish them. Avoid duplicate fixtures and checks tied to source spelling.
- When a test is built but not run, state that explicitly.
- When a workflow requires live hardware, credentials or human review, request the necessary access or review through the authorized channel. Record actual verification separately from automated regression coverage. Never put secrets in requests or logs.

## Prohibited Patterns

- Do not add new mock behavior to hide missing upstream behavior.
- Do not treat broad page coverage as workflow completion.
- Do not bypass upstream source reading for user-visible behavior.
- Do not modify unrelated dirty files while executing a focused phase.
- Do not create alternate build directories or non-canonical build scripts.

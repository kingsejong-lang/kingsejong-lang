# Phase 1 C++ Architecture & Zero-Side-Effect Design (`src/korean_ir/`)

> Date: 2026-12-02  
> Status: Audited & Finalized (Revision 2 — incorporates all Critical/Major/Minor findings from Architecture & Compiler/Contract audits)  
> Companion Verification Contract: `docs/research/PHASE1_VERIFICATION_SPEC.md` (`V1`–`V7`)

---

## 1. Non-Breaking Isolation & Zero-Side-Effect Guarantees

This design adds Controlled Procedural Korean compilation to `kingsejong-lang` **without modifying any existing language core semantics or breaking existing tests, tools, or WASM builds**.

| Existing Component | Impact | Guarantee |
|---|---|---|
| `src/lexer/`, `src/parser/`, `src/ast/` | **None (0 lines changed)** | Lowered output is canonical `.ksj` fed through existing `Lexer` → `Parser` → `Program` AST. |
| `src/semantic/`, `src/evaluator/`, `src/bytecode/` | **None (0 lines changed)** | Reuses `SemanticAnalyzer`, `Evaluator`, `bytecode::Compiler`, `bytecode::VM` identically. |
| `src/security/`, `src/linter/`, `src/formatter/`, `src/lsp/` | **None (0 lines changed)** | `workflow` subcommand applies `applySecurityOptions()` and `applyExecutionLimits()` immediately before `executeSource()`. |
| `wasm/` | **Compatible & Isolated** | `src/korean_ir/` uses only C++23 STL + existing `nlohmann::json` + `src/common/UTF8Utils.h` + `src/lexer/JosaRecognizer.h` (zero POSIX/OpenSSL/`std::regex`). Kept in `LIB_SOURCES` with clean `<fstream>`/STL-only code (`WASM_LIB_SOURCES` compiles cleanly without extra dependencies). |
| `src/main.cpp` | **Additive subcommand only** | Extracts shared `executeSource()` (called by unchanged `executeFile()`) and adds `workflow` subcommand + `printHelp()` entry; all existing CLI flags, REPL, `--debug`, `--lsp`, `fmt`, `lint` are untouched. |
| `CMakeLists.txt` | **Additive sources/tests only** | Appends `src/korean_ir/*.cpp` to `LIB_SOURCES` and adds `korean-ir-phase1` `ctest` target inside `if(Python3_Interpreter_FOUND)` using `$<TARGET_FILE:kingsejong>`. |
| `Doxyfile` (`EXTRACT_PRIVATE=YES`, `WARN_AS_ERROR=FAIL_ON_WARNINGS`) | **Compliant** | Every `@file`, class, struct, enum, enumerator, public/private member, and non-anonymous helper in both `.h` and `.cpp` (including `executeSource`/`runWorkflow` in `src/main.cpp`) is documented; internal `.cpp` helpers live inside anonymous `namespace { ... }`; angle-bracket placeholders in comments are wrapped in backticks. |
| Compiler Flags (`-Wall -Wextra -Wpedantic -Werror`, MSVC `/W4 /utf-8`) | **Compliant** | Zero `std::regex` over UTF-8; explicit `i + len <= s.size()` UTF-8 bounds guards; no signed `char` passed to `<cctype>`; explicit `<cstdint>` types and casts in `Sha256.cpp`. |

---

## 2. Binary I/O, CRLF & UTF-8 Portability Rules

1. **Binary Raw-Byte Hashing (Windows CRLF parity)**:
   - `runWorkflow()` opens `<file.md>` and `<lock>` with `std::ios::binary`.
   - `KoreanIRCompiler::compileDocument(doc)` and `verifyLock(source, entry)` compute `sha256Hex(doc)` on the **exact raw bytes** before line splitting (matching Python `Path.read_bytes()`).
   - Line splitting strips any trailing `'\r'` per line (matching Python `splitlines()`), so Windows `\r\n` never pollutes Markdown gates, endings, or verbatim ```` ```ksj ```` blocks.
2. **Pure UTF-8 Scanners (No `std::regex`)**:
   - All tokenization, particle stripping, Hangul checks, and structural ambiguity rules use explicit UTF-8 codepoint scanners reusing `common::getUTF8CharLength`, `common::decodeSingleUTF8Char`, and `lexer::JosaRecognizer`.

---

## 3. Frozen Header Contracts (`kingsejong::korean_ir`)

All 5 headers are frozen before launching parallel Workstreams A–D.

### 3.1 `src/korean_ir/Sha256.h` / `.cpp`
- Pure C++23 FIPS 180-4 SHA-256 (`uint32_t`/`uint64_t` bit ops, zero `reinterpret_cast`, zero OpenSSL).
- `std::string sha256Hex(std::string_view data);` (64-char lowercase hex).

### 3.2 `src/korean_ir/DomainSchema.h` / `.cpp`
- Exact JSON wire keys matching `scripts/korean_ir_spike/schema.json`:
  - Top-level: `"entities"`, `"unit_to_attr"`, `"ambiguous_attrs"`, `"compound_frames"`.
  - Entity: `"type"` (required), `"element"` (optional, default `""`), `"attrs"` (optional array).
  - Frame: `"id"`, `"verb"`, `"object_head"` (default `"*"`), `"kind"` (optional, default `"call"`), `"call"` (optional), `"steps"` (optional array), `"required"` (optional array), `"slots"` (ordered `std::vector<std::pair<std::string, std::vector<std::string>>>` preserving JSON order — deterministic across libstdc++/libc++/MSVC!), `"slot_types"` (`std::map<std::string, std::string>`).
- `DomainSchema() = default;` (default-constructible & assignable).
- `loadFromFile` / `loadFromJson` throw `std::runtime_error` on missing file or invalid JSON.

### 3.3 `src/korean_ir/InflectionNormalizer.h` / `.cpp`
- Closed-set inflection table matching `spike_parser.py` 1:1 (`ClauseLink`: `FINAL`, `COND`, `SEQ_GO`, `PIPE_ASEO`, `DEF`, `RETURN`).
- Shared UTF-8 utilities:
  - `splitEojeols(text)` (preserves `[...]`, `"..."을`, `'...'를`; unclosed delimiters fall back to scanning to whitespace).
  - `stripParticle(token)` (pure quoted tokens short-circuit; 2-char particles before 1-char; strips trailing particles after closing quotes).
  - `splitNumberUnit(token)` (schema-independent `<digits>[.<digits>]<hangul_unit>`) & `parseQuantity(token, schema)`.
  - `comparisonOp(compNoun)` (`이상`→`>=`, `이하`→`<=`, `초과`→`>`, `미만`→`<`).
  - `jamoDistance1Candidates(unknown, known)` (decomposes Hangul syllables to 3-element `(cho, jung, jong)` including `jong == 0`, returns sorted deduplicated distance `<= 1` candidates; diagnostic only).
  - `selectEulReul(noun)` (delegates to `JosaRecognizer::select` iff last codepoint is Hangul syllable `U+AC00..U+D7A3`, else `"을"` for 1:1 spike parity) & `selectRoEuro(noun)`.
  - `isHangulSyllable`, `isAllHangul`, `startsWithHangul`, `isIdentifierToken`, `trim`, `stripTrailingDots`, `startsWith`, `endsWith`.

### 3.4 `src/korean_ir/DiscourseContext.h` / `.cpp`
- Centering-Theory state: `topic`, `lastResult`, `lastPatient`, `loopEntity` (`std::optional<std::string>`) + `reset()`.

### 3.5 `src/korean_ir/KoreanIRCompiler.h` / `.cpp`
- Exact `CompileOutcome` enum and uppercase `outcomeToString()` (`COMPILED`, `IGNORED_PROSE`, `QUALITATIVE_EFFECT`, `AMBIGUITY_ERROR`, `UNKNOWN_VERB_ERROR`, `COMPILE_ERROR`).
- Exact `LockEntry` JSON wire keys (`snake_case` matching `verify_phase1.py` & `sample_workflow.ksj.lock`):
  - `"schema_version"` (`"0.1"`), `"source_sha256"` (64-char lowercase hex), `"deterministic"` (`bool`), `"trace_workflow"` (`bool`), `"lowered_ksj"` (`string`).
  - `lockEntryFromJson` strictly validates `j.is_object()`, all 5 field types, and 64-char lowercase hex format for `source_sha256` (returning `std::nullopt` on any violation).
- Exact class signatures:
  - `explicit KoreanIRCompiler(DomainSchema schema, bool traceWorkflow = false, std::string schemaVersion = "0.1");` (stores `DomainSchema` by value)
  - `CompileResult compileDocument(const std::string& doc) const;` (per-call local `DiscourseContext`; zero state leakage across repeated calls)
  - `static bool verifyLock(std::string_view source, const LockEntry& entry);`
- Exact lowering parity rules:
  - Headings close open `blockStack` and `procOpen` (`}`) before toggling `inGate`.
  - Structural ambiguity pre-checks strip trailing `.` first and check: (1) ≥2 `이면`/`다면` + `아니면` in one line, (2) `<NP>이/가 <V>는/은/ㄴ <NP>의 <NP>` (matching Compatibility Jamo `U+3134` `ㄴ` and `startsWithHangul` on final NP), (3) `<V>고 ... 지 않는다`, (4) `<NP>의 <ambiguous_attr>` (standalone or followed by particle `{을,를,이,가,은,는}`).
  - Condition clause parser handles all 3 forms: (1) exam threshold `<agent>가 <domain>에서 <N><unit> <comp>(을/를)? 받는다면/받으면`, (2) simple comparison `<subj>가 <num>[<unit>] <comp>(이면|이|가|인)?`, (3) `비다` predicate (`길이(<subj>) == 0`).
  - Inline conditional splits at the **first** token ending in `(이라면|다면|이면|으면)` (stripping optional trailing `,` from `cond_raw`) so `--trace-workflow` emits exact `출력("경고", "조건 미충족: " + cond_raw)`.
  - Clause chain enforces **Zero Silent Token Drops** (any unbound NP not matching compound `object_head` AND any `은/는` topic with `viable.empty()` returns `COMPILE_ERROR`).
  - Value-producing frames (`compute_average`, `compute_sum`, `divide_values`, `read_from_file`, `verify_target`) and `ClauseLink::PIPE_ASEO` assign `_직전결과 = <expr>` and set `discourse.lastResult = "_직전결과"`.
  - `discourse.lastPatient` updates from first bound key in `{"patient", "value", "target", "content", "dividend"}` whose value `!= "_직전결과"`.
  - Optional slot defaults: `{dest_or_default}` → `bound["dest"]` or `"\"output.log\""`; `{recipient_or_default}` → `bound["recipient"]` or `"\"시스템\""`.
  - `return` frame uses `_직전결과` when `prevLink == PIPE_ASEO && discourse.lastResult`.
  - `QUALITATIVE_EFFECT` populates `lockEntry` with `deterministic = false` and `loweredKsj = ksjCode`.

### 3.6 `src/main.cpp` — `executeSource()` & `runWorkflow()`
- Refactors existing `executeFile()` to delegate to shared `executeSource(source, displayName, useVm)`.
- `runWorkflow(argc, argv)`:
  - Validates all flags (`--schema`, `--emit-ksj`, `--trace-workflow`, `--lock`, `--verify-lock`, `--allow-qualitative`, `--vm`, `--sandbox`, `--untrusted`, `--allow-path`, `--max-time`, `-h`/`--help`), rejecting missing values, invalid `--max-time` (via `parsePositiveSeconds()`), unknown `-*` flags, missing `<file.md>`, or simultaneous `--lock` + `--verify-lock`.
  - Reads `<file.md>` in `std::ios::binary`.
  - `--verify-lock <path>`: skips schema loading; parses lock JSON inside `try/catch`; verifies `KoreanIRCompiler::verifyLock(source, *lock)`; enforces `lock->deterministic || allowQualitative`; applies `applySecurityOptions()`, `applyExecutionLimits()`, `Builtin::setCommandLineArguments()` before calling `executeSource(lock->loweredKsj, filename, vmMode)` (or prints if `--emit-ksj`).
  - Normal compile: resolves `--schema` (or default fallback: `./schema.json`, `./scripts/korean_ir_spike/schema.json`, and `<dir>/scripts/korean_ir_spike/schema.json` / `<dir>/schema.json` for `dir` in `g_moduleSearchPaths`); compiles via `KoreanIRCompiler`; handles outcomes:
    - `AMBIGUITY_ERROR` / `UNKNOWN_VERB_ERROR` / `COMPILE_ERROR` → prints errors to `stderr` (preserving mandatory diagnostic tokens), returns `1`.
    - `QUALITATIVE_EFFECT` when `!allowQualitative` → prints `"에러: 비결정적 판단(판단한다 / qualitative effect)은 --allow-qualitative 옵션 없이 실행할 수 없습니다.\n"` to `stderr` BEFORE `--emit-ksj`, returns `1`.
    - `IGNORED_PROSE` → returns `0` (empty stdout).
    - `COMPILED` or (`QUALITATIVE_EFFECT` && `allowQualitative`) → writes `--lock` JSON (checking stream open/good) BEFORE applying `--sandbox`; if `--emit-ksj`, prints `ksjCode + "\n"` and returns `0`; otherwise applies `applySecurityOptions()`, `applyExecutionLimits()`, `Builtin::setCommandLineArguments()` and executes `executeSource(res.ksjCode, filename, vmMode)`.

---

## 4. Disjoint Workstream Partitioning (Zero File Overlap)

| Workstream | Assigned Subagent Role | Exclusively Owned Files | Dependencies |
|---|---|---|---|
| **A** | Core Utility & Schema Implementer | `src/korean_ir/Sha256.cpp`, `src/korean_ir/DomainSchema.cpp` | Frozen `.h` contracts only |
| **B** | Morphology & Discourse Implementer | `src/korean_ir/InflectionNormalizer.cpp`, `src/korean_ir/DiscourseContext.cpp` | Frozen `.h` contracts + `UTF8Utils.h`, `JosaRecognizer.h` |
| **C** | IR Compiler & Lowerer Implementer | `src/korean_ir/KoreanIRCompiler.cpp` | Frozen `.h` contracts only |
| **D** | CLI, Build & Test Integrator | `src/main.cpp`, `CMakeLists.txt`, `tests/KoreanIRTest.cpp` (copied/activated from `tests/korean_ir/KoreanIRTest.cpp.in` with `std::ios::binary`) | Frozen `.h` contracts + `tests/korean_ir/KoreanIRTest.cpp.in` |

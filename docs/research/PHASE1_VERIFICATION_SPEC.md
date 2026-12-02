# Phase 1 Verification Test Specification (`src/korean_ir/`)

> Date: 2026-12-02  
> Scope: Strict acceptance test contract for Phase 1 C++ frontend integration (`src/korean_ir/` + `kingsejong workflow` CLI).  
> Definition of Done (DoD): Phase 1 is considered implemented **only when all 7 verification gates (`V1`–`V7`) pass simultaneously**.

---

## 1. CLI & Module Contract Under Test

Phase 1 exposes a standalone C++23 module (`src/korean_ir/`) and a CLI subcommand matching existing `fmt`/`lint` conventions (`src/main.cpp`):

```text
kingsejong workflow <file.md>
  [--schema <schema.json>]
  [--emit-ksj]            # Print canonical lowered KSJ without executing
  [--trace-workflow]      # Instrument conditionals with deterministic failure warning hooks
  [--lock <file.lock>]    # Emit SHA-256 deterministic lockfile
  [--verify-lock <file>]  # Verify source SHA-256 against lockfile before executing
  [--allow-qualitative]   # Opt-in flag for Layer 3 판단한다() effect (denied by default)
  [--vm]                  # Execute via Stack Bytecode VM instead of AST Evaluator
  [--sandbox]             # Enforce SecurityManager sandbox restrictions
```

---

## 2. Seven Mandatory Acceptance Gates (`V1`–`V7`)

| Gate | Scope | Pass Criterion | Verification Mechanism |
|---|---|---|---|
| **V1** | **50-Case Corpus & Grammar Parity** | Core procedural `= 33/33 (100%)`, Ambiguity/bounds `= 9/9 (100%)`, Prose safety `= 3/3 (100%)`, Phase 2 stretch rejected with **0 silent token drops** | `tests/KoreanIRTest.cpp` (activated from `KoreanIRTest.cpp.in`) + `verify_phase1.py` |
| **V2** | **End-to-End Execution Parity (`Evaluator` == `--vm`)** | All 6 positive E2E fixtures (`01`–`06`) run on both Evaluator and `--vm` with exit code `0` and **byte-for-byte identical stdout** matching `expected/*.out` | `verify_phase1.py` + `ctest` |
| **V3** | **Deterministic `ksj.lock` & Tamper Detection** | `--lock` produces deterministic SHA-256 JSON; `--verify-lock` succeeds on unchanged `.md` and **fails non-zero** on any 1-byte source mutation or malformed lock | `verify_phase1.py` + `KoreanIRTest.cpp` |
| **V4** | **Sandbox & Security Boundary** | Out-of-gate destructive prose never executes; in-gate destructive call outside `--sandbox` path is rejected by `SecurityManager`; `판단한다` is blocked without `--allow-qualitative` | `verify_phase1.py` (`06`, `09`, sandbox test) |
| **V5** | **Zero-Guessing Safety & Diagnostics** | All ambiguity fixtures (`07`, `E01`–`E05`) and dangerous-verb typos (`08`: `삭재한다`) fail fast at compile time (non-zero exit, zero runtime execution) and emit diagnostic hints (`삭제한다`) | `verify_phase1.py` + `KoreanIRTest.cpp` |
| **V6** | **Tooling & Zero Regression** | Every `--emit-ksj` output passes `kingsejong lint` with 0 `josa-agreement` warnings; entire existing `ctest` suite (`kingsejong_tests`, `examples`, `examples-vm`, `stdlib-*`) passes 100% | `verify_phase1.py` + `ctest` |
| **V7** | **Compiler & Memory Hygiene (CI)** | Zero warnings under `-Wall -Wextra -Wpedantic -Werror` (GCC 13, Clang, MSVC); zero leaks/UB under Valgrind and ASan+UBSan; zero Doxygen warnings | `.github/workflows/ci.yml` |

---

## 3. End-to-End Fixture Matrix (`tests/korean_ir/`)

| Fixture | Scenario Tested | Flags | Expected Result |
|---|---|---|---|
| `01_example1_possession.md` | User Example 1: `철수는 사과를 5개 가지고 있다.` + print value | default, `--vm` | Exit `0`, stdout matches `01_example1_possession.out` (`5`) |
| `02_example2_pass_branch.md` | User Example 2 (`철수_국어시험_점수 = 95` >= 90) → buy & distribute | `--trace-workflow`, `--vm` | Exit `0`, stdout shows buy(`3`) + send(`3명`) |
| `03_example2_fail_trace.md` | User Example 2 (`철수_국어시험_점수 = 82` < 90) → trace hook fires, no buy/send | `--trace-workflow`, `--vm` | Exit `0`, stdout shows `경고 조건 미충족: ...` only |
| `04_compound_proc_and_discourse.md` | `평균 구하기` calling `합을 구한다` (no self-recursion) + `-아서`/`-고`/`그 결과` | default, `--vm` | Exit `0`, stdout matches `04_compound_proc_and_discourse.out` |
| `05_loops_and_schema.md` | `학생마다 이름을 출력한다`, `1부터 3까지`, `동안`, `-ㄹ 때까지` | default, `--vm` | Exit `0`, stdout matches `05_loops_and_schema.out` |
| `06_literate_prose_safety.md` | Out-of-gate `"오래된 파일을 삭제한다."` ignored; gated print runs | default, `--vm` | Exit `0`, stdout `안전` and target sentinel file untouched |
| `07_ambiguity_reject.md` | Attachment ambiguity (`철수가 좋아하는 영희의 친구를 출력한다.`) | default | Non-zero exit, stderr contains ambiguity diagnostic |
| `08_typo_no_autoexec.md` | Dangerous verb typo (`로그파일을 삭재한다.`) | default | Non-zero exit, stderr suggests `삭제한다`, sentinel file untouched |
| `09_qualitative_gate.md` | Layer 3 qualitative verb (`보고서가 읽기 쉬운지 판단한다.`) without opt-in | default | Non-zero exit (blocked in pure deterministic mode) |

---

## 4. How to Run Verification

### Pre-Implementation Harness Self-Check (Available Immediately)
Validates fixture integrity, manifest schema, and reference spike compilation before C++ code exists:

```bash
python3 tests/korean_ir/verify_phase1.py --self-check
```

### Post-Implementation Phase 1 Acceptance Gate
Run after implementing `src/korean_ir/` and activating `tests/korean_ir/KoreanIRTest.cpp.in` → `tests/KoreanIRTest.cpp`:

```bash
# 1. Build & run full CTest suite (V1, V6)
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j4
ctest --test-dir build --output-on-failure

# 2. Run Phase 1 end-to-end acceptance gate (V1-V6, Evaluator + --vm parity + lockfile + sandbox)
python3 tests/korean_ir/verify_phase1.py --interpreter build/bin/kingsejong
```

Phase 1 is marked **VERIFIED / COMPLETE** iff both commands exit `0` and all CI jobs (`V7`) pass.

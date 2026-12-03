# Phase 2 Verification Test Specification (`V8`–`V12` + Phase 1 Regression)

> Date: 2026-12-02  
> Scope: Strict acceptance test contract for Phase 2 (`P2-1`–`P2-5`) extending Phase 1 (`PHASE1_VERIFICATION_SPEC.md`, `V1`–`V7`).  
> Definition of Done (DoD): Phase 2 is complete **only when ALL Phase 1 gates (`V1`–`V7`) AND ALL Phase 2 gates (`V8`–`V12`) pass simultaneously**, with **50/50 corpus cases (100%)** passing.

---

## 1. Five New Phase 2 Acceptance Gates (`V8`–`V12`)

| Gate | Feature Covered | Pass Criterion | Fixtures / Corpus |
|---|---|---|---|
| **V8** | **Predicate Shorthand Definitions (`P2-1`)** | `점수가 70 이상이면 합격이다.` lowers to `합격이다 = 함수(점수) { 반환 점수 >= 70 }`; conditional assignments with `은/는` remain `만약 (...) { x = v }`; executes identically on Evaluator == `--vm` | `G04`, `10_phase2_predicate_filter.md` |
| **V9** | **Adnominal Filtering (`P2-2`)** | Both `<coll> 중 <Pred>인 <elem>만 골라서` and `<Pred>인 <elem>만 골라서` + inline comparison adnominals lower to `걸러낸다(...)`; `E01` attachment ambiguity STILL fails with `AMBIGUITY_ERROR`; Evaluator == `--vm` parity | `G01`, `E01`, `10_phase2_predicate_filter.md` |
| **V10** | **Nominalized `-기` Function Values & `적용하다` (`P2-3`)** | Scale (`두 배로 만들기`), arithmetic (`10을 더하기`), and named `-기` functions lower to `변환한다(...)` (both argument orders); invalid multi-word `-기` phrases fail fast (`COMPILE_ERROR`); Evaluator == `--vm` parity | `G02`, `11_phase2_nominal_apply.md`, `15_phase2_invalid_nominal.md` |
| **V11** | **Compound Boolean Conditions (`P2-4`)** | Pure disjunction (`-거나` → `||`) and pure conjunction (`-이고` → `&&`) execute identically on Evaluator == `--vm` (including `--trace-workflow`); flat mixed `-거나` + `-이고` fails fast with `AMBIGUITY_ERROR` | `G03`, `12_phase2_compound_conditions.md`, `14_phase2_mixed_bool_ambiguity.md` |
| **V12** | **Compound Particles & FST Inflections (`P2-5`)** | `으로부터`/`로부터`/`에게서`/`한테서` split cleanly; FST contractions/irregulars (`받아`, `정렬해`, `골라서`) normalize deterministically; unknown verbs/typos (`검토한다`, `삭재한다`) STILL return `UNKNOWN_VERB_ERROR`; Evaluator == `--vm` parity; **Full 50-case corpus = 50/50 (100%)** | `G05`, `E07`, `E09`, `13_phase2_compound_particle_fst.md` |

---

## 2. Phase 2 E2E Fixture Matrix (`tests/korean_ir/`)

| Fixture | Scenario Tested | Flags | Expected Result |
|---|---|---|---|
| `10_phase2_predicate_filter.md` | `G04` + `G01` composition: predicate def + explicit/implicit adnominal filtering + conditional assignment non-collision | default, `--vm` | Exit `0`, stdout matches `10_phase2_predicate_filter.out` (`[90, 75, 82]`, `[90, 75, 82]`, `[90, 82]`, `"합격"`) |
| `11_phase2_nominal_apply.md` | `G02`: `두 배로 만들기`, `10을 더하기`, reversed arg order, named `제곱하기` applied via `적용해서` | default, `--vm` | Exit `0`, stdout matches `11_phase2_nominal_apply.out` (`[2, 4, 6]`, `[11, 12, 13]`, `[1, 4, 9]`) |
| `12_phase2_compound_conditions.md` | `G03`: `-거나` (`||`), `-이고` (`&&`), and `--trace-workflow` failure logging | `--trace-workflow`, `--vm` | Exit `0`, stdout matches `12_phase2_compound_conditions.out` |
| `13_phase2_compound_particle_fst.md` | `G05`: `서버로부터 응답을 받아 로그파일에 저장한다.` + FST `-해` contraction (`목록을 정렬해 출력한다.`) | default, `--vm` | Exit `0`, stdout matches `13_phase2_compound_particle_fst.out` |
| `14_phase2_mixed_bool_ambiguity.md` | Flat ungrouped mixed `-거나` + `-이고` precedence ambiguity | default | Non-zero exit, stderr contains `AMBIGUITY` / `ambiguity` |
| `15_phase2_invalid_nominal.md` | Unrecognized multi-word `-기` phrase applied to collection | default | Non-zero exit (`COMPILE_ERROR`, zero silent drops) |

---

## 3. Per-Feature Verification Protocol

After each implementation step (`Step 1`–`Step 5`), run:
1. **Automated Gate Verification**:
   ```bash
   cmake --build build -j8
   ctest --test-dir build --output-on-failure -R "KoreanIR|korean-ir-phase"
   python3 tests/korean_ir/verify_phase1.py --interpreter build/bin/kingsejong
   python3 tests/korean_ir/verify_phase2.py --interpreter build/bin/kingsejong --gate <V8|V9|V10|V11|V12|ALL>
   ```
2. **Independent Model Audit Verification**:
   - Inspect changed files against `PHASE2_ARCHITECTURE_DESIGN.md` and `PHASE2_VERIFICATION_SPEC.md`, confirming zero side effects, `-Werror` cleanliness, UTF-8 bounds safety, Doxygen compliance, and exact gate pass evidence before proceeding to the next feature.

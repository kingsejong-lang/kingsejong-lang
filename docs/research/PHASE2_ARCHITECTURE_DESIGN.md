# Phase 2 C++ Architecture & Zero-Side-Effect Design (`src/korean_ir/`)

> Date: 2026-12-02  
> Status: Ready for Implementation & Per-Feature Verification  
> Prerequisite: Phase 1 merged to `main` (`aa143c7`, `V1`–`V7` 100% passing)  
> Companion Verification Contract: `docs/research/PHASE2_VERIFICATION_SPEC.md` (`V8`–`V12` + Phase 1 regression `V1`–`V7`)

---

## 1. Scope & Non-Breaking Guarantees

Phase 2 implements all 5 deferred constructs (`G01`–`G05` in `scripts/korean_ir_spike/corpus.json`) strictly inside `src/korean_ir/`, `scripts/korean_ir_spike/schema.json`, and `tests/`:

| Existing Core Subsystem | Impact | Guarantee |
|---|---|---|
| `src/lexer/`, `src/parser/`, `src/ast/`, `src/semantic/`, `src/evaluator/`, `src/bytecode/`, `src/security/` | **None (0 lines changed)** | All Phase 2 constructs lower to existing v0.8.0 `.ksj` (`걸러낸다`, `변환한다`, `함수(...)`, `||`, `&&`, `파일_쓰기`). |
| `src/main.cpp` | **None (0 lines changed)** | Reuses existing `kingsejong workflow` CLI without flag drift. |
| Phase 1 Gates `V1`–`V7` | **Zero Regression** | All 33 core cases, 9 ambiguity/bounds cases (`E01`–`E09`), 5 literate gate cases (`F01`–`F05`), and 9 E2E fixtures (`01`–`09`) MUST continue passing 100%. |
| Portability & Hygiene | **Strict** | Pure UTF-8 scanners (zero `std::regex`), `-Wall -Wextra -Wpedantic -Werror`, MSVC `/W4 /utf-8`, Valgrind/ASan+UBSan clean, Doxygen `WARN_AS_ERROR=FAIL_ON_WARNINGS` clean. |

---

## 2. Five Phase 2 Feature Designs (`P2-1` – `P2-5`)

### 2.1 `P2-1` (`G04`): Declarative Predicate Shorthand Definitions
- **Syntax**: `<param>(이|가) <cond_expr>이면 <PredName>이다.`
  - Example: `점수가 70 이상이면 합격이다.`
  - Condition `<cond_expr>` supports atomic comparisons AND Phase 2 compound boolean conditions (`-거나`, `-이고`).
- **Disambiguation from Conditional Assignment**:
  - Consequence MUST be a single bare Hangul identifier `<PredName>` ending in `이다` (no `은/는` topic/LHS).
  - Sentences with explicit `은/는` consequence (e.g., `점수가 70 이상이면 결과는 "합격"이다.`) lower to `만약 (점수 >= 70) { 결과 = "합격" }` instead.
- **Lowering**:
  ```ksj
  합격이다 = 함수(점수) { 반환 점수 >= 70 }
  ```
- **Discourse Registration**: Adds `"합격"` to `DiscourseContext::definedPredicates` (`std::set<std::string>`), cleared by `DiscourseContext::reset()`.

### 2.2 `P2-2` (`G01`): Adnominal Filtering Clauses (`걸러낸다`)
- **Syntax**:
  - Explicit collection: `<coll> 중 <Pred>인 <elem>만 고른다|골라서|고르고`
  - Implicit plural collection: `<Pred>인 <elem>만 고른다|골라서|고르고` (derives `<elem>` if already ending in `들`, else `<elem>들`, e.g. `점수` → `점수들`)
  - Inline comparison adnominal: `<N>[<unit>] <comp>인 <elem>만 고른다|골라서|고르고` → `함수(_항목) { 반환 _항목 <op> <N> }`
- **Lowering**:
  - Example (`G01`): `합격인 점수만 골라서 출력한다.`
    ```ksj
    _직전결과 = 점수들을 걸러낸다(합격이다)
    출력(_직전결과)
    ```
  - Example (explicit collection): `점수들 중 합격인 점수만 골라서 출력한다.`
    ```ksj
    _직전결과 = 점수들을 걸러낸다(합격이다)
    출력(_직전결과)
    ```
- **Zero-Guessing Safety**: `E01` (`철수가 좋아하는 영희의 친구를 출력한다.`) MUST remain `AMBIGUITY_ERROR`; adnominal filtering never relaxes the `<NP>이/가 <V>는/은/ㄴ <NP>의 <NP>` attachment check.

### 2.3 `P2-3` (`G02`): Nominalized Function Values (`-기`) & Higher-Order `적용하다`
- **Syntax**: `<nominal_fn>(을|를) <coll>에 적용한다|적용해서|적용하고` (or reversed word order `<coll>에 <nominal_fn>(을|를) 적용한다` via case-frame slots `{fn: [을,를], target: [에]}`).
- **Deterministic `-기` Nominalizer (`resolveNominalFunction`)**:
  1. **Scale factor**: `(두|세|네|<number>) 배로 만들기` → `함수(_항목) { 반환 _항목 * <factor> }`
  2. **Arithmetic ops**: `<N>(을|를) 더하기` (`+`), `<N>(을|를) 빼기` (`-`), `<N>(을|를) 곱하기` (`*`), `<N>(로|으로) 나누기` (`/`)
  3. **Named function/procedure identifier**: single token `<Name>기` (e.g., `제곱하기`, `평균_구하기`) → passed verbatim as `<Name>기`
  4. **Unrecognized multi-word `-기` phrase**: reject with `COMPILE_ERROR` (zero silent drops, zero guessing).
- **Lowering**:
  - Example (`G02`): `두 배로 만들기를 점수들에 적용한다.`
    ```ksj
    _직전결과 = 점수들을 변환한다(함수(_항목) { 반환 _항목 * 2 })
    ```
- **Schema/Inflection additions**: Register `고르다` (`고른다`, `골라서`, `골라`, `고르고`) and `적용하다` (`적용한다`, `적용해서`, `적용해`, `적용하고`) + `apply_transform` frame in `schema.json`.

### 2.4 `P2-4` (`G03`): Compound Boolean Connectives in Conditions (`-거나`, `-이고`/`-고`)
- **Syntax inside `parseConditionClause()`**:
  - Pure disjunction: split on tokens ending in `이거나` / `거나` → `(<c1>) || (<c2>)`
  - Pure conjunction: split on tokens ending in `이고` / `고` (when following a valid condition predicate/comparison noun) → `(<c1>) && (<c2>)`
- **Zero-Guessing Precedence Rule**:
  - Mixing BOTH disjunction (`-거나`) AND conjunction (`-이고`/`-고`) in a single flat ungrouped condition (e.g., `점수가 90 이상이거나 출석이 100 이상이고 과제가 80 이상이면`) MUST fail fast with `AMBIGUITY_ERROR`.
- **Lowering**:
  - Example (`G03`): `점수가 90 이상이거나 출석이 100 이상이면 "우수"을 출력한다.`
    ```ksj
    만약 ((점수 >= 90) || (출석 >= 100)) {
        출력("우수")
    }
    ```

### 2.5 `P2-5` (`G05`): Compound Particles & FST Inflection Normalization
- **Compound Particles (`InflectionNormalizer::stripParticle`)**:
  - Check longest compound particles BEFORE 2-char and 1-char particles:
    `kParticlesCompound = {"으로부터", "로부터", "에게서", "한테서"}` (preserving bare quoted literals and non-empty base).
  - Also support `만` (delimiting particle) only inside adnominal filter clauses (`<elem>만`) so general `stripParticle` preserves Phase 1 `Josa` behavior cleanly.
- **Deterministic FST Inflection Fallback (`InflectionNormalizer::lookupInflection`)**:
  - Fast path: O(1) lookup in the closed-set inflection table (extended with `받아`, `받아서`, `고른다`, `골라서`, `골라`, `고르고`, `적용한다`, `적용해서`, `적용해`, `적용하고`, `정렬해`, `검증해`, `저장해`, `출력해`).
  - Deterministic FST rule fallback over **known registered stems only** (never accepts unknown stems like `검토한다` or typos like `삭재한다`!):
    - `-하다` stem contraction: `<stem>해` / `<stem>해서` → `(<stem>하다, PIPE_ASEO)`, `<stem>하고` → `(<stem>하다, SEQ_GO)`, `<stem>한다` → `(<stem>하다, FINAL)` iff `<stem>하다` is a registered lemma.
    - `르` irregular (`<X>ㄹ라` / `<X>ㄹ라서` → `<X>르다`, e.g., `골라`/`골라서` → `고르다`).
    - Regular `-아/-어` / `-아서/-어서` vowel harmony for registered consonant stems (`받아`/`받아서` → `받다`).
- **Particle-Aware Frame Selection (`DomainSchema::findMatchingFrame`)**:
  - Add 3-argument overload `findMatchingFrame(verb, objectHeads, particles)` (keeping the 2-argument overload backward-compatible):
    1. Prefer exact `objectHead` match compatible with present particles.
    2. Among wildcard (`"*"`) frames for the same verb (`받다`: `exam_receive_threshold` vs `receive_from_service`), pick the unique frame whose `slots` cover the present non-topic case particles.
    3. Register `receive_from_service` in `schema.json` (`verb: "받다"`, `slots: {source: ["으로부터", "로부터"], target: ["을", "를"]}`, `slot_types: {source: "Service"}`, `required: ["source", "target"]`, `call: "응답_받기({source})"`) as value-producing (`_직전결과 = 응답_받기(서버)`).
- **Lowering (`G05`)**: `서버로부터 응답을 받아 저장한다.`
  ```ksj
  _직전결과 = 응답_받기(서버)
  파일_쓰기("output.log", _직전결과)
  ```

---

## 3. Incremental Implementation & Per-Feature Verification Plan

Each Phase 2 feature (`P2-1` through `P2-5`) is implemented sequentially (or cleanly grouped with zero file conflict) and **verified immediately upon completion** against the corresponding acceptance gate (`V8`–`V12`) plus full Phase 1 non-regression (`V1`–`V7`):

| Step | Feature | Files Touched | Gate Verified Immediately |
|---|---|---|---|
| **Step 1** | `P2-5`: Compound particles, FST inflections, particle-aware `DomainSchema`, `schema.json` | `DomainSchema.h/.cpp`, `InflectionNormalizer.cpp`, `schema.json`, `KoreanIRCompiler.cpp` | `V12` (`G05`, `13_phase2_compound_particle_fst.md`) + `V1`–`V6` |
| **Step 2** | `P2-4`: Compound boolean conditions (`-거나`, `-이고`, mixed ambiguity guard) | `KoreanIRCompiler.cpp` | `V11` (`G03`, `12_phase2_compound_conditions.md`, `14_phase2_mixed_bool_ambiguity.md`) + `V1`–`V6` |
| **Step 3** | `P2-1` + `P2-2`: Predicate shorthand definitions & adnominal filtering (`걸러낸다`) | `DiscourseContext.h/.cpp`, `KoreanIRCompiler.cpp` | `V8` + `V9` (`G04`, `G01`, `10_phase2_predicate_filter.md`, `E01` intact) + `V1`–`V6` |
| **Step 4** | `P2-3`: Nominalized `-기` function values & `적용하다` (`변환한다`) | `KoreanIRCompiler.cpp` | `V10` (`G02`, `11_phase2_nominal_apply.md`, `15_phase2_invalid_nominal.md`) + `V1`–`V6` |
| **Step 5** | Full `KoreanIRTest.cpp` expansion + `CMakeLists.txt` `korean-ir-phase2` `ctest` wiring | `tests/KoreanIRTest.cpp`, `CMakeLists.txt` | Full `V1`–`V12` + `ctest` + CI `V7` |

# Procedural Korean Corpus & Frontend Spike Results

> Date: 2026-12-01  
> Spike code: `scripts/korean_ir_spike/` (`spike_parser.py`, `schema.json`, `corpus.json`, `run_spike.py`, `sample_workflow.ksj.lock`)  
> Companion architecture doc: `docs/research/KOREAN_WORKFLOW_IR_ANALYSIS.md`

---

## 1. Objective & Pre-Declared Go/No-Go Gates

Before modifying the C++ parser (`src/parser/Parser.cpp`) or VM, we built a standalone Python frontend spike implementing the 4-stage Controlled Procedural Korean compiler and evaluated it against a **50-case benchmark corpus** spanning procedural workflows, discourse context, structural ambiguities, prose safety, and deferred Phase 2 constructs.

### Pre-Declared Pass Thresholds
- **Procedural deterministic coverage**: `>= 85%`
- **Ambiguity / bounds / Layer 3 detection accuracy**: `>= 90%`
- **Descriptive prose zero-false-execution safety**: `= 100%`

---

## 2. Spike Architecture

| Component | File | Implemented Mechanism |
|---|---|---|
| **Domain Schema & Case Frames** | `scripts/korean_ir_spike/schema.json` | Entity/attribute graph, unit-to-attribute edges (`점 → 점수`, `개 → 개수`), ambiguous attribute registry (`시간 → [생성시간, 수정시간]`), compound predicate frames `(verb_lemma, object_head, case_slots)`. |
| **Literate Procedural Gate** | `scripts/korean_ir_spike/spike_parser.py` | Executes only inside procedural headings (`## 절차`, `## ~하기`) and numbered/indented lists (off-side block delimiters); ignores outside prose; passes ```` ```ksj ```` fences through verbatim. |
| **Morphology & Lowering** | `scripts/korean_ir_spike/spike_parser.py` | Closed-set inflection table, quoted-string+particle splitting (`"합격"을`), quantity/comparison-noun normalization, Centering-Theory discourse stack (`-아서/-어서`, `-고`, `그 결과`, `은/는`), `받침`-matched josa emission, zero-silent-drop enforcement, `--trace-workflow` hooks, and SHA-256 `ksj.lock` generation. |
| **Benchmark Harness** | `scripts/korean_ir_spike/run_spike.py` | Evaluates 50 test cases (`corpus.json`), traces reference examples, writes `sample_workflow.ksj.lock`, and estimates compile-once vs. LLM-step token savings. |

---

## 3. Empirical Results (50 Cases)

| Category | Cases | Passed | Rate | Notes |
|---|---:|---:|---:|---|
| `state_schema` | 8 | 8 | **100.0%** | State/possession (`가지고 있다`), `-이다`, units, `로 변환한다` |
| `conditional_workflow` | 9 | 9 | **100.0%** | Domain paths, free word order (`합을 개수로` = `개수로 합을`), indented `아니면` |
| `loops_procedures` | 8 | 8 | **100.0%** | Compound predicate def (no self-recursion on `구하다`), `마다`, `부터..까지`, `동안`, `-ㄹ 때까지` |
| `discourse_context` | 6 | 6 | **100.0%** | `-아서` pipe, `-고` NP sharing, `그 결과`, `은/는` slot elimination |
| `ambiguity_and_bounds` | 9 | 9 | **100.0%** | Attachment, negation scope, dangling `아니면`, topic collision, ambiguous attr, typo diagnostic, Layer 3 `판단한다` |
| `literate_gate_safety` | 5 | 5 | **100.0%** | Destructive prose outside gate ignored; mixed doc + `ksj` escape hatch verified |
| `phase2_stretch_unimplemented` | 5 | 0 | **0.0%** | Deferred constructs cleanly rejected with zero silent token drops |

### Go/No-Go Verdict

| Metric | Target | Measured | Verdict |
|---|---:|---:|---|
| Core procedural coverage (`A–D`, `F03/F05`) | `>= 85%` | **33/33 (100.0%)** | **PASS** |
| All procedural + Phase 2 stretch (`+ G01–G05`) | `>= 85%` | **33/38 (86.8%)** | **PASS** |
| Ambiguity / bounds / Layer 3 detection | `>= 90%` | **9/9 (100.0%)** | **PASS** |
| Descriptive prose zero-false-execution | `= 100%` | **3/3 (100.0%)** | **PASS** |

---

## 4. Reference Example Lowering Traces (`--trace-workflow`)

### Example 1 — Possession State Frame
- **Input**: `철수는 사과를 5개 가지고 있다.`
- **Lowered KSJ**:
```ksj
철수_사과 = 5  # 단위: 개
```

### Example 2 — Domain Path + Quantifier Workflow + Trace Hook
- **Input**: `철수가 국어시험에서 90점 이상을 받는다면, 모든 학생들에게 햄버거를 산다.`
- **Lowered KSJ**:
```ksj
만약 (철수_국어시험_점수 >= 90) {
    all_햄버거 = 햄버거_사기(길이(모든_학생))
    햄버거_전달하기(all_햄버거, 모든_학생)
} 아니면 {
    출력("경고", "조건 미충족: 철수가 국어시험에서 90점 이상을 받는다면")
}
```

---

## 5. Compile-Once Lockfile & Token Efficiency

Running `run_spike.py` compiles a 5-step Korean workflow skill document (including out-of-gate destructive prose `"오래된 파일을 삭제한다."` safely ignored) into `scripts/korean_ir_spike/sample_workflow.ksj.lock` (`source_sha256: 7eccce022a32...`, `deterministic: true`).

| Metric (100 Workflow Executions) | Value |
|---|---:|
| Skill document size | 430 UTF-8 bytes (~103 prompt tokens) |
| Lowered KSJ size | 421 UTF-8 bytes |
| LLM step-by-step re-interpretation (100 runs) | ~32,300 tokens |
| Compiled KSJ VM execution (100 runs) | **0 runtime LLM tokens** (100% reduction on deterministic steps) |

> Verification note: `cmake` is not installed in this environment, so runtime execution against the compiled `kingsejong` binary could not be run directly; emitted KSJ syntax was verified against v0.8.0 grammar (`src/parser/Parser.cpp`, `examples/*.ksj`) and `JosaRecognizer` agreement rules.

---

## 6. Key Findings & Next Implementation Scope

### Real Compiler Defects Surfaced by the Spike (Fixed)
1. **Quoted-string + particle tokenization**: `"합격"을` initially split into `["\"합격\"", "을"]`, causing 5/33 positive failures until eojeol lexing kept trailing particles attached to quoted literals.
2. **Silent unbound token drop**: `G05` (`서버로부터 응답을 받아 저장한다.`) initially dropped unrecognized `서버로부터 받아` and falsely succeeded. Enforcing **zero unbound tokens** turned silent miscompilation into an explicit `COMPILE_ERROR`.

### Remaining Phase 2 Scope (`G01–G05`)
1. Adnominal filtering clauses (`합격인 점수만 골라서` → `걸러낸다`)
2. Nominalized function values (`두 배로 만들기` → lambda/first-class function)
3. Compound boolean connectives inside conditions (`-거나`, `-고` → `||`, `&&`)
4. Predicate shorthand definitions (`점수가 70 이상이면 합격이다` → boolean function)
5. Compound particles (`으로부터`) and broader FST irregular stem expansion

### Recommendation
All pre-declared go/no-go gates passed. Proceed to **Phase 1 C++ frontend integration** under `src/korean_ir/` (lowering directly to existing `src/ast/` nodes) paired with end-to-end `ctest` verification against both the Evaluator and Stack VM (`--vm`).

# Korean Procedural Workflow IR & Disambiguation Architecture

> Date: 2026-12-01  
> Context: Architectural analysis of `kingsejong-lang` (v0.8.0) toward compiling natural Korean skill/command instructions directly into deterministic executable code, incorporating findings and blocker reviews from prior design notes (`KOREAN_SENTENCE_PROGRAMMING.md`).

---

## 1. Current Project Architecture

`kingsejong-lang` is a C++23 interpreter and bytecode runtime with dual execution backends sharing a unified `Value` and `Environment` model.

> Note: Early design notes (`lab/idea.md`) proposed a register-based VM, whereas the actual v0.8.0 implementation (`src/bytecode/OpCode.h`) is a **stack-based bytecode VM** (`--vm`) aligned with the AST tree-walking evaluator.

### Execution Pipeline (`src/main.cpp`)

```mermaid
flowchart LR
    Src["Source (.ksj)"] --> Lex["Lexer + MorphologicalAnalyzer + Dictionary"]
    Lex --> Parse["Parser (Pratt + LL(4))"]
    Parse --> AST["AST (Node / Statement / Expression)"]
    AST --> Sem["SemanticAnalyzer (Symbols + Names + Types)"]
    Sem --> Eval["Evaluator (AST Interpreter, default)"]
    Sem --> Comp["Bytecode Compiler"]
    Comp --> VM["Stack VM (--vm)"]
    AST --> Tools["Linter / Formatter / LSP / Debugger"]
```

### Module Layout

| Layer | Paths | Responsibility |
|---|---|---|
| **Morphology & Lexing** | `src/morphology/`, `src/lexer/` | Dictionary-based particle splitting (`MorphologicalAnalyzer`), UTF-8 tokenization with lookahead particle splitting (`Lexer`), Unicode final-consonant (`받침`) check (`JosaRecognizer`). |
| **Parsing & AST** | `src/parser/`, `src/ast/` | Pratt parser + LL(4) lookahead (`Parser`), AST nodes including `JOSA_EXPRESSION`, `RANGE_EXPRESSION`, `MATCH_EXPRESSION` (`Node.h`). |
| **Semantics & Types** | `src/semantic/`, `src/types/` | Symbol table construction, module symbol resolution, name resolution, basic type inference (`SemanticAnalyzer`). |
| **Execution Backends** | `src/evaluator/`, `src/bytecode/`, `src/runtime/` | AST evaluator, bytecode compiler & stack VM (`OpCode.h`), closure `Environment`, `EventLoop` (async/await), GC/ObjectPool. |
| **Security & Stdlib** | `src/security/`, `src/module/`, `stdlib/` | Sandbox path/network enforcement (`SecurityManager`), module loader, ~250 stdlib functions across 14+ modules. |
| **Tooling** | `src/linter/`, `src/formatter/`, `src/debugger/`, `src/lsp/`, `wasm/` | 13 lint rules (incl. `josa-agreement`), AST-verified formatter, breakpoint/watchpoint debugger, LSP server, VS Code extension, WASM bindings. |

---

## 2. How Current Code Interprets Korean

The current engine is a **C-family syntax wrapped in Korean lexical tokens and particle sugar**. It separates nominal particles (`체언 + 조사`) but performs **no verbal inflection analysis (`어간 + 어미`)** and **no thematic-role (case-frame) binding**.

### 2.1 Lexical & Morphological Rules
1. **Dictionary-guarded suffix splitting (`MorphologicalAnalyzer::analyze`)**:
   - Protects standalone particles, builtin names, dictionary nouns (e.g., `나이`, `거리`, `온도`, `시도`), and underscore/digit-followed Korean identifiers.
   - Splits 2-char particles (`에서`, `으로`, `부터`, `까지`) → 1-char particles (`을`, `를`, `이`, `가`, `은`, `는`, `의`, `에`, `로`) → ASCII+particle (`i가`, `x를`).
2. **Lookahead guard in `Lexer::readIdentifier`**:
   - Only splits particles registered as parser tokens (`Token.cpp`; `과/와/도/만` are excluded).
   - Retracts `position` only for range/count markers (`부터/까지/미만/이상/씩/번`) or when `josaMethodMayFollow()` sees a following identifier/number/string, preventing false splits like `마을` → `마 + 을`.
3. **Final consonant (`받침`) check (`JosaRecognizer`)**:
   - Computes `(codepoint - 0xAC00) % 28` (plus `ㄹ` exception for `로/으로`). Mismatches are not runtime errors; only `JosaAgreementRule` emits lint warnings.

### 2.2 Parsing & Evaluation Semantics
- **Particles as Infix Operators (`Parser::parseJosaExpression`)**: All 11 particle tokens dispatch to `parseJosaExpression`; `chainParent()` re-associates left-chaining (`x를 f()를 g()` → `((x를 f())를 g())`) while keeping `값을 <타입>으로 변환한다/바꾼다` intact (`isConversionIdiom`).
- **Fixed Korean Control Templates**: `만약 (cond) { ... }`, LL(4) range-for (`i가 1부터 10까지 { ... }`), for-each (`컬렉션 각각에 대해 변수로 { ... }`), and match (`값에 대해 { ... }`) still require C-style `{}` blocks.
- **Runtime Dispatch (`Evaluator::applyJosaMethod`, `OpCode::JOSA` / `CONVERT`)**:
  1. `의` → class field or dictionary key lookup (`사용자의 이름`).
  2. `로/으로 변환한다|바꾼다` → type-conversion call.
  3. **All other particles (`을/를`, `이/가`, `은/는`, `에`, `에서`, `로/으로`)** → semantically identical UFCS pipe: injects LHS as `args[0]` (`x를 f(a)` → `f(x, a)`).
  4. Hardcoded built-in array methods (`걸러낸다`, `변환한다`, `축약한다`, `정렬한다`, `덧붙인다`).

### 2.3 Structural Gaps
- **No verbal inflection handling**: `받는다`, `받는다면`, `받고`, `받아서` are treated as unrelated identifiers.
- **No multi-argument SOV case binding**: Cannot bind multiple case-marked NPs (`철수가` + `국어시험에서` + `90점 이상을`) to a single predicate.
- **C-style syntax barrier**: Natural Korean workflow specs fail immediately at parse time.

---

## 3. Making Standard Korean Grammar Directly Executable

Prior research (`KOREAN_SENTENCE_PROGRAMMING.md`) proposed **Case-Frame Unification Parsing**, and critical review exposed **6 structural blockers**:

| Blocker Identified | Architectural Resolution |
|---|---|
| 1. Particles alone do not determine roles (`은/는` neutralization; polysemous `에/로/와`) | **Predicate case-frame + domain schema** assigns roles; particles constrain slot matching. |
| 2. Stack consumption vs. cross-clause NP sharing contradiction in `parse_clause` | Replace stack side-effects with an explicit **Discourse Context Frame**. |
| 3. Missing block boundaries, dangling `아니면`, and negation scope | Use Markdown **off-side indentation & numbered lists** as deterministic block delimiters. |
| 4. Verb-only dispatch causes self-recursion (`평균을 구하다` vs `합을 구하다`) | Dispatch on **compound predicate signature `(verb_lemma, object_head, case_slots)`**. |
| 5. `CallExpression` only accepts positional args; dynamic typing prevents parse-time type pruning | Compile via **Named-Slot `SemanticFrameIR`** with static positional rewiring (first-class functions carry frame metadata). |
| 6. Descriptive prose false execution & scope-unstable auto-typo correction | Enforce **Literate Procedural Gates**; never auto-correct at runtime (diagnose + `fmt --fix` only). |

### 3.1 Proposed 4-Stage Frontend (`src/korean_ir/`)

```mermaid
flowchart TD
    Doc["Korean Skill / Workflow Doc (.md)"] --> Gate["1. Literate Procedural Gate (Off-side Block Delimiters)"]
    Gate --> Morph["2. Morphology, Inflection Trie, Unit & Quantifier Normalizer"]
    Morph --> Frame["3. Compound Case-Frame Parser & Domain Schema Binder (SemanticFrameIR)"]
    Frame --> Lower["4. Lowering + Optional Workflow Trace Hooks (--trace-workflow)"]
    Lower --> AST["Existing KingSejong AST (src/ast/)"]
    AST --> VM["Existing SemanticAnalyzer → Bytecode Compiler → Stack VM / Debugger"]
```

1. **Literate Procedural Gate**: Only sentences inside explicit procedural blocks (`## 절차:`, `## ~하기`, `<조건>할 때:`, numbered/indented lists) execute; prose outside gates stays comments (with optional warning). Indentation deterministically bounds multi-line `if/else` and loop bodies. Markdown tables lower to dictionary arrays; ```` ```ksj ```` blocks serve as escape hatches.
2. **Closed-Set Inflection & Unit Normalizer**:
   - Pre-expand registered verb lemmas over closed procedural endings (`-다/-는다/-이다`, `-(으)면/-다면`, `-고`, `-아서/-어서`, `-는 동안`, `-(으)ㄹ 때까지`, `-는/-(으)ㄴ`, `-기`) + FST irregular stem reversal (`ㅂ/ㄷ/ㅅ/ㅎ/르/러/우`, contractions `해/돼`).
   - Parse `<num><unit>` (`5개`, `90점`) into `QuantityLiteral(value, unit)`, comparison nouns (`이상/이하/초과/미만`) into `>=, <=, >, <`, and plural/quantifiers (`모든 학생들`) into collection references with distributive flags.
3. **Compound Predicate-Argument Frames & Workflow Lowering**:
   - **Example 1** (`"철수는 사과를 5개 가지고 있다."`):
     - State/possession frame `가지다 + -고 있다` binds `[owner: 철수, attr: 사과, qty: Quantity(5, "개")]` → `철수_사과 = 5` (or entity map `철수["사과"] = 5`).
   - **Example 2** (`"철수가 국어시험에서 90점 이상을 받는다면, 모든 학생들에게 햄버거를 산다."`):
     - Condition (`-ㄴ다면`): schema-guided path binds `철수` + `국어시험(에서)` + unit `점` → `철수_국어시험_점수 >= 90`.
     - Consequence: compound frame `(사다, 햄버거, 에게[collection])` derives quantity `길이(모든_학생)` and lowers to protocol calls `구매 → 전달` (`buy_hamburger` + `send_hamburger`).
     - **Implicit `else` warning separated from semantics**: Rather than fabricating an undeclared `else` branch in the language core, `--trace-workflow` instruments every `IfStatement` with a deterministic condition-failure hook that logs the original Korean predicate and actual bound values (`출력(경고, "...")`) via the existing debugger/error reporter.
4. **Token & Runtime Efficiency for LLM Skills/Commands**:
   - **Compile-Once, Execute-Deterministically**: Compile Korean workflow blocks once into deterministic KingSejong bytecode (`Chunk`) + lockfile (`ksj.lock`).
   - **Zero runtime LLM tokens** for deterministic control flow, validation, and tool execution; LLM is invoked only on explicit `판단한다(...)` nodes or compressed failure snapshots.

---

## 4. Deterministic Resolution of High-Context Korean Ambiguity

Because Korean is agglutinative, head-final, topic-prominent, and pro-drop, natural sentences exhibit six core ambiguity classes. A programming language must resolve them **deterministically or fail fast**—never guess probabilistically at runtime.

### 4.1 Six Ambiguity Classes & Resolution Rules

| Ambiguity Class | Example | Deterministic Resolution |
|---|---|---|
| **1. Topic neutralization (`은/는`)** | `이 목록은 철수가 정렬한다.` | **Slot Elimination**: Fill explicit case-marked slots first (`철수가` → agent), then assign topic `목록은` to the unique remaining type-compatible mandatory slot (patient). Fail if multiple slots remain viable. |
| **2. Polysemous particles (`에/에서/로/와`)** | `국어시험에서 90점을 받다` vs `파일에서 줄을 읽다` | **Valency × Ontology Selectional Restriction**: Resolve role via `(verb, particle, noun_semantic_type)` tuple (e.g., `(받다, 에서, Exam)` → domain attribute; `(읽다, 에서, File)` → I/O source). |
| **3. Zero anaphora & demonstratives** | `점수를 정렬하고 출력한다.` / `그 결과를 저장한다.` | **Centering-Theory Discourse Stack**: Maintain `{topic, last_result, active_entities}` per block. Recover omitted mandatory slots in strict fixed order: ① `-아서/-어서` prior result → ② `-고` prior clause same-case NP → ③ explicit demonstrative (`그 결과/그 값`) → ④ paragraph topic (`은/는`) → ⑤ compile error. |
| **4. Implicit domain/possessive path** | `국어시험에서 90점` → `철수.국어시험.점수`; `학생마다 이름을` → `학생.이름` | **Schema-Guided Unique Shortest Path**: Traverse entity/attribute graph (including unit→attribute edges like `점 → 점수`). Bind iff a **unique** shortest path exists; reject 0 paths (undefined) or ≥2 paths (ambiguous). |
| **5. Structural attachment & scope** | `철수가 좋아하는 영희의 친구`; `정렬하고 출력하지 않는다`; `A이면 B이면 C한다. 아니면 D한다.` | **Off-side Indentation + Parse Forest Pruning + Zero-Guessing**: Use indentation for block/`아니면` scope; generate all valid parses via Chart/Earley parsing, prune by case-frame/schema constraints, and **reject with disambiguated rewrite suggestions** if ≥2 parses survive. |
| **6. Implicit compound action expansion** | `모든 학생들에게 햄버거를 산다` → buy + distribute | **Explicit Domain Glossary / Protocol Frames**: Only expand actions explicitly defined in project/skill Korean protocol definitions (`~에게 ~을 사려면: ...`), never via hidden heuristics. |

### 4.2 Three-Layer Hybrid Execution Model

```mermaid
flowchart LR
    subgraph L1["Layer 1: Deterministic Core (Runtime, Zero-LLM)"]
        A["Unambiguous Procedural Korean + Domain Schema"] --> B["Unique AST → Bytecode VM"]
    end
    subgraph L2["Layer 2: Compile-Time Disambiguation & Lock (Build-Time Only)"]
        C["Ambiguous / High-Context Sentence"] --> D["Disambiguation Candidates (Rules / LLM Assist)"]
        D --> E["Human/Verifier Approval → ksj.lock"]
    end
    subgraph L3["Layer 3: Explicit Non-Deterministic Effect (Sandboxed)"]
        F["Qualitative Judgment ('문체가 자연스러운지 판단한다')"] --> G["Explicit 판단한다() Effect (SecurityManager Gated)"]
    end
    E --> B
```

- **Layer 1 (Runtime Deterministic Core)**: Zero LLM calls, 100% reproducible. Typos are never auto-fixed at runtime; diagnostics surface jamo/phonetic/case-frame candidates and `kingsejong fmt --fix` converges the source file.
- **Layer 2 (Compile-Time Lockfile `ksj.lock`)**: High-context or ambiguous sentences are resolved **at build/authoring time**, hashed (SHA-256), and locked to canonical deterministic IR. Subsequent executions verify the hash and run directly on the VM at zero token cost.
- **Layer 3 (Sandboxed Qualitative Escape Hatch)**: Truly non-computable judgments are isolated behind explicit `판단한다(...)` effect calls gated by `SecurityManager`.

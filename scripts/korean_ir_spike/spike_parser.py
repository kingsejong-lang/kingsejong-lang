"""Prototype compiler spike: Controlled Procedural Korean -> KingSejong (.ksj) IR.

Implements the architecture described in docs/research/KOREAN_WORKFLOW_IR_ANALYSIS.md:
1. Literate Procedural Gate (off-side Markdown blocks, prose isolation, ```ksj escape hatch)
2. Closed-set Inflection, Unit/Quantity, Comparison-Noun & Quantifier Normalizer
3. Compound Predicate-Argument Case Frame Matcher + Domain Schema Path Resolver
4. Centering-Theory Discourse Stack (pipe -아서/-어서, sequential -고, demonstratives, topic)
5. Zero-Guessing Ambiguity Detector (attachment, negation scope, dangling-else, slot collision)
6. KSJ Lowering + Optional Workflow Trace Instrumentation + SHA-256 ksj.lock emitter
"""

from __future__ import annotations

import dataclasses
import hashlib
import json
import re
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple


@dataclasses.dataclass
class CompileResult:
    outcome: str  # COMPILED | IGNORED_PROSE | QUALITATIVE_EFFECT | AMBIGUITY_ERROR | UNKNOWN_VERB_ERROR | COMPILE_ERROR
    ksj_code: str = ""
    warnings: List[str] = dataclasses.field(default_factory=list)
    errors: List[str] = dataclasses.field(default_factory=list)
    ir_trace: List[Dict[str, Any]] = dataclasses.field(default_factory=list)
    lock_entry: Optional[Dict[str, Any]] = None


# Closed-set procedural inflection table: surface -> (verb_lemma, clause_link)
# clause_link: "FINAL" | "COND" | "SEQ_GO" | "PIPE_ASEO" | "DEF" | "RETURN"
INFLECTION_MAP: Dict[str, Tuple[str, str]] = {
    # 받다
    "받는다": ("받다", "FINAL"),
    "받는다면": ("받다", "COND"),
    "받으면": ("받다", "COND"),
    # 사다
    "산다": ("사다", "FINAL"),
    "사다": ("사다", "FINAL"),
    "사서": ("사다", "PIPE_ASEO"),
    "사고": ("사다", "SEQ_GO"),
    # 구하다
    "구한다": ("구하다", "FINAL"),
    "구하려면": ("구하다", "DEF"),
    "구해서": ("구하다", "PIPE_ASEO"),
    "구하고": ("구하다", "SEQ_GO"),
    # 정렬하다
    "정렬한다": ("정렬하다", "FINAL"),
    "정렬해서": ("정렬하다", "PIPE_ASEO"),
    "정렬하고": ("정렬하다", "SEQ_GO"),
    # 나누다
    "나눈다": ("나누다", "FINAL"),
    "나누어": ("나누다", "PIPE_ASEO"),
    "나눠": ("나누다", "PIPE_ASEO"),
    "나눠서": ("나누다", "PIPE_ASEO"),
    "나누고": ("나누다", "SEQ_GO"),
    # 더하다
    "더한다": ("더하다", "FINAL"),
    "더해서": ("더하다", "PIPE_ASEO"),
    "더하고": ("더하다", "SEQ_GO"),
    # 넣다
    "넣는다": ("넣다", "FINAL"),
    "넣고": ("넣다", "SEQ_GO"),
    "넣어서": ("넣다", "PIPE_ASEO"),
    # 읽다
    "읽는다": ("읽다", "FINAL"),
    "읽어서": ("읽다", "PIPE_ASEO"),
    "읽고": ("읽다", "SEQ_GO"),
    # 저장하다
    "저장한다": ("저장하다", "FINAL"),
    "저장하고": ("저장하다", "SEQ_GO"),
    # 삭제하다
    "삭제한다": ("삭제하다", "FINAL"),
    "삭제하고": ("삭제하다", "SEQ_GO"),
    # 출력하다
    "출력한다": ("출력하다", "FINAL"),
    "출력하고": ("출력하다", "SEQ_GO"),
    "출력하라": ("출력하다", "FINAL"),
    "출력하세요": ("출력하다", "FINAL"),
    # 돌려주다
    "돌려준다": ("돌려주다", "RETURN"),
    # 검증하다
    "검증한다": ("검증하다", "FINAL"),
    "검증하고": ("검증하다", "SEQ_GO"),
    "검증해서": ("검증하다", "PIPE_ASEO"),
    # 기록하다
    "기록한다": ("기록하다", "FINAL"),
    "기록하고": ("기록하다", "SEQ_GO"),
    # 알리다
    "알린다": ("알리다", "FINAL"),
    "알리고": ("알리다", "SEQ_GO"),
    # 변환하다 / 바꾸다
    "변환한다": ("변환하다", "FINAL"),
    "바꾼다": ("변환하다", "FINAL"),
    # 중단하다
    "중단한다": ("중단하다", "FINAL"),
    # 밀다
    "민다": ("밀다", "FINAL"),
    "밀었다": ("밀다", "FINAL"),
    # 비다
    "비었다": ("비다", "FINAL"),
    "비었으면": ("비다", "COND"),
    # 판단하다 (Layer 3 qualitative escape)
    "판단한다": ("판단하다", "FINAL"),
}

PARTICLES_2 = ("에서", "으로", "에게", "부터", "까지", "마다", "보다")
PARTICLES_1 = ("을", "를", "이", "가", "은", "는", "의", "에", "로", "와", "과")

COMP_NOUN_OP = {
    "이상": ">=",
    "이하": "<=",
    "초과": ">",
    "미만": "<",
}


def select_eul_reul(word: str) -> str:
    """Select 을/를 by Unicode Hangul final consonant (mirrors src/lexer/JosaRecognizer.h)."""
    if not word:
        return "을"
    code = ord(word[-1]) - 0xAC00
    if 0 <= code < 11172:
        return "을" if (code % 28) != 0 else "를"
    return "을"


def select_ro_euro(word: str) -> str:
    """Select 로/으로 (no final consonant or ㄹ final -> 로, else 으로)."""
    if not word:
        return "로"
    code = ord(word[-1]) - 0xAC00
    if 0 <= code < 11172:
        jong = code % 28
        return "로" if (jong == 0 or jong == 8) else "으로"
    return "로"


def strip_particle(token: str) -> Tuple[str, str]:
    """Split trailing Korean particle (2-char before 1-char), supporting quoted-string + particle (e.g. '"합격"을')."""
    if len(token) >= 2 and token[0] in ('"', "'") and token[-1] in ('"', "'"):
        return token, ""
    if token.endswith(tuple(PARTICLES_2)) and len(token) > 2:
        for p in PARTICLES_2:
            if token.endswith(p) and len(token) > len(p):
                return token[: -len(p)], p
    for p in PARTICLES_1:
        if token.endswith(p) and len(token) > len(p):
            return token[: -len(p)], p
    return token, ""


def split_eojeols(text: str) -> List[str]:
    """Tokenize into Korean eojeols while keeping quoted-string+particle and array literals intact."""
    pattern = r'\[[^\]]*\][가-힣]*|"[^"]*"[가-힣]*|\'[^\']*\'[가-힣]*|\S+'
    return re.findall(pattern, text.strip())


def parse_quantity(token: str, units: Dict[str, str]) -> Optional[Tuple[str, str]]:
    """Parse '<number><unit>' such as 5개, 90점, 30초."""
    m = re.fullmatch(r"(\d+(?:\.\d+)?)([가-힣]+)", token)
    if m and m.group(2) in units:
        return m.group(1), m.group(2)
    return None


def jamo_distance_1_candidates(unknown_word: str, known_words: List[str]) -> List[str]:
    """Find close surface/jamo edit-distance <= 1 candidates for diagnostics only (never auto-applied)."""
    def to_jamo(s: str) -> str:
        out = []
        for ch in s:
            code = ord(ch) - 0xAC00
            if 0 <= code < 11172:
                cho = code // 588
                jung = (code % 588) // 28
                jong = code % 28
                out.append(f"{cho}:{jung}:{jong}")
            else:
                out.append(ch)
        return "|".join(out)

    def levenshtein(a: List[str], b: List[str]) -> int:
        if abs(len(a) - len(b)) > 2:
            return 3
        prev = list(range(len(b) + 1))
        for i, ca in enumerate(a, 1):
            curr = [i]
            for j, cb in enumerate(b, 1):
                curr.append(min(prev[j] + 1, curr[j - 1] + 1, prev[j - 1] + (0 if ca == cb else 1)))
            prev = curr
        return prev[-1]

    u_parts = to_jamo(unknown_word).replace(":", "|").split("|")
    matches = []
    for kw in known_words:
        k_parts = to_jamo(kw).replace(":", "|").split("|")
        if levenshtein(u_parts, k_parts) <= 1:
            matches.append(kw)
    return sorted(set(matches))


class DiscourseStack:
    """Centering-theory discourse context for deterministic anaphora & ellipsis recovery."""

    def __init__(self) -> None:
        self.topic: Optional[str] = None
        self.last_result: Optional[str] = None
        self.last_patient: Optional[str] = None
        self.loop_entity: Optional[str] = None


class KoreanProceduralCompiler:
    def __init__(self, schema_path: Path, trace_workflow: bool = False) -> None:
        self.schema = json.loads(schema_path.read_text(encoding="utf-8"))
        self.entities: Dict[str, Any] = self.schema["entities"]
        self.units: Dict[str, str] = self.schema["unit_to_attr"]
        self.ambiguous_attrs: Dict[str, List[str]] = self.schema["ambiguous_attrs"]
        self.frames: List[Dict[str, Any]] = self.schema["compound_frames"]
        self.trace_workflow = trace_workflow

    # ------------------------------------------------------------------
    # Stage 1: Literate Procedural Gate
    # ------------------------------------------------------------------
    def compile_document(self, doc: str) -> CompileResult:
        lines = doc.splitlines()
        in_gate = False
        in_code_block = False
        code_lang = ""
        ksj_lines: List[str] = []
        warnings: List[str] = []
        ir_trace: List[Dict[str, Any]] = []
        discourse = DiscourseStack()
        had_qualitative = False
        proc_open = False
        block_stack: List[Tuple[int, str]] = []  # (indent_level, kind)

        i = 0
        while i < len(lines):
            raw = lines[i]
            stripped = raw.strip()
            indent = len(raw) - len(raw.lstrip(" "))

            # Code fence escape hatch (```ksj)
            if stripped.startswith("```"):
                if not in_code_block:
                    in_code_block = True
                    code_lang = stripped[3:].strip()
                else:
                    in_code_block = False
                    code_lang = ""
                i += 1
                continue

            if in_code_block:
                if code_lang == "ksj":
                    ksj_lines.append(raw)
                    ir_trace.append({"stage": "escape_hatch", "line": raw})
                i += 1
                continue

            if not stripped:
                i += 1
                continue

            # Markdown headings control the procedural gate and close any open blocks/procedures
            if stripped.startswith("#"):
                while block_stack:
                    block_stack.pop()
                    ksj_lines.append(" " * (len(block_stack) * 4 + (4 if proc_open else 0)) + "}")
                if proc_open:
                    ksj_lines.append("}")
                    proc_open = False
                heading_text = stripped.lstrip("#").strip()
                if heading_text == "절차" or heading_text.endswith("하기") or heading_text.endswith("절차"):
                    in_gate = True
                else:
                    in_gate = False
                i += 1
                continue

            # Procedure definition header: "<명사>의 <대상>을 <동사>하려면:"
            if stripped.endswith("하려면:") and in_gate:
                res = self._parse_procedure_header(stripped, discourse)
                if res.outcome != "COMPILED":
                    return res
                ksj_lines.append(res.ksj_code)
                ir_trace.extend(res.ir_trace)
                proc_open = True
                i += 1
                continue

            if not in_gate:
                # Prose outside gate: NEVER execute; optionally warn if it looks procedural
                if self._looks_like_action_sentence(stripped):
                    warnings.append(f"Out-of-gate procedural-looking prose ignored: '{stripped}'")
                i += 1
                continue

            # Strip numbered/bulleted list prefix while recording indentation
            item_match = re.match(r"^(\s*)(?:\d+\.|-)\s+(.*)$", raw)
            if not item_match:
                i += 1
                continue
            item_indent = len(item_match.group(1))
            stmt_text = item_match.group(2).strip()

            # Close indented blocks when dedenting
            while block_stack and item_indent <= block_stack[-1][0]:
                # Keep `else` attached to preceding `if` at same indent
                if stmt_text.startswith("아니면:") and block_stack[-1][1] == "if" and item_indent == block_stack[-1][0]:
                    break
                _, _ = block_stack.pop()
                ksj_lines.append(" " * (len(block_stack) * 4 + (4 if proc_open else 0)) + "}")

            base_pad = " " * (len(block_stack) * 4 + (4 if proc_open else 0))

            # Indented block header: "<cond>이면:" / "아니면:"
            if stmt_text == "아니면:":
                if not block_stack or block_stack[-1][1] != "if":
                    return CompileResult("AMBIGUITY_ERROR", errors=["Dangling '아니면:' without matching indented 'if' block."])
                block_stack.pop()
                ksj_lines.append(" " * (len(block_stack) * 4 + (4 if proc_open else 0)) + "} 아니면 {")
                block_stack.append((item_indent, "else"))
                ir_trace.append({"stage": "block_else"})
                i += 1
                continue

            if stmt_text.endswith("이면:") or stmt_text.endswith("다면:"):
                cond_text = stmt_text[:-1]
                cond_ksj, cond_err = self._parse_condition_clause(cond_text, discourse)
                if cond_err:
                    return cond_err
                ksj_lines.append(f"{base_pad}만약 ({cond_ksj}) {{")
                block_stack.append((item_indent, "if"))
                ir_trace.append({"stage": "block_if", "cond": cond_ksj})
                i += 1
                continue

            # Compile individual gated procedural sentence
            sent_res = self._compile_sentence(stmt_text, discourse, base_pad)
            if sent_res.outcome in ("AMBIGUITY_ERROR", "UNKNOWN_VERB_ERROR", "COMPILE_ERROR"):
                return sent_res
            if sent_res.outcome == "QUALITATIVE_EFFECT":
                had_qualitative = True
            ksj_lines.append(sent_res.ksj_code)
            ir_trace.extend(sent_res.ir_trace)
            warnings.extend(sent_res.warnings)
            i += 1

        # Close remaining blocks
        while block_stack:
            block_stack.pop()
            ksj_lines.append(" " * (len(block_stack) * 4 + (4 if proc_open else 0)) + "}")
        if proc_open:
            ksj_lines.append("}")

        if not ksj_lines:
            return CompileResult("IGNORED_PROSE", warnings=warnings)

        final_ksj = "\n".join(ksj_lines)
        lock_entry = {
            "schema_version": "0.1",
            "source_sha256": hashlib.sha256(doc.encode("utf-8")).hexdigest(),
            "deterministic": not had_qualitative,
            "trace_workflow": self.trace_workflow,
            "lowered_ksj": final_ksj,
        }
        return CompileResult(
            outcome="QUALITATIVE_EFFECT" if had_qualitative else "COMPILED",
            ksj_code=final_ksj,
            warnings=warnings,
            ir_trace=ir_trace,
            lock_entry=lock_entry,
        )

    def _looks_like_action_sentence(self, text: str) -> bool:
        clean = text.rstrip(".!?")
        tokens = split_eojeols(clean)
        if not tokens:
            return False
        last = tokens[-1]
        return last in INFLECTION_MAP or last.endswith("이다")

    # ------------------------------------------------------------------
    # Stage 2 & 5: Ambiguity Pre-checks (Zero-Guessing Principle)
    # ------------------------------------------------------------------
    def _check_structural_ambiguities(self, sentence: str) -> Optional[CompileResult]:
        # 1. Flat unindented nested conditional + 아니면 (dangling else)
        if len(re.findall(r"(?:이면|다면)", sentence)) >= 2 and "아니면" in sentence:
            return CompileResult(
                "AMBIGUITY_ERROR",
                errors=[
                    "Dangling '아니면' ambiguity in flat nested conditional. "
                    "Use indented numbered sub-lists to disambiguate block scope."
                ],
            )

        # 2. Adnominal relative clause before possessive NP: "X가 <동사>는 Y의 Z"
        if re.search(r"[가-힣]+(?:이|가)\s+[가-힣]+(?:는|은|ㄴ)\s+[가-힣]+의\s+[가-힣]+", sentence):
            return CompileResult(
                "AMBIGUITY_ERROR",
                errors=[
                    "Structural attachment ambiguity (adnominal clause + possessive '의'). "
                    "Split into two sentences or group explicitly."
                ],
            )

        # 3. Negation scope across -고 sequential clause: "<V1>고 <V2>지 않는다"
        if re.search(r"[가-힣]+고\s+.*지\s+않는다", sentence):
            return CompileResult(
                "AMBIGUITY_ERROR",
                errors=[
                    "Negation scope ambiguity across '-고' clause ('A하고 B하지 않는다'). "
                    "Split into separate steps to clarify whether negation scopes over both clauses."
                ],
            )

        # 4. Ambiguous schema attributes: "<Entity>의 <ambiguous_attr>"
        for amb_attr, candidates in self.ambiguous_attrs.items():
            if re.search(rf"[가-힣]+의\s+{amb_attr}(?:을|를|이|가|은|는|\b)", sentence):
                return CompileResult(
                    "AMBIGUITY_ERROR",
                    errors=[
                        f"Ambiguous attribute '{amb_attr}' has multiple schema paths: {candidates}. "
                        f"Specify one explicitly."
                    ],
                )

        return None

    # ------------------------------------------------------------------
    # Stage 3 & 4: Sentence Compilation & Lowering
    # ------------------------------------------------------------------
    def _parse_procedure_header(self, header: str, discourse: DiscourseStack) -> CompileResult:
        # Pattern: "<param>의 <object>을/를 <verb>하려면:"
        m = re.match(r"^([가-힣a-zA-Z0-9_]+)의\s+([가-힣a-zA-Z0-9_]+)(?:을|를)\s+([가-힣]+)려면:$", header)
        if not m:
            return CompileResult("COMPILE_ERROR", errors=[f"Unsupported procedure header: {header}"])
        param, obj, verb_stem = m.group(1), m.group(2), m.group(3)
        fn_name = f"{obj}_{verb_stem}기"
        discourse.topic = param
        return CompileResult(
            outcome="COMPILED",
            ksj_code=f"함수 {fn_name}({param}) {{",
            ir_trace=[{"stage": "proc_def", "name": fn_name, "param": param, "object_head": obj}],
        )

    def _compile_sentence(self, text: str, discourse: DiscourseStack, pad: str) -> CompileResult:
        amb = self._check_structural_ambiguities(text)
        if amb:
            return amb

        clean = text.strip().rstrip(".")

        # 1. Qualitative Layer 3 escape: "<clause> 판단한다"
        if clean.endswith("판단한다"):
            prompt_body = clean[: -len("판단한다")].strip()
            return CompileResult(
                outcome="QUALITATIVE_EFFECT",
                ksj_code=f'{pad}_직전결과 = 판단한다("{prompt_body}")',
                ir_trace=[{"stage": "layer3_qualitative", "query": prompt_body}],
            )

        # 2. Possession state frame: "<owner>는/은/이/가 <item>을/를 <N><unit> 가지고 있다"
        m_pos = re.match(
            r"^([가-힣a-zA-Z0-9_]+)(?:은|는|이|가)\s+([가-힣a-zA-Z0-9_]+)(?:을|를)\s+(\d+(?:\.\d+)?)([가-힣]+)\s+가지고\s+있다$",
            clean,
        )
        if m_pos:
            owner, item, num, unit = m_pos.groups()
            discourse.topic = owner
            var_name = f"{owner}_{item}"
            return CompileResult(
                outcome="COMPILED",
                ksj_code=f"{pad}{var_name} = {num}  # 단위: {unit}",
                ir_trace=[{"stage": "state_possess", "owner": owner, "item": item, "qty": num, "unit": unit}],
            )

        # 3. Until loop: "<cond> 될 때까지 <body>"
        m_until = re.match(r"^(.+?)\s+될\s+때까지\s+(.+)$", clean)
        if m_until:
            cond_ksj, cond_err = self._parse_condition_clause(m_until.group(1), discourse)
            if cond_err:
                return cond_err
            body_res = self._compile_simple_action(m_until.group(2), discourse, pad + "    ")
            if body_res.outcome != "COMPILED":
                return body_res
            code = f"{pad}동안 (!({cond_ksj})) {{\n{body_res.ksj_code}\n{pad}}}"
            return CompileResult("COMPILED", ksj_code=code, ir_trace=[{"stage": "until_loop", "cond": cond_ksj}])

        # 4. While loop: "<cond> 동안 <body>"
        m_while = re.match(r"^(.+?)\s+동안\s+(.+)$", clean)
        if m_while:
            cond_raw = re.sub(r"인$", "", m_while.group(1).strip())
            cond_ksj, cond_err = self._parse_condition_clause(cond_raw, discourse)
            if cond_err:
                return cond_err
            body_res = self._compile_simple_action(m_while.group(2), discourse, pad + "    ")
            if body_res.outcome != "COMPILED":
                return body_res
            code = f"{pad}동안 ({cond_ksj}) {{\n{body_res.ksj_code}\n{pad}}}"
            return CompileResult("COMPILED", ksj_code=code, ir_trace=[{"stage": "while_loop", "cond": cond_ksj}])

        # 5. Range loop: "<var>가 <start>부터 <end>까지 <body>"
        m_range = re.match(r"^([가-힣a-zA-Z0-9_]+)(?:이|가)\s+(\S+)부터\s+(\S+)까지\s+(.+)$", clean)
        if m_range:
            var, start, end, body = m_range.groups()
            body_res = self._compile_simple_action(body, discourse, pad + "    ")
            if body_res.outcome != "COMPILED":
                return body_res
            code = f"{pad}{var}가 {start}부터 {end}까지 {{\n{body_res.ksj_code}\n{pad}}}"
            return CompileResult("COMPILED", ksj_code=code, ir_trace=[{"stage": "range_loop", "var": var}])

        # 6. For-each loop: "<entity>마다 <body>"
        m_each = re.match(r"^([가-힣a-zA-Z0-9_]+)마다\s+(.+)$", clean)
        if m_each:
            elem, body = m_each.groups()
            coll = f"{elem}들"
            prev_loop = discourse.loop_entity
            discourse.loop_entity = elem
            body_res = self._compile_simple_action(body, discourse, pad + "    ")
            discourse.loop_entity = prev_loop
            if body_res.outcome != "COMPILED":
                return body_res
            code = f"{pad}{coll} 각각에 대해 {elem}으로 {{\n{body_res.ksj_code}\n{pad}}}"
            return CompileResult("COMPILED", ksj_code=code, ir_trace=[{"stage": "foreach_loop", "elem": elem}])

        # 7. Inline conditional: "<cond>(이면|다면|으면),? <consequence>"
        m_if = re.match(r"^(.+?(?:이라면|다면|이면|으면)),?\s+(.+)$", clean)
        if m_if:
            cond_raw, cons_raw = m_if.groups()
            cond_ksj, cond_err = self._parse_condition_clause(cond_raw, discourse)
            if cond_err:
                return cond_err
            cons_res = self._compile_simple_action(cons_raw, discourse, pad + "    ")
            if cons_res.outcome != "COMPILED":
                return cons_res
            if self.trace_workflow:
                trace_msg = f"조건 미충족: {cond_raw}"
                code = (
                    f"{pad}만약 ({cond_ksj}) {{\n"
                    f"{cons_res.ksj_code}\n"
                    f"{pad}}} 아니면 {{\n"
                    f'{pad}    출력("경고", "{trace_msg}")\n'
                    f"{pad}}}"
                )
            else:
                code = f"{pad}만약 ({cond_ksj}) {{\n{cons_res.ksj_code}\n{pad}}}"
            return CompileResult(
                "COMPILED",
                ksj_code=code,
                ir_trace=[{"stage": "conditional", "cond": cond_ksj, "trace_hook": self.trace_workflow}],
            )

        # 8. Declarative assignment: "<lhs>은/는 <rhs>이다"
        m_assign = re.match(r"^(.+?)(?:은|는)\s+(.+?)이다$", clean)
        if m_assign:
            lhs_raw, rhs_raw = m_assign.groups()
            lhs = self._resolve_lhs(lhs_raw.strip())
            rhs = self._normalize_value(rhs_raw.strip())
            discourse.topic = lhs_raw.strip().split("의")[-1].strip()
            return CompileResult(
                "COMPILED",
                ksj_code=f"{pad}{lhs} = {rhs}",
                ir_trace=[{"stage": "assign", "lhs": lhs, "rhs": rhs}],
            )

        # 9. Multi-clause chaining (-아서/-어서/-어 pipe or -고 sequential)
        return self._compile_clause_chain(clean, discourse, pad)

    def _resolve_lhs(self, lhs: str) -> str:
        m = re.match(r"^([가-힣a-zA-Z0-9_]+)의\s+([가-힣a-zA-Z0-9_]+)$", lhs)
        if m:
            return f'{m.group(1)}["{m.group(2)}"]'
        return lhs

    def _normalize_value(self, rhs: str) -> str:
        qty = parse_quantity(rhs, self.units)
        if qty:
            return qty[0]
        return rhs

    def _parse_condition_clause(self, cond_raw: str, discourse: DiscourseStack) -> Tuple[str, Optional[CompileResult]]:
        c = cond_raw.strip()
        # Case 1: Domain exam/threshold receive frame: "<agent>가 <domain>에서 <N><unit> <comp>을 받는다면/받으면"
        m_exam = re.match(
            r"^([가-힣a-zA-Z0-9_]+)(?:이|가|은|는)\s+([가-힣a-zA-Z0-9_]+)에서\s+(\d+(?:\.\d+)?)([가-힣]+)\s+(이상|이하|초과|미만)(?:을|를)?\s+(?:받는다면|받으면)$",
            c,
        )
        if m_exam:
            agent, domain, num, unit, comp = m_exam.groups()
            attr = self.units.get(unit)
            if not attr:
                return "", CompileResult("COMPILE_ERROR", errors=[f"Unknown unit '{unit}' in condition."])
            path = self._resolve_schema_path(agent, domain, attr)
            if path is None:
                return "", CompileResult("COMPILE_ERROR", errors=[f"No schema path for ({agent}, {domain}, {attr})."])
            return f"{path} {COMP_NOUN_OP[comp]} {num}", None

        # Case 2: Simple comparison: "<subj>가/이 <val> <comp>(이면|가|인)?"
        m_cmp = re.match(
            r"^([가-힣a-zA-Z0-9_]+)(?:이|가|은|는)\s+(\d+(?:\.\d+)?)(?:[가-힣]+)?\s+(이상|이하|초과|미만)(?:이면|이|가|인)?$",
            c,
        )
        if m_cmp:
            subj, num, comp = m_cmp.groups()
            return f"{subj} {COMP_NOUN_OP[comp]} {num}", None

        # Case 3: Predicate verb condition (e.g., "목록이 비었으면")
        tokens = split_eojeols(c)
        if tokens and tokens[-1] in INFLECTION_MAP:
            lemma, _ = INFLECTION_MAP[tokens[-1]]
            if lemma == "비다" and len(tokens) >= 2:
                subj, _ = strip_particle(tokens[0])
                return f"길이({subj}) == 0", None

        return "", CompileResult("COMPILE_ERROR", errors=[f"Unsupported condition clause: '{cond_raw}'"])

    def _resolve_schema_path(self, agent: str, domain: str, attr: str) -> Optional[str]:
        agent_ent = self.entities.get(agent)
        domain_ent = self.entities.get(domain)
        if agent_ent and domain in agent_ent.get("attrs", []):
            if domain_ent and attr in domain_ent.get("attrs", []):
                return f"{agent}_{domain}_{attr}"
        return None

    def _compile_clause_chain(self, clean: str, discourse: DiscourseStack, pad: str) -> CompileResult:
        tokens = split_eojeols(clean)
        # Partition tokens into clauses at verbal inflections
        clauses: List[Tuple[List[str], str, str]] = []  # (arg_tokens, verb_lemma, link)
        buf: List[str] = []
        for tok in tokens:
            if tok in INFLECTION_MAP:
                lemma, link = INFLECTION_MAP[tok]
                clauses.append((buf, lemma, link))
                buf = []
            else:
                buf.append(tok)

        if buf:
            # Remaining tokens end with an unknown verb
            unknown = buf[-1]
            candidates = jamo_distance_1_candidates(unknown, list(INFLECTION_MAP.keys()))
            hint = f" Did you mean: {candidates}?" if candidates else ""
            return CompileResult(
                "UNKNOWN_VERB_ERROR",
                errors=[f"Unknown verb '{unknown}' in '{clean}'.{hint}"],
            )

        if not clauses:
            return CompileResult("COMPILE_ERROR", errors=[f"Empty clause: '{clean}'"])

        emitted: List[str] = []
        traces: List[Dict[str, Any]] = []
        prev_link: Optional[str] = None
        for idx, (arg_tokens, lemma, link) in enumerate(clauses):
            res = self._lower_single_clause(
                arg_tokens=arg_tokens,
                lemma=lemma,
                link=link,
                prev_link=prev_link,
                discourse=discourse,
                pad=pad,
                is_last=(idx == len(clauses) - 1),
            )
            if res.outcome != "COMPILED":
                return res
            emitted.append(res.ksj_code)
            traces.extend(res.ir_trace)
            prev_link = link

        return CompileResult("COMPILED", ksj_code="\n".join(emitted), ir_trace=traces)

    def _compile_simple_action(self, text: str, discourse: DiscourseStack, pad: str) -> CompileResult:
        return self._compile_clause_chain(text.strip().rstrip("."), discourse, pad)

    def _lower_single_clause(
        self,
        arg_tokens: List[str],
        lemma: str,
        link: str,
        prev_link: Optional[str],
        discourse: DiscourseStack,
        pad: str,
        is_last: bool,
    ) -> CompileResult:
        # Group multi-word phrases: "모든 학생들에게", "그 결과를", "목록의 평균을"
        nps: List[Tuple[str, str, Optional[str]]] = []  # (expr, particle, raw_head)
        idx = 0
        while idx < len(arg_tokens):
            tok = arg_tokens[idx]
            if tok == "모든" and idx + 1 < len(arg_tokens):
                nxt_base, nxt_p = strip_particle(arg_tokens[idx + 1])
                base_clean = nxt_base[:-1] if nxt_base.endswith("들") else nxt_base
                nps.append((f"모든_{base_clean}", nxt_p, f"모든_{base_clean}"))
                idx += 2
                continue
            if tok == "그" and idx + 1 < len(arg_tokens):
                nxt_base, nxt_p = strip_particle(arg_tokens[idx + 1])
                if nxt_base in ("결과", "값", "합"):
                    nps.append(("_직전결과", nxt_p, nxt_base))
                    idx += 2
                    continue
            base, part = strip_particle(tok)
            if part == "의" and idx + 1 < len(arg_tokens):
                nxt_base, nxt_p = strip_particle(arg_tokens[idx + 1])
                # Compound object head (e.g., 목록의 평균을 -> source=목록, object_head=평균)
                nps.append((base, "의", base))
                nps.append((nxt_base, nxt_p, nxt_base))
                idx += 2
                continue
            # Implicit loop-entity attribute resolution (e.g., 학생마다 이름을 -> 학생["이름"])
            if discourse.loop_entity:
                ent = self.entities.get(discourse.loop_entity, {})
                if base in ent.get("attrs", []):
                    nps.append((f'{discourse.loop_entity}["{base}"]', part, base))
                    idx += 1
                    continue
            nps.append((base, part, base))
            idx += 1

        # Select compound frame by (verb, object_head) specificity
        obj_heads = [head for _, p, head in nps if p in ("을", "를") and head]
        matching_frames = [
            f for f in self.frames if f["verb"] == lemma and f["object_head"] in obj_heads
        ]
        if not matching_frames:
            matching_frames = [f for f in self.frames if f["verb"] == lemma and f["object_head"] == "*"]
        if not matching_frames:
            return CompileResult("COMPILE_ERROR", errors=[f"No case frame found for verb '{lemma}'."])

        frame = matching_frames[0]
        slots_def: Dict[str, List[str]] = frame.get("slots", {})
        slot_types: Dict[str, str] = frame.get("slot_types", {})
        bound: Dict[str, str] = {}
        topic_nps: List[str] = []

        # Step 1: Bind explicit case-marked NPs (track consumed tokens to forbid silent drops)
        unbound_nps: List[str] = []
        for expr, part, raw_head in nps:
            if part in ("은", "는"):
                topic_nps.append(expr)
                continue
            matched = False
            for slot_name, allowed_particles in slots_def.items():
                if part in allowed_particles and slot_name not in bound:
                    bound[slot_name] = expr
                    matched = True
                    break
            if not matched:
                # Allow compound object_head already matched by frame (e.g., '평균', '합')
                if raw_head and raw_head == frame.get("object_head"):
                    continue
                unbound_nps.append(f"{expr}{part}")

        if unbound_nps:
            return CompileResult(
                "COMPILE_ERROR",
                errors=[f"Unbound token(s) {unbound_nps} in clause for '{lemma}' (silent drops forbidden)."],
            )

        # Step 2: Topic neutralization resolution (Slot Elimination + Type Constraint)
        for topic_expr in topic_nps:
            remaining = [s for s in slots_def.keys() if s not in bound]
            topic_type = self.entities.get(topic_expr, {}).get("type")
            viable = []
            for s in remaining:
                req_type = slot_types.get(s)
                if req_type is None or topic_type is None or req_type == topic_type:
                    viable.append(s)

            # Check role collision: e.g., "철수는 영희가 민다" where both Person fit agent & patient
            if len(viable) == 1:
                # Extra guard: if topic_type equals an already-bound slot's type of same semantic class
                # and both roles have identical type constraints (symmetric Person/Person), check ambiguity
                target_slot = viable[0]
                if slot_types:
                    same_type_slots = [k for k, v in slot_types.items() if v == topic_type]
                    if len(same_type_slots) >= 2:
                        return CompileResult(
                            "AMBIGUITY_ERROR",
                            errors=[
                                f"Topic neutralization collision on '{topic_expr}은/는' for '{lemma}': "
                                f"multiple slots {same_type_slots} accept type '{topic_type}'."
                            ],
                        )
                bound[target_slot] = topic_expr
                discourse.topic = topic_expr
            elif len(viable) > 1:
                return CompileResult(
                    "AMBIGUITY_ERROR",
                    errors=[f"Topic '{topic_expr}은/는' fits multiple slots {viable} for '{lemma}'."],
                )

        # Step 3: Discourse ellipsis recovery for missing mandatory slots
        for req_slot in frame.get("required", []):
            if req_slot not in bound:
                if prev_link == "PIPE_ASEO" and discourse.last_result:
                    bound[req_slot] = discourse.last_result
                elif prev_link == "SEQ_GO" and discourse.last_patient:
                    bound[req_slot] = discourse.last_patient
                elif discourse.topic:
                    bound[req_slot] = discourse.topic
                else:
                    return CompileResult(
                        "COMPILE_ERROR",
                        errors=[f"Missing mandatory argument '{req_slot}' for '{lemma}' with empty discourse context."],
                    )

        # Update discourse state
        for patient_key in ("patient", "value", "target", "content", "dividend"):
            if patient_key in bound and bound[patient_key] != "_직전결과":
                discourse.last_patient = bound[patient_key]
                break

        # Emit KSJ according to frame kind
        kind = frame.get("kind", "call")
        if kind == "workflow_protocol":
            rendered = [f"{pad}{step.format(**bound)}" for step in frame["steps"]]
            return CompileResult("COMPILED", ksj_code="\n".join(rendered), ir_trace=[{"frame": frame["id"], "bound": bound}])

        if kind == "return":
            val = bound["value"]
            if prev_link == "PIPE_ASEO" and discourse.last_result:
                val = discourse.last_result
            return CompileResult("COMPILED", ksj_code=f"{pad}반환 {val}", ir_trace=[{"frame": frame["id"], "value": val}])

        # Default defaults for optional slots + bathim-matched josa helpers
        fmt_env = dict(bound)
        fmt_env.setdefault("dest_or_default", bound.get("dest", '"output.log"'))
        fmt_env.setdefault("recipient_or_default", bound.get("recipient", '"시스템"'))
        for k, v in list(bound.items()):
            fmt_env[f"{k}_eul"] = select_eul_reul(v)
            fmt_env[f"{k}_ro"] = select_ro_euro(v)
        expr_code = frame["call"].format(**fmt_env)

        # Capture intermediate result if chained via -아서/-어서 or produces reusable value
        if link == "PIPE_ASEO" or frame["id"] in (
            "compute_average",
            "compute_sum",
            "divide_values",
            "read_from_file",
            "verify_target",
        ):
            discourse.last_result = "_직전결과"
            return CompileResult("COMPILED", ksj_code=f"{pad}_직전결과 = {expr_code}", ir_trace=[{"frame": frame["id"], "bound": bound}])

        return CompileResult("COMPILED", ksj_code=f"{pad}{expr_code}", ir_trace=[{"frame": frame["id"], "bound": bound}])

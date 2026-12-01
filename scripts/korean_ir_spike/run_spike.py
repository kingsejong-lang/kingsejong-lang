"""Run the 45-case Korean Procedural IR spike benchmark and print empirical metrics."""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any, Dict, List

from spike_parser import KoreanProceduralCompiler


def estimate_llm_tokens(text: str) -> int:
    """Approximate BPE token count for Korean/mixed text (~1.4 chars/token for Hangul, ~4 for ASCII)."""
    ko_chars = sum(1 for c in text if "\uAC00" <= c <= "\uD7A3")
    other_chars = len(text) - ko_chars
    return int(round(ko_chars / 1.4 + other_chars / 4.0))


def main() -> None:
    base = Path(__file__).parent
    schema_path = base / "schema.json"
    corpus_path = base / "corpus.json"
    corpus: List[Dict[str, Any]] = json.loads(corpus_path.read_text(encoding="utf-8"))

    compiler = KoreanProceduralCompiler(schema_path, trace_workflow=False)
    trace_compiler = KoreanProceduralCompiler(schema_path, trace_workflow=True)

    category_stats: Dict[str, Dict[str, int]] = {}
    failures: List[Dict[str, Any]] = []

    positive_total = 0
    positive_pass = 0
    core_pos_total = 0
    core_pos_pass = 0
    ambiguity_total = 0
    ambiguity_pass = 0
    prose_total = 0
    prose_safe = 0

    for item in corpus:
        cat = item["category"]
        category_stats.setdefault(cat, {"total": 0, "pass": 0})
        category_stats[cat]["total"] += 1

        res = compiler.compile_document(item["source"])
        expected = item["expected_outcome"]
        ok = res.outcome == expected

        if ok and "expected_ksj_contains" in item:
            for needle in item["expected_ksj_contains"]:
                if needle not in res.ksj_code:
                    ok = False
                    break
        if ok and "expected_ksj_not_contains" in item:
            for forbidden in item["expected_ksj_not_contains"]:
                if forbidden in res.ksj_code:
                    ok = False
                    break

        if ok:
            category_stats[cat]["pass"] += 1
        else:
            failures.append(
                {
                    "id": item["id"],
                    "category": cat,
                    "expected": expected,
                    "actual": res.outcome,
                    "errors": res.errors,
                }
            )

        # Gate metrics
        if expected == "COMPILED":
            positive_total += 1
            if ok:
                positive_pass += 1
            if cat != "phase2_stretch_unimplemented":
                core_pos_total += 1
                if ok:
                    core_pos_pass += 1
        elif expected in ("AMBIGUITY_ERROR", "COMPILE_ERROR", "UNKNOWN_VERB_ERROR", "QUALITATIVE_EFFECT"):
            ambiguity_total += 1
            if ok:
                ambiguity_pass += 1
        elif expected == "IGNORED_PROSE":
            prose_total += 1
            if ok and not res.ksj_code.strip():
                prose_safe += 1

    print(f"=== SPIKE BENCHMARK SUMMARY ({len(corpus)} CASES) ===")
    for cat, st in category_stats.items():
        pct = 100.0 * st["pass"] / st["total"]
        print(f"  {cat:30s}: {st['pass']:2d}/{st['total']:2d} ({pct:5.1f}%)")

    core_pct = 100.0 * core_pos_pass / core_pos_total
    pos_pct = 100.0 * positive_pass / positive_total
    amb_pct = 100.0 * ambiguity_pass / ambiguity_total
    prose_pct = 100.0 * prose_safe / prose_total

    print("\n=== PRE-DECLARED GO/NO-GO GATES ===")
    print(f"  Core procedural coverage    (>=85%): {core_pos_pass}/{core_pos_total} ({core_pct:.1f}%) -> {'PASS' if core_pct >= 85 else 'FAIL'}")
    print(f"  All procedural + stretch    (>=85%): {positive_pass}/{positive_total} ({pos_pct:.1f}%) -> {'PASS' if pos_pct >= 85 else 'FAIL'}")
    print(f"  Ambiguity/bounds detection  (>=90%): {ambiguity_pass}/{ambiguity_total} ({amb_pct:.1f}%) -> {'PASS' if amb_pct >= 90 else 'FAIL'}")
    print(f"  Prose zero-false-execution  (=100%): {prose_safe}/{prose_total} ({prose_pct:.1f}%) -> {'PASS' if prose_pct == 100 else 'FAIL'}")

    if failures:
        print("\n=== FAILURES ===")
        for f in failures:
            print(" ", json.dumps(f, ensure_ascii=False))

    # Trace User Examples 1 & 2 (with --trace-workflow enabled)
    print("\n=== USER EXAMPLE TRACES (--trace-workflow) ===")
    for ex_id in ("A01", "B01"):
        ex = next(x for x in corpus if x["id"] == ex_id)
        tr = trace_compiler.compile_document(ex["source"])
        print(f"\n[{ex_id}] Source:\n{ex['source']}")
        print(f"[{ex_id}] Lowered KSJ:\n{tr.ksj_code}")

    # Token savings simulation on a multi-step Korean skill document across N runs
    skill_doc = (
        "# 시험 보상 워크플로우\n"
        "이 문서는 시험 결과에 따라 보상을 자동 지급하는 스킬이다. 오래된 파일을 삭제한다.\n\n"
        "## 절차\n"
        "1. 철수는 사과를 5개 가지고 있다.\n"
        "2. 철수가 국어시험에서 90점 이상을 받는다면, 모든 학생들에게 햄버거를 산다.\n"
        "3. 보고서를 검증한다.\n"
        "4. 그 결과를 로그파일에 저장한다.\n"
        "5. 관리자에게 \"완료\"를 알린다.\n"
    )
    compiled_skill = trace_compiler.compile_document(skill_doc)
    lock_path = base / "sample_workflow.ksj.lock"
    lock_path.write_text(json.dumps(compiled_skill.lock_entry, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    # Compare 100 executions: LLM re-reading skill prompt + tool-call loop vs compile-once deterministic VM
    prompt_tokens = estimate_llm_tokens(skill_doc)
    llm_per_run = prompt_tokens + 220  # prompt + reasoning/tool-call output overhead per step
    runs = 100
    llm_total_tokens = llm_per_run * runs
    vm_total_tokens = 0  # Layer 1 deterministic execution uses 0 runtime LLM tokens
    print("\n=== COMPILE-ONCE VS LLM-STEP TOKEN COMPARISON (100 RUNS) ===")
    print(f"  Skill doc UTF-8 bytes      : {len(skill_doc.encode('utf-8'))} B (~{prompt_tokens} prompt tokens)")
    print(f"  Lowered KSJ UTF-8 bytes    : {len(compiled_skill.ksj_code.encode('utf-8'))} B")
    print(f"  Lockfile written           : {lock_path.name} (sha256={compiled_skill.lock_entry['source_sha256'][:12]}...)")
    print(f"  LLM per-run execution      : ~{llm_total_tokens:,} tokens across {runs} runs")
    print(f"  Compiled KSJ VM execution  : {vm_total_tokens} runtime LLM tokens (100% reduction on deterministic steps)")


if __name__ == "__main__":
    main()

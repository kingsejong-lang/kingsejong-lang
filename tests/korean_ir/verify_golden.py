#!/usr/bin/env python3
"""워크플로우 문서의 하향 결과와 실행 결과를 골든 파일과 비교한다.

문서는 세 묶음이다.
  corpus          scripts/korean_ir_spike/corpus.json 의 문장
  fixtures        tests/korean_ir/fixtures/*.md (하향만 보고 실행하지 않는다)
  generalization  tests/korean_ir/generalization.json 의 문장. 결과를 보기 전에 정한 기대값(expect)이 있다

골든(tests/korean_ir/golden/<묶음>/<ID>.txt)은 옳은 결과가 아니라 지금의 결과다. 새 문장의
status 줄이 기대값과 견준 상태를 말해 준다. 나아진 결과도 골든과 다르면 실패하므로, 컴파일러를
고친 사람이 --update 로 갱신하고 그 차이를 함께 커밋한다. expect 는 결과에 맞춰 고치지 않는다.

    python3 tests/korean_ir/verify_golden.py --interpreter build/bin/kingsejong
    python3 tests/korean_ir/verify_golden.py --interpreter build/bin/kingsejong --update   # 골든 다시 생성

종료 코드: 골든과 다르거나, 코퍼스의 종류가 expected_outcome 과 다르거나, 평가기와 --vm 의
결과가 다르면 1. --update 는 골든을 쓰고 0. 실행 파일이나 입력 파일이 없거나 한 묶음 안에서
문서 ID 가 겹치면 아무것도 실행하지 않고 2.
명령이 신호로 끝나거나, 시간 안에 끝나지 않거나, sanitizer 보고(누수 포함)를 남기면 --update 여도
골든을 쓰지 않고 1. 골든에는 run: fail 만 남아, 전에도 실패하던 문서가 죽거나 누수를 내게 바뀐
것을 알 수 없다.
"""
from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import tempfile
from collections import Counter
from pathlib import Path
from typing import Any, NamedTuple

REPO_ROOT = Path(__file__).resolve().parents[2]
TEST_DIR = Path(__file__).resolve().parent
GOLDEN_DIR = TEST_DIR / "golden"

GROUPS = ("corpus", "fixtures", "generalization")
STATUSES = ("pass", "correct-reject", "wrong-accept-silent", "wrong-accept-fail", "wrong-reject")

ANSI_COLOR = re.compile(r"\x1b\[[0-9;]*m")
ERROR_KIND = re.compile(r"COMPILE_ERROR|UNKNOWN_VERB_ERROR|AMBIGUITY_ERROR")
SANITIZER_REPORT = re.compile(r"ERROR: AddressSanitizer|ERROR: LeakSanitizer|runtime error: ")

# 실행 시간은 --max-time 이 막는다. 이 값은 컴파일러가 멈추지 않을 때를 위한 것이다
PROCESS_TIMEOUT_SECONDS = 60


class Case(NamedTuple):
    """문서 하나. spec 은 코퍼스나 새 문장의 JSON 원소이고 픽스처에는 없다."""

    group: str
    id: str
    source: str
    spec: dict[str, Any] | None

    @property
    def name(self) -> str:
        return f"{self.group}/{self.id}"


class Observation(NamedTuple):
    """실행 파일이 문서 하나에 대해 한 일. 실행하지 않은 문서의 run, vm, stdout 은 skip 이다."""

    outcome: str
    ksj: str
    run: str = "skip"
    vm: str = "skip"
    stdout: str = "skip\n"


class AbnormalExit(Exception):
    """명령이 정상적으로 끝나지 않았다. 골든과 비교할 결과가 없다."""


class Workflow:
    """`kingsejong workflow` 를 문서마다 빈 임시 폴더에서 돌린다."""

    def __init__(self, interpreter: Path, schema: Path) -> None:
        # 작업 폴더를 옮겨 실행하므로 상대 경로를 그대로 쓸 수 없다
        self._command = [str(interpreter.resolve()), "workflow", "--schema", str(schema.resolve())]

    def _run(self, source: str, *flags: str) -> tuple[int, str, str]:
        with tempfile.TemporaryDirectory(prefix="ksj_golden_") as folder:
            Path(folder, "w.md").write_bytes(source.encode("utf-8"))
            try:
                proc = subprocess.run(
                    [*self._command, *flags, "w.md"],
                    cwd=folder,
                    stdin=subprocess.DEVNULL,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                    timeout=PROCESS_TIMEOUT_SECONDS,
                )
            except subprocess.TimeoutExpired:
                raise AbnormalExit(f"{PROCESS_TIMEOUT_SECONDS}초 안에 끝나지 않음") from None
        stderr = ANSI_COLOR.sub("", proc.stderr)
        # 신호로 죽으면 파이썬은 음수를, 셸과 Windows 는 128 이상을 돌려준다
        if proc.returncode < 0 or proc.returncode >= 128:
            raise AbnormalExit(f"종료 코드 {proc.returncode}")
        if found := SANITIZER_REPORT.search(stderr):
            raise AbnormalExit(found[0].rstrip(": "))
        return proc.returncode, proc.stdout, stderr

    def observe(self, case: Case) -> Observation:
        code, ksj, stderr = self._run(case.source, "--emit-ksj")
        outcome = classify(code, ksj, stderr)
        if case.group == "fixtures" or outcome != "COMPILED":
            return Observation(outcome, ksj)

        evaluator = self._run(case.source, "--max-time", "5")[:2]
        vm = self._run(case.source, "--max-time", "5", "--vm")[:2]
        return Observation(
            outcome,
            ksj,
            run="ok" if evaluator[0] == 0 else "fail",
            vm="same" if vm == evaluator else "differs",
            stdout=evaluator[1],
        )


def classify(code: int, ksj: str, stderr: str) -> str:
    """--emit-ksj 의 결과를 코퍼스의 expected_outcome 과 같은 이름으로 나눈다."""
    if code == 0:
        return "COMPILED" if ksj.strip() else "IGNORED_PROSE"
    if "비결정적 판단" in stderr:
        return "QUALITATIVE_EFFECT"
    kind = ERROR_KIND.search(stderr)
    return kind[0] if kind else "OTHER"


def judge(expect: str | list[str], seen: Observation) -> str:
    """새 문장의 결과를 기대값과 견주어 STATUSES 가운데 하나로 정한다."""
    if seen.outcome == "IGNORED_PROSE":
        return "wrong-accept-silent"  # 거부하지 않고 말없이 버렸다
    if seen.outcome != "COMPILED":
        return "correct-reject" if expect in ("REJECT", "BLOCK") else "wrong-reject"
    if expect == "BLOCK":
        # 막지 못했으면 실행이 나중에 실패했더라도 조용히 틀린 것이다
        return "pass" if seen.run == "fail" and not seen.stdout else "wrong-accept-silent"
    if seen.run == "fail":
        return "wrong-accept-fail"
    if expect != "REJECT" and seen.stdout.removesuffix("\n") in expect:
        return "pass"
    return "wrong-accept-silent"


def render(seen: Observation, status: str | None) -> str:
    """골든 파일의 내용. 오류 문구는 넣지 않는다. 문구를 다듬을 때마다 골든이 바뀌기 때문이다."""
    lines = [f"outcome: {seen.outcome}", f"run: {seen.run}", f"vm: {seen.vm}"]
    if status:
        lines.append(f"status: {status}")
    return "\n".join(lines) + f"\n--- ksj\n{seen.ksj}--- stdout\n{seen.stdout}"


def load_cases(corpus_path: Path) -> list[Case]:
    corpus = json.loads(corpus_path.read_text(encoding="utf-8"))
    sentences = json.loads((TEST_DIR / "generalization.json").read_text(encoding="utf-8"))
    return [
        *(Case("corpus", item["id"], item["source"], item) for item in corpus),
        *(
            Case("fixtures", path.stem, path.read_text(encoding="utf-8"), None)
            for path in sorted((TEST_DIR / "fixtures").glob("*.md"))
        ),
        *(
            Case("generalization", item["id"], f"## 절차\n{item['setup']}1. {item['source']}\n", item)
            for item in sentences
        ),
    ]


def sync_golden(rendered: dict[str, str], update: bool) -> list[str]:
    """골든과 다른 문서의 이름을 돌려준다. 문서가 없어진 골든도 다른 것으로 센다."""
    existing = {f"{group}/{path.stem}": path for group in GROUPS for path in (GOLDEN_DIR / group).glob("*.txt")}
    changed: list[str] = []
    for name, text in rendered.items():
        path = existing.pop(name, None)
        if path and path.read_text(encoding="utf-8") == text:
            continue
        changed.append(name)
        if update:
            path = GOLDEN_DIR / f"{name}.txt"
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode("utf-8"))
    for name, path in sorted(existing.items()):
        changed.append(name)
        if update:
            path.unlink()
    return changed


def report(label: str, counts: dict[str, int], names: list[str]) -> None:
    fields = [f"{key}={value}" for key, value in counts.items()]
    print(f"{label}:", *fields, *([",".join(names)] if names else []))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--interpreter", required=True, type=Path)
    ap.add_argument("--update", action="store_true", help="골든을 지금 결과로 다시 쓴다")
    ap.add_argument("--schema", type=Path, default=REPO_ROOT / "stdlib/korean_ir/schema.json")
    ap.add_argument("--corpus", type=Path, default=REPO_ROOT / "scripts/korean_ir_spike/corpus.json")
    args = ap.parse_args()

    for path in (args.interpreter, args.schema, args.corpus):
        if not path.is_file():
            print(f"파일이 없습니다: {path}", file=sys.stderr)
            return 2

    cases = load_cases(args.corpus)
    # 골든은 이름으로 찾으므로 이름이 같은 문서가 둘이면 하나가 말없이 비교에서 빠진다
    duplicates = [name for name, count in Counter(case.name for case in cases).items() if count > 1]
    if duplicates:
        for name in duplicates:
            print(f"ID 가 겹칩니다: {name}", file=sys.stderr)
        return 2

    workflow = Workflow(args.interpreter, args.schema)
    rendered: dict[str, str] = {}
    statuses: Counter[str] = Counter()
    compiled = run_ok = 0
    mismatched: list[str] = []
    vm_differs: list[str] = []
    abnormal = False

    for case in cases:
        try:
            seen = workflow.observe(case)
        except AbnormalExit as reason:
            print(f"비정상 종료: {case.name} ({reason})", file=sys.stderr)
            abnormal = True
            continue
        status = None
        if case.group == "corpus":
            compiled += seen.outcome == "COMPILED"
            run_ok += seen.run == "ok"
            if seen.outcome != case.spec["expected_outcome"]:
                mismatched.append(case.name)
        elif case.group == "generalization":
            status = judge(case.spec["expect"], seen)
            statuses[status] += 1
        if seen.vm == "differs":
            vm_differs.append(case.name)
        rendered[case.name] = render(seen, status)

    if abnormal:
        return 1

    changed = sync_golden(rendered, args.update)

    groups = Counter(case.group for case in cases)
    report("cases", {group: groups[group] for group in GROUPS}, [])
    report(
        "corpus",
        {"outcome_mismatch": len(mismatched), "compiled": compiled, "run_ok": run_ok},
        mismatched,
    )
    report("generalization", {status: statuses[status] for status in STATUSES}, [])
    report("parity", {"vm_differs": len(vm_differs)}, vm_differs)
    report("golden", {"changed": len(changed)}, changed)
    return 0 if args.update else int(bool(changed or mismatched or vm_differs))


if __name__ == "__main__":
    raise SystemExit(main())

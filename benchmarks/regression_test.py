#!/usr/bin/env python3
"""두 실행 파일의 속도를 같은 컴퓨터에서 번갈아 재고, 느려졌으면 실패한다.

    python3 benchmarks/regression_test.py --base <기준 실행 파일> --head <바뀐 실행 파일>

benchmarks/regression/*.ksj 를 평가기와 --vm 으로 실행해 CPU 시간의 중앙값을 비교한다. 이름이
이름.ast.ksj 면 평가기만, 이름.vm.ksj 면 VM 만 잰다. 변경 쪽의 종료 코드가 0 이 아니거나 출력이
기준과 달라도 실패다.

종료 코드: 0 모두 통과, 1 느려지거나 실패한 항목이 있음, 2 비교하지 못함(인자, 프로그램, 기준 실행 파일)
"""
from __future__ import annotations

import argparse
import os
import signal
import statistics
import subprocess
import sys
import tempfile
import threading
import unicodedata
from pathlib import Path
from typing import NamedTuple

ENGINES = {"ast": ("평가기", []), "vm": ("vm", ["--vm"])}
TIMEOUT = 60.0  # 실행 한 번의 벽시계 제한(초). 프로그램은 0.2초 안팎이므로 멈춘 실행 파일만 걸린다.


class Run(NamedTuple):
    code: int | None  # 제한 시간을 넘겨 멈췄으면 None
    output: bytes
    seconds: float


class Verdict(NamedTuple):
    status: str  # 통과, 실패, 건너뜀
    detail: str
    ratio: float | None = None
    base_failures: int = 0  # 비교에서 뺀 기준 쪽의 실패한 실행 수


def run(command: list[str]) -> Run:
    """한 번 실행하고 그 프로세스가 쓴 사용자+시스템 CPU 시간을 잰다."""
    # 파이프로 받으면 손자 프로세스가 붙잡고 있을 때 읽기가 끝나지 않으므로 파일로 받는다
    with tempfile.TemporaryFile() as output:
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=output, stderr=subprocess.DEVNULL)
        stopped = threading.Event()

        def stop() -> None:
            stopped.set()
            os.kill(process.pid, signal.SIGKILL)  # Popen.kill() 은 끝난 자식을 먼저 거둬 wait4 를 실패하게 할 수 있다

        timer = threading.Timer(TIMEOUT, stop)
        timer.start()
        _, status, usage = os.wait4(process.pid, 0)
        timer.cancel()
        # wait4 로 이미 거뒀다는 것을 Popen 에 알린다
        process.returncode = os.waitstatus_to_exitcode(status)
        output.seek(0)
        code = None if stopped.is_set() else process.returncode
        return Run(code, output.read(), usage.ru_utime + usage.ru_stime)


def failure(side: str, runs: list[Run]) -> str | None:
    """한쪽 실행 파일의 실행 가운데 실패한 것이 있으면 그 이유."""
    for code, _, _ in runs:
        if code is None:
            return f"{side} 실행 파일이 {TIMEOUT:g}초 안에 끝나지 않았습니다"
        if code != 0:
            return f"{side} 실행 파일이 종료 코드 {code} 로 끝났습니다"
    return None


def measure(base: list[str], head: list[str], runs: int) -> Verdict:
    """두 명령을 번갈아 runs 번씩 실행해 비율을 구한다. 순서는 매번 뒤집는다."""
    base_runs: list[Run] = []
    head_runs: list[Run] = []
    for i in range(runs):
        pair = [(base, base_runs), (head, head_runs)]
        for command, results in pair if i % 2 == 0 else reversed(pair):
            results.append(run(command))
        if failure("변경", head_runs):
            break

    # 둘 다 실패하면 변경 쪽의 실패가 먼저다
    if reason := failure("변경", head_runs):
        return Verdict("실패", reason)
    if len({r.output for r in head_runs}) > 1:
        return Verdict("실패", "변경 실행 파일의 출력이 실행마다 다릅니다")
    # 기준 쪽은 한 번도 성공하지 못했을 때만 건너뛴다. 가끔 실패하는 동안 들어온 회귀를 놓치지 않기 위해서다.
    passed = [r for r in base_runs if r.code == 0]
    failures = len(base_runs) - len(passed)
    if not passed:
        return Verdict("건너뜀", failure("기준", base_runs), base_failures=failures)
    if {r.output for r in passed} != {head_runs[0].output}:
        return Verdict("실패", "두 실행 파일의 출력이 다릅니다", base_failures=failures)

    before = statistics.median(r.seconds for r in passed)
    after = statistics.median(r.seconds for r in head_runs)
    if before <= 0:
        return Verdict("실패", "기준 실행 파일의 CPU 시간이 0 이라 비교할 수 없습니다", base_failures=failures)
    return Verdict("통과", f"{before * 1000:.1f}ms -> {after * 1000:.1f}ms", after / before, failures)


def compare(base: list[str], head: list[str], runs: int, max_ratio: float) -> Verdict:
    """선을 넘으면 두 배의 횟수로 한 번만 더 재고, 두 번 모두 넘을 때만 회귀로 본다."""
    first = measure(base, head, runs)
    if first.ratio is None or first.ratio <= max_ratio:
        return first
    second = measure(base, head, runs * 2)
    # 다시 잰 비율이 없으면(기준 쪽이 이번에는 모두 실패한 경우도) 처음에 넘은 선을 물릴 근거가 없다
    status = "통과" if second.ratio is not None and second.ratio <= max_ratio else "실패"
    return Verdict(status, f"{second.detail}  (처음 {first.ratio:.2f}배)", second.ratio,
                   first.base_failures + second.base_failures)


def pad(text: str, width: int) -> str:
    """한글을 두 칸으로 세어 오른쪽을 채운다."""
    used = sum(2 if unicodedata.east_asian_width(c) in "WF" else 1 for c in text)
    return text + " " * max(width - used, 1)


def find_items(cases: Path) -> list[tuple[str, Path, list[str]]]:
    """폴더의 *.ksj 를 (항목 이름, 파일, 엔진 플래그) 로 펼친다."""
    items = []
    for program in sorted(cases.glob("*.ksj")):
        name, dot, engine = program.stem.rpartition(".")
        only = dot and engine in ENGINES
        for key, (label, flags) in ENGINES.items():
            if not only or key == engine:
                items.append((f"{name if only else program.stem} ({label})", program, flags))
    return items


def executable(text: str) -> str:
    path = os.path.abspath(text)
    if not (os.path.isfile(path) and os.access(path, os.X_OK)):
        raise argparse.ArgumentTypeError(f"실행 파일이 없습니다: {text}")
    return path


def positive(kind):
    def parse(text: str):
        value = kind(text)
        if not 0 < value < float("inf"):  # nan 도 걸린다
            raise ValueError(text)
        return value
    parse.__name__ = kind.__name__
    return parse


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--base", required=True, type=executable, help="기준 커밋의 실행 파일")
    ap.add_argument("--head", required=True, type=executable, help="바뀐 실행 파일")
    ap.add_argument("--cases", type=Path, default=Path(__file__).resolve().parent / "regression",
                    help="프로그램 폴더 (기본: benchmarks/regression)")
    ap.add_argument("--max-ratio", type=positive(float), default=1.10,
                    help="변경/기준 CPU 시간이 이 배율을 넘으면 회귀 (기본: 1.10)")
    ap.add_argument("--runs", type=positive(int), default=11, help="항목마다 양쪽을 실행하는 횟수 (기본: 11)")
    args = ap.parse_args(argv)

    if not hasattr(os, "wait4"):
        print("에러: 이 운영체제에는 자식 프로세스의 CPU 시간을 재는 os.wait4 가 없습니다", file=sys.stderr)
        return 2
    items = find_items(args.cases)
    if not items:
        print(f"에러: 프로그램이 없습니다: {args.cases}/*.ksj", file=sys.stderr)
        return 2

    lines: list[str] = []

    def report(line: str, stream=sys.stdout) -> None:
        print(line, file=stream, flush=True)
        lines.append(line)

    statuses = []
    for name, program, flags in items:
        verdict = compare([args.base, *flags, str(program)], [args.head, *flags, str(program)],
                          args.runs, args.max_ratio)
        ratio = "-" if verdict.ratio is None else f"{verdict.ratio:.2f}배"
        detail = verdict.detail
        if verdict.base_failures and verdict.status != "건너뜀":
            detail += f"  (기준 쪽 {verdict.base_failures}번 실패)"
        report(f"{pad(verdict.status, 6)}{pad(name, 22)}{pad(ratio, 8)}{detail}")
        statuses.append(verdict.status)

    failed, skipped = statuses.count("실패"), statuses.count("건너뜀")
    if failed:
        report(f"느려지거나 실패한 항목 {failed}개 (기준 {args.max_ratio:.2f}배)")
    elif skipped == len(statuses):
        report("에러: 비교한 항목이 없습니다", sys.stderr)
    else:
        report(f"통과 {len(statuses) - skipped}개, 건너뜀 {skipped}개 (기준 {args.max_ratio:.2f}배)")

    if summary := os.environ.get("GITHUB_STEP_SUMMARY"):
        with open(summary, "a", encoding="utf-8") as f:
            f.write("\n".join(["### 성능 비교", "", "```text", *lines, "```", ""]))
    return 1 if failed else 2 if skipped == len(statuses) else 0


if __name__ == "__main__":
    sys.exit(main())

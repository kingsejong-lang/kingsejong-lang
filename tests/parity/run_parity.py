#!/usr/bin/env python3
"""같은 프로그램을 평가기와 --vm 으로 돌려 표준 출력, 표준 오류, 종료 코드를 통째로 비교한다.

    python3 tests/parity/run_parity.py --interpreter build/bin/kingsejong --programs tests/parity/programs

프로그램 폴더에 두는 파일은 다음과 같다.

    <이름>.ksj     프로그램. 한 주제만 담는다
    <이름>.out     올바른 표준 출력 (필수)
    <이름>.err     올바른 표준 오류. 오류(종료 코드 1)로 끝나는 프로그램에만 둔다
    <이름>.known   두 실행기가 지금 다른 이유 한 줄. 차이를 고치면 지운다. 그동안에도 한쪽의 표준 출력은
                   .out 과 같아야 한다. 아니면 적힌 이유와 다른 회귀까지 덮는다
    modules/       프로그램이 가져오는 모듈

두 실행기가 함께 틀려도 드러나도록 서로 비교한 뒤에 기대 결과와도 비교한다. `\\r\\n` 을 `\\n` 으로 바꾸는 것
말고는 아무것도 고르게 만들지 않는다. 줄·열 번호나 호출 스택의 차이도 차이다.

종료 코드는 실패가 있으면 1, 실행 파일이나 프로그램이 없으면 2, 아니면 0 이다.
CMake 가 ctest 항목(parity)으로 등록한다. 판정 자체는 test_run_parity.py 가 확인한다.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from itertools import zip_longest
from pathlib import Path
from typing import NamedTuple

ENGINES = {"평가기": [], "--vm": ["--vm"]}
SHOWN_LINES = 20
# Linux 의 sanitizer 는 종료 코드 1로 끝나 보통 오류처럼 보이므로 표준 오류의 글로 가려낸다. 누수 보고는 넣지 않는다
SANITIZER_REPORTS = ("ERROR: AddressSanitizer", "runtime error: ")


class Result(NamedTuple):
    code: int
    out: str
    err: str


PARTS = {"종료 코드": "code", "표준 출력": "out", "표준 오류": "err"}


def decode(data: bytes) -> str:
    # UTF-8 이 아닌 바이트를 U+FFFD 하나로 뭉개면 서로 다른 출력이 같아 보인다
    return data.decode("utf-8", errors="backslashreplace").replace("\r\n", "\n")


def read(path: Path) -> str:
    return decode(path.read_bytes())


def run(command: list[str], flags: list[str], program: Path, timeout: float) -> Result | None:
    """새 임시 폴더에서 프로그램을 한 번 돌린다. 시간을 넘기면 None."""
    with tempfile.TemporaryDirectory() as folder:
        shutil.copy(program, folder)
        modules = program.parent / "modules"
        if modules.is_dir():
            shutil.copytree(modules, Path(folder) / "modules")
        try:
            # 파일 이름만 넘겨 메시지에 임시 경로가 들어가지 않게 한다
            proc = subprocess.run([*command, *flags, program.name], cwd=folder, timeout=timeout,
                                  stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        except subprocess.TimeoutExpired:
            return None
    return Result(proc.returncode, decode(proc.stdout), decode(proc.stderr))


def different_parts(a: Result, b: Result) -> list[str]:
    return [part for part, field in PARTS.items() if getattr(a, field) != getattr(b, field)]


def show(parts: list[str], results: dict[str, Result]) -> list[str]:
    """다른 것마다 결과들의 앞 20줄을 나란히 보여 준다."""
    shown = []
    for part in parts:
        values = {who: getattr(result, PARTS[part]) for who, result in results.items()}
        if part == "종료 코드":
            shown.append(f"  {part}: " + ", ".join(f"{who} {code}" for who, code in values.items()))
            continue
        lines = {who: text.split("\n") for who, text in values.items()}
        first = next(i for i, row in enumerate(zip_longest(*lines.values()), 1) if len(set(row)) > 1)
        shown.append(f"  {part}: 처음 다른 줄 {first}")
        for who, text in lines.items():
            shown.append(f"    [{who}]")
            shown += [f"      {line}" for line in text[:SHOWN_LINES]]
            if len(text) > SHOWN_LINES:
                shown.append(f"      ... ({len(text) - SHOWN_LINES}줄 더)")
    return shown


def judge(command: list[str], program: Path, timeout: float) -> tuple[str, str, list[str]]:
    """프로그램 하나를 판정해 (같음 | 알려진 차이 | 실패, 한 줄 설명, 자세한 내용) 을 돌려준다."""
    out_file, err_file, known_file = (program.with_suffix(suffix) for suffix in (".out", ".err", ".known"))
    if not program.is_file():
        return "실패", f"{program.name} 가 없음", []
    if not out_file.is_file():
        return "실패", f"{out_file.name} 이 없음", []
    reason = read(known_file).strip() if known_file.is_file() else None
    if reason == "":
        return "실패", f"{known_file.name} 에 이유가 없음", []

    results: dict[str, Result] = {}
    broken = []
    reports = []
    for who, flags in ENGINES.items():
        result = run(command, flags, program, timeout)
        if result is None:
            broken.append(f"시간 초과 ({who})")
            continue
        found = [line for line in result.err.split("\n") if any(report in line for report in SANITIZER_REPORTS)]
        if result.code < 0 or result.code >= 128 or found:
            broken.append(f"비정상 종료 {result.code} ({who})")
            reports += [f"  [{who}] {line}" for line in found[:SHOWN_LINES]]
        else:
            results[who] = result
    if broken:
        return "실패", ", ".join(broken), reports

    expected = Result(1, read(out_file), read(err_file)) if err_file.is_file() else Result(0, read(out_file), "")
    evaluator, vm = results.values()
    differences = different_parts(evaluator, vm)
    if differences:
        if reason is not None and expected.out not in (evaluator.out, vm.out):
            others = [part for part in differences if part != "표준 출력"]
            return ("실패", "두 실행기 모두 기대 출력과 다름",
                    show(["표준 출력"], {"기대": expected, **results}) + show(others, results))
        if reason is not None:
            return "알려진 차이", reason, []
        return "실패", ", ".join(differences), show(differences, results)

    differences = different_parts(expected, evaluator)
    if differences:
        return ("실패", f"기대 출력과 다름 ({', '.join(differences)})",
                show(differences, {"기대": expected, "실제": evaluator}))
    if reason is not None:
        return "실패", f"이제 같다. {known_file.name} 을 지우세요", []
    return "같음", "", []


def compare(command: list[str], programs: Path, timeout: float = 60.0, verbose: bool = False) -> int:
    """폴더의 프로그램을 모두 판정해 결과를 찍고 종료 코드를 돌려준다. command 는 실행기를 부르는 앞부분이다."""
    counts = {"같음": 0, "알려진 차이": 0, "실패": 0}
    # .ksj 가 없는 기대 결과나 .known 은 아무것도 확인하지 않으므로 함께 판정한다
    names = {path.stem for path in programs.iterdir() if path.suffix in (".ksj", ".out", ".err", ".known")}
    for program in (programs / f"{name}.ksj" for name in sorted(names)):
        verdict, summary, details = judge(command, program, timeout)
        counts[verdict] += 1
        if verdict == "실패" or (verdict == "알려진 차이" and verbose):
            print("\n".join([f"{verdict} {program.stem}: {summary}", *details]))
    print(f"프로그램 {sum(counts.values())}: " + ", ".join(f"{name} {count}" for name, count in counts.items()))
    return 1 if counts["실패"] else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--interpreter", required=True, type=Path)
    parser.add_argument("--programs", required=True, type=Path)
    parser.add_argument("--timeout", type=float, default=60.0, help="한 번 실행하는 시간의 한도 (초)")
    parser.add_argument("-v", "--verbose", action="store_true", help="알려진 차이의 이름과 이유도 찍는다")
    args = parser.parse_args(argv)

    if not args.interpreter.is_file():
        print(f"실행 파일이 없습니다: {args.interpreter}", file=sys.stderr)
        return 2
    if not os.access(args.interpreter, os.X_OK):
        print(f"실행 권한이 없습니다: {args.interpreter}", file=sys.stderr)
        return 2
    if not any(args.programs.glob("*.ksj")):
        print(f"프로그램이 없습니다: {args.programs}", file=sys.stderr)
        return 2
    # 실행할 때 임시 폴더로 옮겨 가므로 절대 경로로 바꾼다
    return compare([os.path.abspath(args.interpreter)], args.programs, args.timeout, args.verbose)


if __name__ == "__main__":
    # Windows 콘솔의 기본 인코딩은 한글이나 오류 메시지의 기호를 찍지 못한다
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
    raise SystemExit(main())

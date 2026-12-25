#!/usr/bin/env python3
"""표준 라이브러리의 모듈 시험(tests/stdlib/modules/*_test.ksj)을 평가기와 --vm 으로 돌리고,
어느 시험도 부르지 않는 공개 함수가 있는지 본다.

    python3 tests/stdlib/run_module_tests.py --binary build/bin/kingsejong
    python3 tests/stdlib/run_module_tests.py --binary build/bin/kingsejong --only array --only math
    python3 tests/stdlib/run_module_tests.py --binary build/bin/kingsejong --skip db   # SQLite 없는 빌드

실행마다 새 임시 폴더에 시험 파일과 이 저장소의 stdlib/ 를 복사해 거기서 돌린다. 그래서 --binary 가 다른 저장소의
것이어도 이 저장소의 모듈을 시험하고, 시험이 만드는 파일은 저장소에 남지 않는다.

통과하려면 종료 코드가 0, 표준 출력의 마지막 줄이 ok, 표준 오류가 비어 있고, 두 실행기의 표준 출력이 같아야 한다.
화면에 찍는 함수는 시험 파일에 기대 출력을 "#> " 로 시작하는 줄로 적는다. 그 줄이 있으면 표준 출력은 그 줄들과
ok 뿐이어야 한다.

시험이 부르지 않는 함수는 tests/stdlib/uncalled.txt 에 "모듈 이름 이유" 로 한 줄씩 적는다. 목록에 없는 함수가
불리지 않아도, 목록에 있는 함수가 불려도 실패한다.

CMake 가 ctest 항목(stdlib-modules)으로 등록한다.
"""
from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

TESTS = Path(__file__).resolve().parent
STDLIB = TESTS.parents[1] / "stdlib"
UNCALLED = TESTS / "uncalled.txt"
SUFFIX = "_test.ksj"
TIMEOUT_SECONDS = 30
ENGINES = {"평가기": [], "--vm": ["--vm"]}

# 문자열과 주석을 한 정규식으로 앞에서부터 읽는다. 따로 지우면 문자열 안의 # 을 주석으로 잘못 본다
STRING_OR_COMMENT = re.compile(
    r'''"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'|/\*.*?\*/|(?:\#|//)[^\n]*''', re.S)
FUNCTION_DEFINITION = re.compile(r"^(?:(\w+) = (?:비동기 )?\(?함수\s*\(|함수 (\w+)\s*\()", re.M)
ALIAS_DEFINITION = re.compile(r"^(\w+) = (\w+)[ \t]*$", re.M)
CALL = re.compile(r"(\w+)\s*\(")


def read_code(path: Path) -> str:
    """주석은 빈칸으로, 문자열은 빈 문자열로 바꾼 소스."""
    return STRING_OR_COMMENT.sub(lambda m: '""' if m[0][0] in "\"'" else " ", path.read_text(encoding="utf-8"))


def public_functions() -> set[tuple[str, str]]:
    """stdlib/*.ksj 의 최상위에 정의된 공개 함수 (모듈, 이름). 상수와 _ 로 시작하는 이름은 뺀다."""
    sources = {path.stem: read_code(path) for path in STDLIB.glob("*.ksj")}
    functions = {(module, match[1] or match[2])
                 for module, code in sources.items() for match in FUNCTION_DEFINITION.finditer(code)}
    names = {name for _, name in functions}
    # 이름 = 다른_이름 은 오른쪽이 표준 라이브러리의 함수일 때만 함수다
    functions |= {(module, match[1])
                  for module, code in sources.items() for match in ALIAS_DEFINITION.finditer(code) if match[2] in names}
    return {(module, name) for module, name in functions if not name.startswith("_")}


def called_names() -> set[str]:
    """tests/stdlib 의 시험이 이름( 꼴로 부르는 모든 이름."""
    return {name for path in TESTS.rglob("*" + SUFFIX) for name in CALL.findall(read_code(path))}


def check_uncalled_list() -> list[str]:
    """불리지 않은 함수와 uncalled.txt 를 두 방향으로 비교해 문제를 돌려준다."""
    problems = []
    listed = set()
    for line in UNCALLED.read_text(encoding="utf-8").splitlines():
        fields = line.split(maxsplit=2)
        if len(fields) < 3:
            problems.append(f"uncalled.txt 의 줄은 '모듈 이름 이유' 여야 합니다: {line!r}")
        if len(fields) >= 2:
            listed.add(tuple(fields[:2]))
    called = called_names()
    uncalled = {(module, name) for module, name in public_functions() if name not in called}
    problems += [f"시험이 부르지 않는 함수: {' '.join(entry)}" for entry in sorted(uncalled - listed)]
    problems += [f"목록에서 지우세요: {' '.join(entry)}" for entry in sorted(listed - uncalled)]
    return problems


def run_test(binary: Path, flags: list[str], test: Path) -> tuple[list[str], bytes]:
    """시험 하나를 실행기 하나로 돌려 (문제들, 표준 출력) 을 돌려준다."""
    with tempfile.TemporaryDirectory(prefix="ksj-stdlib-") as work:
        shutil.copy(test, work)
        shutil.copytree(STDLIB, Path(work) / "stdlib")
        try:
            # 가져오기는 가져오는 파일의 폴더, 실행 파일 옆의 저장소, 작업 폴더 순서로 찾는다. 시험은 ./ 를 붙여 폴더를
            # 알려 주고, 모듈이 가져오는 모듈도 복사본에서 찾도록 실행 파일의 폴더는 argv[0] 에서 뺀다
            done = subprocess.run([binary.name, *flags, "./" + test.name], executable=str(binary), cwd=work,
                                  stdin=subprocess.DEVNULL, capture_output=True, timeout=TIMEOUT_SECONDS)
        except subprocess.TimeoutExpired:
            return [f"{TIMEOUT_SECONDS}초를 넘겼습니다"], b""

    problems = []
    lines = done.stdout.decode("utf-8", errors="replace").splitlines()
    expected = [line[3:] for line in test.read_text(encoding="utf-8").splitlines() if line.startswith("#> ")]
    if done.returncode != 0:
        problems.append(f"종료 코드가 {done.returncode} 입니다")
    if lines[-1:] != ["ok"]:
        problems.append("표준 출력의 마지막 줄이 ok 가 아닙니다")
    if expected and lines[:-1] != expected:
        problems.append("표준 출력이 #> 로 적은 기대 출력과 다릅니다:\n" + "\n".join(lines))
    if done.stderr:
        problems.append("표준 오류가 비어 있지 않습니다:\n" + done.stderr.decode("utf-8", errors="replace").strip())
    return problems, done.stdout


def check_module(binary: Path, test: Path) -> list[str]:
    """시험 하나를 두 실행기로 돌려 문제들을 돌려준다."""
    problems = []
    outputs = []
    for engine, flags in ENGINES.items():
        found, output = run_test(binary, flags, test)
        problems += [f"[{engine}] {problem}" for problem in found]
        outputs.append(output)
    if not problems and outputs[0] != outputs[1]:
        problems.append("두 실행기의 표준 출력이 다릅니다")
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--binary", required=True, type=Path, help="kingsejong 실행 파일")
    parser.add_argument("--only", action="append", default=[], metavar="모듈", help="이 모듈만 돌린다 (여러 번)")
    parser.add_argument("--skip", action="append", default=[], metavar="모듈", help="이 모듈은 돌리지 않는다 (여러 번)")
    args = parser.parse_args()
    # Windows 의 파이프는 기본 인코딩으로 한글을 쓰지 못한다
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

    binary = args.binary.absolute()
    if not binary.is_file():
        parser.error(f"실행 파일이 없습니다: {binary}")
    tests = {path.name[:-len(SUFFIX)]: path for path in sorted((TESTS / "modules").glob("*" + SUFFIX))}
    unknown = sorted(set(args.only + args.skip) - set(tests))
    if unknown:
        parser.error(f"시험 파일이 없는 모듈입니다: {', '.join(unknown)}")

    selected = [module for module in tests if module not in args.skip and (not args.only or module in args.only)]
    failed = 0
    for module in selected:
        problems = check_module(binary, tests[module])
        failed += bool(problems)
        print("실패" if problems else "통과", module, flush=True)
        for problem in problems:
            print("  " + problem.replace("\n", "\n    "))
    # 실행할 모듈을 골라도 시험 파일은 모두 읽을 수 있으므로 목록은 언제나 비교한다
    list_problems = check_uncalled_list()
    for problem in list_problems:
        print(problem)
    print(f"모듈 시험 {len(selected)}개 중 {failed}개 실패, 함수 목록의 문제 {len(list_problems)}개")
    return 1 if failed or list_problems or not selected else 0


if __name__ == "__main__":
    sys.exit(main())

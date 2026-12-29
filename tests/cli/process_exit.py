#!/usr/bin/env python3
"""프로세스_종료 내장 함수를 평가기와 --vm 에서 확인한다.

    python3 tests/cli/process_exit.py build/bin/kingsejong

CMake 가 ctest 항목(cli-process-exit)으로 등록한다.
"""
from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path


def configure_utf8_streams() -> None:
    """Windows 등 기본 인코딩이 UTF-8 이 아닌 환경에서도 한글 출력이 깨지지 않게 한다."""
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")


def run_script(
    interpreter: Path, flags: list[str], script_path: Path, timeout: float = 30.0
) -> tuple[int, str, str]:
    proc = subprocess.run(
        [str(interpreter), *flags, str(script_path)],
        capture_output=True,
        text=True,
        timeout=timeout,
        encoding="utf-8",
        errors="replace",
    )
    return proc.returncode, proc.stdout, proc.stderr


def check_exit_code(code: int, out: str, err: str) -> str | None:
    if code != 42:
        return f"종료 코드 기대 42, 실제 {code} (stderr={err.strip()!r})"
    if out != "":
        return f"표준 출력이 비어 있어야 함, 실제 {out!r}"
    return None


def check_output_and_stop(code: int, out: str, err: str) -> str | None:
    if code != 7:
        return f"종료 코드 기대 7, 실제 {code} (stderr={err.strip()!r})"
    lines = out.splitlines()
    if lines != ["앞"]:
        return f"출력 기대 ['앞'], 실제 {lines!r}"
    return None


def check_inside_try(code: int, out: str, err: str) -> str | None:
    if code != 9:
        return f"종료 코드 기대 9, 실제 {code} (stderr={err.strip()!r})"
    lines = out.splitlines()
    if lines != ["시도안"]:
        return f"출력 기대 ['시도안'], 실제 {lines!r}"
    return None


def check_invalid_arg(code: int, out: str, err: str) -> str | None:
    if code == 0:
        return "문자열 인자인데 종료 코드 0 으로 끝남"
    combined = out + "\n" + err
    if "정수 타입이어야 합니다" not in combined:
        return f"기대 오류 문구 누락: {combined.strip()!r}"
    return None


CASES = [
    ("exit_code", "프로세스_종료(42)\n", check_exit_code),
    (
        "output_and_stop",
        '출력("앞")\n프로세스_종료(7)\n출력("뒤")\n',
        check_output_and_stop,
    ),
    (
        "inside_try",
        (
            "시도 {\n"
            '    출력("시도안")\n'
            "    프로세스_종료(9)\n"
            '    출력("안됨")\n'
            "} 오류 (e) {\n"
            '    출력("잡힘")\n'
            "} 마지막 {\n"
            '    출력("마지막")\n'
            "}\n"
            '출력("바깥")\n'
        ),
        check_inside_try,
    ),
    ("invalid_arg", '프로세스_종료("7")\n', check_invalid_arg),
]

ENGINES = [
    ("evaluator", []),
    ("vm", ["--vm"]),
]


def main() -> int:
    configure_utf8_streams()
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("interpreter", type=Path, help="kingsejong 실행 파일 경로")
    args = ap.parse_args()

    if not args.interpreter.is_file():
        print(f"인터프리터가 없습니다: {args.interpreter}", file=sys.stderr)
        return 2

    passed = 0
    failures: list[str] = []

    with tempfile.TemporaryDirectory(prefix="ksj_process_exit_") as tmpdir:
        tmp_path = Path(tmpdir)
        for case_name, source, checker in CASES:
            script_path = tmp_path / f"{case_name}.ksj"
            script_path.write_text(source, encoding="utf-8")
            for engine_name, flags in ENGINES:
                label = f"{case_name}[{engine_name}]"
                try:
                    code, out, err = run_script(args.interpreter, flags, script_path)
                except subprocess.TimeoutExpired:
                    failures.append(f"{label}: 시간 초과")
                    continue
                reason = checker(code, out, err)
                if reason is None:
                    print(f"PASS {label}")
                    passed += 1
                else:
                    print(f"FAIL {label}: {reason}")
                    failures.append(f"{label}: {reason}")

    total = len(CASES) * len(ENGINES)
    print(f"프로세스_종료 시험 {total}건: 통과 {passed}, 실패 {len(failures)}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())

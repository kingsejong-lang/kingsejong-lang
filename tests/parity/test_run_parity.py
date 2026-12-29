#!/usr/bin/env python3
"""run_parity.py 의 판정을 가짜 실행기로 확인한다.

    python3 -B tests/parity/test_run_parity.py

가짜 실행기는 첫 인자가 --vm 인지에 따라 다른 것을 출력하는 작은 파이썬 파일이다. Windows 는 .py 를
바로 실행하지 못하므로 `[sys.executable, <가짜>.py]` 로 부른다.
"""
from __future__ import annotations

import contextlib
import io
import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_parity  # noqa: E402

PROLOGUE = """\
import os, signal, sys, time
vm = sys.argv[1] == "--vm"
def out(text): sys.stdout.buffer.write(text.encode("utf-8")); sys.stdout.flush()
def err(text): sys.stderr.buffer.write(text.encode("utf-8")); sys.stderr.flush()
"""


class RunParityTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.programs = self.root / "programs"
        self.programs.mkdir()
        self.write("a.ksj", "출력(1)\n")
        self.write("a.out", "하나\n")

    def write(self, name: str, text: str) -> None:
        path = self.programs / name
        path.parent.mkdir(exist_ok=True)
        path.write_bytes(text.encode("utf-8"))

    def compare(self, body: str, timeout: float = 60.0, verbose: bool = False) -> tuple[int, str]:
        """body 를 본문으로 하는 가짜 실행기로 비교한 종료 코드와 출력을 돌려준다."""
        fake = self.root / "fake.py"
        fake.write_text(PROLOGUE + body, encoding="utf-8")
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            code = run_parity.compare([sys.executable, str(fake)], self.programs, timeout, verbose)
        return code, printed.getvalue()

    def assert_fails(self, result: tuple[int, str], first_line: str) -> None:
        code, printed = result
        self.assertEqual(printed.splitlines()[0], first_line, printed)
        self.assertEqual(printed.splitlines()[-1], "프로그램 1: 같음 0, 알려진 차이 0, 실패 1", printed)
        self.assertEqual(code, 1, printed)

    def assert_passes(self, result: tuple[int, str], last_line: str) -> None:
        code, printed = result
        self.assertEqual(printed.splitlines()[-1], last_line, printed)
        self.assertEqual(code, 0, printed)

    # --- 두 실행기가 같다 ---

    def test_same_result_passes_without_other_output(self) -> None:
        code, printed = self.compare('out("하나\\n")')
        self.assertEqual((code, printed), (0, "프로그램 1: 같음 1, 알려진 차이 0, 실패 0\n"))

    def test_line_ending_is_the_only_thing_normalized(self) -> None:
        self.assert_passes(self.compare('out("하나\\r\\n" if vm else "하나\\n")'),
                           "프로그램 1: 같음 1, 알려진 차이 0, 실패 0")
        self.assert_fails(self.compare('out("하나 \\n" if vm else "하나\\n")'), "실패 a: 표준 출력")
        self.assert_fails(self.compare('out("하나" if vm else "하나\\n")'), "실패 a: 표준 출력")
        self.assert_fails(self.compare('out("하나\\r" if vm else "하나\\n")'), "실패 a: 표준 출력")

    def test_both_wrong_in_the_same_way_fails(self) -> None:
        result = self.compare('out("셋\\n")')
        self.assert_fails(result, "실패 a: 기대 출력과 다름 (표준 출력)")
        self.assertIn("하나", result[1])
        self.assertIn("셋", result[1])

    # --- 두 실행기가 다르다 ---

    def test_stdout_difference_fails_and_shows_both(self) -> None:
        result = self.compare('out("둘\\n" if vm else "하나\\n")')
        self.assert_fails(result, "실패 a: 표준 출력")
        self.assertIn("하나", result[1])
        self.assertIn("둘", result[1])

    def test_stderr_column_difference_fails_and_shows_both(self) -> None:
        result = self.compare('out("하나\\n"); err("a.ksj:1:2\\n" if vm else "a.ksj:1:3\\n")')
        self.assert_fails(result, "실패 a: 표준 오류")
        self.assertIn("a.ksj:1:2", result[1])
        self.assertIn("a.ksj:1:3", result[1])

    def test_exit_code_difference_fails(self) -> None:
        self.assert_fails(self.compare('out("하나\\n"); sys.exit(1 if vm else 0)'), "실패 a: 종료 코드")

    def test_every_difference_is_named(self) -> None:
        self.assert_fails(self.compare('out(str(vm)); err(str(vm)); sys.exit(vm)'),
                          "실패 a: 종료 코드, 표준 출력, 표준 오류")

    def test_undecodable_bytes_are_still_compared(self) -> None:
        self.assert_fails(self.compare('sys.stdout.buffer.write(b"\\xff" if vm else b"\\xfe")'), "실패 a: 표준 출력")

    def test_only_the_first_twenty_lines_are_shown(self) -> None:
        _, printed = self.compare('out("".join(f"<{i}>\\n" for i in range(1, 31)) + str(vm))')
        self.assertIn("<20>", printed)
        self.assertNotIn("<21>", printed)
        self.assertIn("처음 다른 줄 31", printed)

    # --- .err ---

    def test_error_without_err_file_fails(self) -> None:
        self.assert_fails(self.compare('out("하나\\n"); err("a.ksj:1:2\\n"); sys.exit(1)'),
                          "실패 a: 기대 출력과 다름 (종료 코드, 표준 오류)")

    def test_err_file_expects_the_same_text_and_exit_code_one(self) -> None:
        self.write("a.err", "a.ksj:1:2\n")
        self.assert_passes(self.compare('out("하나\\n"); err("a.ksj:1:2\\n"); sys.exit(1)'),
                           "프로그램 1: 같음 1, 알려진 차이 0, 실패 0")
        self.assert_fails(self.compare('out("하나\\n"); err("a.ksj:1:3\\n"); sys.exit(1)'),
                          "실패 a: 기대 출력과 다름 (표준 오류)")
        self.assert_fails(self.compare('out("하나\\n"); err("a.ksj:1:2\\n"); sys.exit(2)'),
                          "실패 a: 기대 출력과 다름 (종료 코드)")
        self.assert_fails(self.compare('out("하나\\n")'), "실패 a: 기대 출력과 다름 (종료 코드, 표준 오류)")

    # --- .known ---

    def test_known_difference_is_allowed_and_named_only_when_verbose(self) -> None:
        self.write("a.known", "가짜 이유\n")
        body = 'out("둘\\n" if vm else "하나\\n")'
        self.assertEqual(self.compare(body), (0, "프로그램 1: 같음 0, 알려진 차이 1, 실패 0\n"))
        self.assertEqual(self.compare(body, verbose=True),
                         (0, "알려진 차이 a: 가짜 이유\n프로그램 1: 같음 0, 알려진 차이 1, 실패 0\n"))

    def test_known_file_must_go_once_both_agree(self) -> None:
        self.write("a.known", "가짜 이유\n")
        self.assert_fails(self.compare('out("하나\\n")'), "실패 a: 이제 같다. a.known 을 지우세요")

    def test_known_file_does_not_hide_a_wrong_result(self) -> None:
        self.write("a.known", "가짜 이유\n")
        self.assert_fails(self.compare('out("셋\\n")'), "실패 a: 기대 출력과 다름 (표준 출력)")

    def test_known_difference_needs_one_engine_to_be_right(self) -> None:
        self.write("a.known", "가짜 이유\n")
        self.assert_passes(self.compare('out("하나\\n" if vm else "둘\\n")'),
                           "프로그램 1: 같음 0, 알려진 차이 1, 실패 0")
        result = self.compare('out("둘\\n" if vm else "셋\\n")')
        self.assert_fails(result, "실패 a: 두 실행기 모두 기대 출력과 다름")
        for text in ("하나", "둘", "셋"):
            self.assertIn(text, result[1])
        # 표준 오류만 다르고 표준 출력은 똑같이 틀린 경우
        result = self.compare('out("셋\\n"); err("a.ksj:1:2\\n" if vm else "a.ksj:1:3\\n")')
        self.assert_fails(result, "실패 a: 두 실행기 모두 기대 출력과 다름")
        for text in ("하나", "셋", "a.ksj:1:2", "a.ksj:1:3"):
            self.assertIn(text, result[1])

    def test_known_file_needs_a_reason(self) -> None:
        self.write("a.known", " \n")
        self.assert_fails(self.compare('out("둘\\n" if vm else "하나\\n")'), "실패 a: a.known 에 이유가 없음")

    def test_out_file_is_required(self) -> None:
        (self.programs / "a.out").unlink()
        self.assert_fails(self.compare('out("하나\\n")'), "실패 a: a.out 이 없음")

    def test_file_without_program_fails(self) -> None:
        self.write("modules/m.out", "")
        self.assert_passes(self.compare('out("하나\\n")'), "프로그램 1: 같음 1, 알려진 차이 0, 실패 0")
        for suffix in (".out", ".err", ".known"):
            with self.subTest(suffix=suffix):
                self.write(f"b{suffix}", "x\n")
                self.assertEqual(self.compare('out("하나\\n")'),
                                 (1, "실패 b: b.ksj 가 없음\n프로그램 2: 같음 1, 알려진 차이 0, 실패 1\n"))
                (self.programs / f"b{suffix}").unlink()

    # --- 비정상 종료, sanitizer 보고, 시간 초과는 .known 이 있어도 실패다 ---

    def test_abnormal_exit_code_fails_even_when_known(self) -> None:
        self.write("a.known", "가짜 이유\n")
        self.assert_fails(self.compare('out("하나\\n"); sys.exit(139)'),
                          "실패 a: 비정상 종료 139 (평가기), 비정상 종료 139 (--vm)")
        self.assert_fails(self.compare('out("하나\\n"); sys.exit(139 if vm else 0)'),
                          "실패 a: 비정상 종료 139 (--vm)")

    @unittest.skipIf(os.name == "nt", "Windows 에는 자기 자신에게 신호를 보내 죽는 방법이 없다")
    def test_signal_fails_even_when_known(self) -> None:
        self.write("a.known", "가짜 이유\n")
        self.assert_fails(self.compare('out("하나\\n"); vm and os.kill(os.getpid(), signal.SIGTERM)'),
                          "실패 a: 비정상 종료 -15 (--vm)")

    def test_sanitizer_report_fails_even_when_known(self) -> None:
        self.write("a.known", "가짜 이유\n")
        for report in ("==1==ERROR: AddressSanitizer: heap-use-after-free on address 0x1",
                       "a.cpp:1:2: runtime error: signed integer overflow"):
            with self.subTest(report=report):
                result = self.compare(f'out("하나\\n"); vm and (err("앞줄\\n{report}\\n"), sys.exit(1))')
                self.assert_fails(result, "실패 a: 비정상 종료 1 (--vm)")
                self.assertIn(report, result[1])

    def test_leak_report_stays_a_known_difference(self) -> None:
        self.write("a.known", "가짜 이유\n")
        report = "==1==ERROR: LeakSanitizer: detected memory leaks\\nSUMMARY: AddressSanitizer: 8 byte(s) leaked"
        self.assert_passes(self.compare(f'out("하나\\n"); vm or (err("{report}\\n"), sys.exit(23))'),
                           "프로그램 1: 같음 0, 알려진 차이 1, 실패 0")

    def test_timeout_fails_even_when_known(self) -> None:
        self.write("a.known", "가짜 이유\n")
        self.assert_fails(self.compare("time.sleep(60)", timeout=0.5), "실패 a: 시간 초과 (평가기), 시간 초과 (--vm)")

    # --- 실행하는 방법 ---

    def test_each_run_gets_a_fresh_folder_with_modules_and_empty_stdin(self) -> None:
        self.write("modules/m.ksj", "")
        self.write("a.out", "a.ksj|a.ksj,modules|m.ksj|\n")
        body = ('out("|".join([sys.argv[-1], ",".join(sorted(os.listdir("."))), '
                '",".join(os.listdir("modules")), sys.stdin.read()]) + "\\n"); open("남긴 파일", "w").close()')
        self.assert_passes(self.compare(body), "프로그램 1: 같음 1, 알려진 차이 0, 실패 0")

    def test_every_program_is_judged(self) -> None:
        for name in ("b", "c"):
            self.write(f"{name}.ksj", "")
            self.write(f"{name}.out", "하나\n")
        self.write("b.known", "가짜 이유\n")
        code, printed = self.compare('out("둘\\n" if vm and sys.argv[-1] != "a.ksj" else "하나\\n")')
        self.assertEqual(printed.splitlines()[0], "실패 c: 표준 출력")
        self.assertEqual(printed.splitlines()[-1], "프로그램 3: 같음 1, 알려진 차이 1, 실패 1")
        self.assertEqual(code, 1)

    def test_missing_interpreter_or_programs_returns_two(self) -> None:
        empty = self.root / "empty"
        empty.mkdir()
        for interpreter, programs in ((self.root / "none", self.programs),
                                      (Path(sys.executable), self.root / "none"),
                                      (Path(sys.executable), empty)):
            with self.subTest(interpreter=interpreter, programs=programs), \
                    contextlib.redirect_stderr(io.StringIO()) as printed:
                code = run_parity.main(["--interpreter", str(interpreter), "--programs", str(programs)])
                self.assertEqual(code, 2)
                self.assertIn("없습니다", printed.getvalue())

    @unittest.skipIf(os.name == "nt", "Windows 에는 실행 권한이 따로 없다")
    def test_interpreter_without_execute_permission_returns_two(self) -> None:
        plain = self.root / "plain"
        plain.write_text("#!/bin/sh\n", encoding="utf-8")
        with contextlib.redirect_stderr(io.StringIO()) as printed:
            code = run_parity.main(["--interpreter", str(plain), "--programs", str(self.programs)])
        self.assertEqual(code, 2)
        self.assertIn("실행 권한이 없습니다", printed.getvalue())


if __name__ == "__main__":
    unittest.main()

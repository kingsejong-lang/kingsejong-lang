#!/usr/bin/env python3
"""benchmarks/regression_test.py 와 run_benchmarks.py 의 판정을 가짜 실행 파일로 검사한다.

가짜 실행 파일은 자기 프로세스에서 정해진 만큼 CPU 를 쓰고 정해진 글을 출력하는 Python
스크립트다. 진짜 인터프리터를 부르지 않으므로 빌드 종류(Debug, sanitizer)와 관계없이 같은
결과가 나온다.

    python3 tests/cli/perf_gate_test.py
"""
from __future__ import annotations

import contextlib
import importlib.util
import io
import itertools
import os
import re
import shutil
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

BENCHMARKS = Path(__file__).resolve().parents[2] / "benchmarks"
GATE = BENCHMARKS / "regression_test.py"

# process_time() 은 프로세스가 시작할 때부터 세므로, 시작에 든 시간까지 합해 CPU 시간이 cpu 초가 된다.
# n 은 이 실행 파일이 지금까지 불린 횟수다. {body} 가 cpu, out, code 를 바꾼다.
FAKE = """#!{python} -IS
import os, sys, time
program, vm = os.path.basename(sys.argv[-1]), "--vm" in sys.argv
counter = __file__ + ".calls"
n = os.path.getsize(counter) if os.path.exists(counter) else 0
with open(counter, "a") as f: f.write(".")
cpu, out, code = {cpu}, "42", 0
{body}
while time.process_time() < cpu: pass
print(out)
sys.exit(code)
"""
FAST, SLOW = 0.04, 0.1


def load_gate():
    """도구를 모듈로 읽는다. benchmarks/ 에 __pycache__ 를 남기지 않는다."""
    spec = importlib.util.spec_from_file_location("regression_test", GATE)
    module = importlib.util.module_from_spec(spec)
    with mock.patch.object(sys, "dont_write_bytecode", True):
        spec.loader.exec_module(module)
    return module


class FakeExecutables(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.cases = self.dir / "cases"
        self.cases.mkdir()

    def fake(self, name: str, body: str = "", cpu: float = FAST) -> Path:
        path = self.dir / name
        path.write_text(FAKE.format(python=sys.executable, cpu=cpu, body=body), encoding="utf-8")
        path.chmod(0o755)
        return path

    def calls(self, fake: Path) -> int:
        return Path(f"{fake}.calls").stat().st_size

    def programs(self, *names: str):
        for name in names:
            (self.cases / name).write_text("", encoding="utf-8")


@unittest.skipUnless(hasattr(os, "wait4"), "os.wait4 가 없는 운영체제")
class GateTest(FakeExecutables):
    def gate(self, base, head, *options: str, runs: int = 3, max_ratio: str | None = "1.5", summary: Path | None = None):
        """도구를 실행해 (종료 코드, 표준 출력과 표준 오류)를 돌려준다."""
        env = {k: v for k, v in os.environ.items() if k != "GITHUB_STEP_SUMMARY"}
        if summary:
            env["GITHUB_STEP_SUMMARY"] = str(summary)
        limit = ["--max-ratio", max_ratio] if max_ratio else []
        proc = subprocess.run(
            [sys.executable, str(GATE), "--cases", str(self.cases), "--base", str(base), "--head", str(head),
             "--runs", str(runs), *limit, *options],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", env=env, cwd=self.dir,
        )
        return proc.returncode, proc.stdout

    def rows(self, output: str) -> list[tuple[str, str]]:
        """"통과  loop (평가기)  …" 줄을 (판정, 항목) 으로 읽는다."""
        return re.findall(r"^(통과|실패|건너뜀) +(\S+ \([^)]+\))", output, re.M)

    def test_same_speed_passes_on_both_engines(self):
        self.programs("loop.ksj")
        code, out = self.gate(self.fake("base"), self.fake("head"))
        self.assertEqual(code, 0, out)
        self.assertEqual(self.rows(out), [("통과", "loop (평가기)"), ("통과", "loop (vm)")], out)

    def test_same_path_keeps_two_sets_of_samples(self):
        # 순서를 번갈아 뒤집으면 기준은 0, 3, 4, 7번째, 변경은 1, 2, 5, 6번째 호출이다.
        # 측정값을 경로로 묶으면 두 목록이 하나가 되어 항상 1.00배가 나온다.
        self.programs("loop.ast.ksj")
        same = self.fake("same", f"if n % 4 in (1, 2): cpu = {SLOW}")
        code, out = self.gate(same, same, runs=4)
        self.assertEqual((code, self.rows(out)), (1, [("실패", "loop (평가기)")]), out)

    def test_slower_head_fails(self):
        self.programs("loop.ksj")
        code, out = self.gate(self.fake("base"), self.fake("head", cpu=SLOW), max_ratio=None)
        self.assertEqual(code, 1, out)
        self.assertEqual(self.rows(out), [("실패", "loop (평가기)"), ("실패", "loop (vm)")], out)
        self.assertIn("느려지거나 실패한 항목 2개 (기준 1.10배)", out)

    def test_max_ratio_moves_the_line(self):
        self.programs("loop.ast.ksj")
        code, out = self.gate(self.fake("base"), self.fake("head", cpu=SLOW), max_ratio="10")
        self.assertEqual(code, 0, out)

    def test_waiting_is_not_cpu_time(self):
        self.programs("loop.ast.ksj")
        code, out = self.gate(self.fake("base"), self.fake("head", "time.sleep(0.2)"))
        self.assertEqual(code, 0, out)

    def test_one_slow_measurement_is_not_a_regression(self):
        self.programs("loop.ast.ksj")
        head = self.fake("head", f"if n < 3: cpu = {SLOW}")
        code, out = self.gate(self.fake("base"), head)
        self.assertEqual((code, self.calls(head)), (0, 3 + 6), out)
        self.assertRegex(out, r"처음 [\d.]+배")

    def test_slow_head_is_measured_only_twice(self):
        self.programs("loop.ast.ksj")
        head = self.fake("head", cpu=SLOW)
        code, out = self.gate(self.fake("base"), head)
        self.assertEqual((code, self.calls(head)), (1, 3 + 6), out)

    def test_flaky_head_fails(self):
        self.programs("loop.ksj")
        code, out = self.gate(self.fake("base"), self.fake("head", "code = 3 if n % 3 == 2 else 0"))
        self.assertEqual(code, 1, out)
        self.assertIn("변경 실행 파일이 종료 코드 3 로 끝났습니다", out)

    def test_different_answer_fails(self):
        self.programs("loop.ksj")
        code, out = self.gate(self.fake("base"), self.fake("head", "out = '43'"))
        self.assertEqual(code, 1, out)
        self.assertEqual(out.count("두 실행 파일의 출력이 다릅니다"), 2, out)

    def test_answer_that_changes_between_runs_fails(self):
        self.programs("loop.ast.ksj")
        code, out = self.gate(self.fake("base"), self.fake("head", "out = n"))
        self.assertEqual(code, 1, out)
        self.assertIn("변경 실행 파일의 출력이 실행마다 다릅니다", out)

    def test_program_unknown_to_base_is_skipped(self):
        self.programs("loop.ksj", "new.ksj")
        base = self.fake("base", "code = 1 if program == 'new.ksj' else 0")
        code, out = self.gate(base, self.fake("head"))
        self.assertEqual(code, 0, out)
        self.assertEqual(self.rows(out), [("통과", "loop (평가기)"), ("통과", "loop (vm)"),
                                          ("건너뜀", "new (평가기)"), ("건너뜀", "new (vm)")], out)

    def test_broken_base_is_not_a_pass(self):
        self.programs("loop.ksj")
        code, out = self.gate(self.fake("base", "code = 1"), self.fake("head"))
        self.assertEqual(code, 2, out)
        self.assertIn("에러: 비교한 항목이 없습니다", out)

    def test_head_failure_comes_before_base_failure(self):
        self.programs("loop.ksj")
        base = self.fake("base", "code = 1")
        # 변경 쪽이 마지막 실행에서만 실패해도 건너뛰지 않는다
        for name, body in (("dead", "code = 3"), ("flaky", "code = 3 if n % 3 == 2 else 0")):
            with self.subTest(head=name):
                code, out = self.gate(base, self.fake(name, body))
                self.assertEqual(code, 1, out)
                self.assertEqual(self.rows(out), [("실패", "loop (평가기)"), ("실패", "loop (vm)")], out)

    def test_file_name_chooses_the_engine(self):
        self.programs("calls.ast.ksj", "calls.vm.ksj", "loop.ksj")
        # 이름과 다른 엔진으로 부르면 실패한다
        head = self.fake("head", "code = 4 if vm != (program == 'calls.vm.ksj') and program != 'loop.ksj' else 0")
        code, out = self.gate(self.fake("base"), head)
        self.assertEqual(code, 0, out)
        self.assertEqual([item for _, item in self.rows(out)],
                         ["calls (평가기)", "calls (vm)", "loop (평가기)", "loop (vm)"], out)

    def test_nothing_to_run_and_bad_arguments(self):
        fake = self.fake("fake")
        self.assertEqual(self.gate(fake, fake)[0], 2)  # 프로그램이 없다
        self.programs("loop.ksj")
        for name, args in {
            "없는 실행 파일": (fake, self.dir / "none"),
            "실행할 수 없는 파일": (self.cases / "loop.ksj", fake),
            "없는 폴더": (fake, fake, "--cases", str(self.dir / "none")),
            "횟수 0": (fake, fake, "--runs", "0"),
            "비율 0": (fake, fake, "--max-ratio", "0"),
            "비율 nan": (fake, fake, "--max-ratio", "nan"),
            "모르는 인자": (fake, fake, "--vm"),
        }.items():
            with self.subTest(name):
                code, out = self.gate(*args)
                self.assertEqual(code, 2, out)
        self.assertFalse(Path(f"{fake}.calls").exists(), "인자가 틀렸는데 실행했다")

    def test_step_summary_has_the_same_rows(self):
        self.programs("loop.ksj")
        summary = self.dir / "summary.md"
        summary.write_text("앞 단계의 요약\n", encoding="utf-8")
        code, out = self.gate(self.fake("base"), self.fake("head", "code = 3 if vm else 0"), summary=summary)
        self.assertEqual(code, 1, out)
        written = summary.read_text(encoding="utf-8")
        self.assertTrue(written.startswith("앞 단계의 요약\n"), written)
        for line in out.splitlines():
            self.assertIn(line, written)

    def test_leaves_no_files(self):
        self.programs("loop.ksj")
        base, head = self.fake("base"), self.fake("head")
        before = sorted(BENCHMARKS.rglob("*"))
        self.gate(base, head)
        self.assertEqual(sorted(BENCHMARKS.rglob("*")), before)
        self.assertEqual(sorted(p.name for p in self.dir.iterdir()),
                         ["base", "base.calls", "cases", "head", "head.calls"])

    def run_main(self, gate, body: str = "", runs: int = 1):
        """실제로 만들기 어려운 상황은 도구를 모듈로 읽어 바꾼 뒤 이 프로세스에서 실행한다."""
        base, head, out = self.fake("base", body), self.fake("head", body), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out), mock.patch.dict(os.environ):
            os.environ.pop("GITHUB_STEP_SUMMARY", None)
            code = gate.main(["--base", str(base), "--head", str(head), "--cases", str(self.cases),
                              "--runs", str(runs)])
        return code, out.getvalue()

    def judge(self, base: list, head: list, base_output: bytes = b"42"):
        """세 번씩 재는 동안 양쪽이 쓴 CPU 시간(초)을 차례로 정해 주고 판정을 본다. None 은 실패한 실행이다.

        다시 잴 때는 여섯 번을 더 실행한다. 값이 모자라면 처음부터 되풀이한다.
        """
        self.programs("loop.ast.ksj")
        gate = load_gate()
        seconds = {"base": itertools.cycle(base), "head": itertools.cycle(head)}
        outputs = {"base": base_output, "head": b"42"}

        def run(command):
            side = Path(command[0]).name
            value = next(seconds[side])
            return gate.Run(3, b"", 0.001) if value is None else gate.Run(0, outputs[side], value)

        gate.run = run
        return self.run_main(gate, runs=3)

    def test_ratio_is_median_over_median(self):
        # 최솟값, 최댓값, 평균을 어느 쪽에 써도 다른 숫자가 나온다
        code, out = self.judge([0.1, 0.2, 0.9], [0.1, 0.3, 1.0])
        self.assertEqual(code, 1, out)
        self.assertRegex(out, r"실패  loop \(평가기\) +1\.50배 +200\.0ms -> 300\.0ms  \(처음 1\.50배\)\n")

    def test_counts_user_and_system_time(self):
        gate, wait4 = load_gate(), os.wait4

        def fixed_usage(pid, options):
            pid, status, _ = wait4(pid, options)
            return pid, status, types.SimpleNamespace(ru_utime=0.25, ru_stime=0.5)

        with mock.patch.object(os, "wait4", fixed_usage):
            self.assertEqual(gate.run([str(self.fake("fake", cpu=0))]).seconds, 0.75)

    def test_base_that_fails_sometimes_is_still_compared(self):
        # 실패한 실행의 짧은 시간과 빈 출력은 비교에 넣지 않는다
        with self.subTest("느려진 변경"):
            code, out = self.judge([None, 0.1, 0.1], [0.3])
            self.assertEqual((code, self.rows(out)), (1, [("실패", "loop (평가기)")]), out)
            self.assertRegex(out, r"3\.00배 +100\.0ms -> 300\.0ms  \(처음 3\.00배\)  \(기준 쪽 3번 실패\)\n")
        with self.subTest("속도가 같은 변경"):
            code, out = self.judge([0.1, None, None], [0.1])
            self.assertEqual((code, self.rows(out)), (0, [("통과", "loop (평가기)")]), out)
            self.assertRegex(out, r"100\.0ms -> 100\.0ms  \(기준 쪽 2번 실패\)\n")
        with self.subTest("답이 다른 변경"):
            code, out = self.judge([None, 0.1, 0.1], [0.1], base_output=b"43")
            self.assertEqual(code, 1, out)
            self.assertIn("두 실행 파일의 출력이 다릅니다  (기준 쪽 1번 실패)", out)

    def test_base_that_dies_while_measuring_again_is_not_skipped(self):
        # 처음에 선을 넘었는데 다시 잴 때 기준이 한 번도 성공하지 못하면 회귀가 아니라고 할 근거가 없다
        code, out = self.judge([0.1] * 3 + [None] * 6, [0.3])
        self.assertEqual((code, self.rows(out)), (1, [("실패", "loop (평가기)")]), out)
        self.assertRegex(out, r"기준 실행 파일이 종료 코드 3 로 끝났습니다  \(처음 3\.00배\)  \(기준 쪽 6번 실패\)\n")

    def test_unmeasurable_base_fails(self):
        self.programs("loop.ast.ksj")
        gate = load_gate()
        gate.run = lambda *_: gate.Run(0, b"42", 0.0)
        code, out = self.run_main(gate)
        self.assertEqual((code, self.rows(out)), (1, [("실패", "loop (평가기)")]), out)

    def test_hanging_program_is_stopped(self):
        self.programs("loop.ast.ksj")
        gate = load_gate()
        gate.TIMEOUT = 0.5
        code, out = self.run_main(gate, "time.sleep(60)")
        self.assertEqual(code, 1, out)
        self.assertIn("변경 실행 파일이 0.5초 안에 끝나지 않았습니다", out)

    def test_windows_has_no_wait4(self):
        self.programs("loop.ast.ksj")
        gate = load_gate()
        with mock.patch.object(os, "wait4"):
            del os.wait4
            code, out = self.run_main(gate)
        self.assertEqual(code, 2, out)
        self.assertIn("os.wait4", out)


@unittest.skipIf(os.name == "nt", "가짜 실행 파일은 #! 줄로 실행한다")
class RunBenchmarksTest(FakeExecutables):
    def run_benchmarks(self, script: Path, *options: str):
        proc = subprocess.run(
            [sys.executable, str(script), "--runs", "1", "--output", str(self.dir / "result.txt"), *options],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", cwd=self.dir,
        )
        return proc.returncode, proc.stdout

    def test_exit_code_tells_failure(self):
        script = BENCHMARKS / "run_benchmarks.py"
        for name, body, expected in (("ok", "", 0), ("dead", "code = 3", 1),
                                     ("one", "code = 3 if program == 'fibonacci.ksj' else 0", 1)):
            with self.subTest(name):
                code, out = self.run_benchmarks(script, "--interpreter", str(self.fake(name, body, cpu=0)))
                self.assertEqual(code, expected, out)

    def test_default_interpreter_is_found_from_the_script(self):
        root = self.dir / "repo"
        (root / "benchmarks").mkdir(parents=True)
        (root / "build/bin").mkdir(parents=True)
        shutil.copy(BENCHMARKS / "run_benchmarks.py", root / "benchmarks")
        (root / "benchmarks/one.ksj").write_text("", encoding="utf-8")
        fake = self.fake("repo/build/bin/kingsejong", cpu=0)
        code, out = self.run_benchmarks(root / "benchmarks/run_benchmarks.py")
        self.assertEqual((code, self.calls(fake)), (0, 1), out)


if __name__ == "__main__":
    unittest.main()

"""디버거(``kingsejong --debug``) 실행 파일 종단 테스트."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from ksj_client import run


class DebuggerE2ETest(unittest.TestCase):
    """디버거 세션의 중단·출력·스택·단계 실행·종료 동작을 확인한다."""

    def _make_workdir(self) -> Path:
        tmpdir = tempfile.TemporaryDirectory()
        self.addCleanup(tmpdir.cleanup)
        return Path(tmpdir.name)

    def test_breakpoint_print_continue_output_and_exit_order(self) -> None:
        """중단, 값 출력, 계속, 프로그램 출력, 종료 문구가 차례대로 나온다."""
        work = self._make_workdir()
        # Windows 드라이브 문자의 ':' 가 break <file>:<line> 파싱과 부딪히지 않게 상대 파일 이름을 쓴다.
        (work / "prog.ksj").write_text(
            "x = 41\ny = x + 1\n출력(y)\n",
            encoding="utf-8",
            newline="\n",
        )
        cmds = "break prog.ksj:2\nrun\nprint x\ncontinue\n"
        res = run("--debug", "prog.ksj", stdin=cmds, cwd=work)

        self.assertEqual(res.code, 0)
        self.assertEqual(res.err, "")

        i_stop = res.out.find("중단: prog.ksj:2")
        i_print = res.out.find("x = 41")
        i_cont = res.out.find("계속 실행")
        i_prog = res.out.find("\n42\n")
        i_end = res.out.find("프로그램이 끝났습니다.")
        for label, idx in (
            ("중단", i_stop),
            ("값 출력", i_print),
            ("계속", i_cont),
            ("프로그램 출력", i_prog),
            ("종료 문구", i_end),
        ):
            self.assertNotEqual(idx, -1, f"{label} 누락:\n{res.out}")
        self.assertLess(i_stop, i_print)
        self.assertLess(i_print, i_cont)
        self.assertLess(i_cont, i_prog)
        self.assertLess(i_prog, i_end)

    def test_backtrace_first_frame_shows_function_name(self) -> None:
        """함수 안에서 멈춘 뒤 bt 를 치면 첫 프레임 줄에 함수 이름이 나온다."""
        work = self._make_workdir()
        (work / "bt.ksj").write_text(
            "함수 두배(값) {\n    결과 = 값 * 2\n    반환 결과\n}\n출력(두배(21))\n",
            encoding="utf-8",
            newline="\n",
        )
        cmds = "break bt.ksj:2\nrun\nbt\ncontinue\n"
        res = run("--debug", "bt.ksj", stdin=cmds, cwd=work)

        self.assertEqual(res.code, 0)
        self.assertEqual(res.err, "")
        lines = res.out.splitlines()
        header_idx = next(
            (i for i, line in enumerate(lines) if "호출 스택:" in line),
            -1,
        )
        self.assertNotEqual(header_idx, -1, res.out)
        self.assertLess(header_idx + 1, len(lines))
        first_frame = lines[header_idx + 1]
        self.assertIn("#0", first_frame)
        self.assertIn("두배", first_frame)

    def test_next_stops_on_following_line(self) -> None:
        """next 명령을 치면 바로 다음 줄에서 다시 멈춘다."""
        work = self._make_workdir()
        (work / "step.ksj").write_text(
            "a = 10\nb = 20\nc = a + b\n출력(c)\n",
            encoding="utf-8",
            newline="\n",
        )
        cmds = "break step.ksj:2\nrun\nnext\nprint b\ncontinue\n"
        res = run("--debug", "step.ksj", stdin=cmds, cwd=work)

        self.assertEqual(res.code, 0)
        self.assertEqual(res.err, "")
        i_line2 = res.out.find("중단: step.ksj:2")
        i_line3 = res.out.find("중단: step.ksj:3")
        i_print = res.out.find("b = 20")
        self.assertNotEqual(i_line2, -1, res.out)
        self.assertNotEqual(i_line3, -1, res.out)
        self.assertNotEqual(i_print, -1, res.out)
        self.assertLess(i_line2, i_line3)
        self.assertLess(i_line3, i_print)

    def test_quit_before_run_does_not_execute_program(self) -> None:
        """run 전에 quit 하면 프로그램을 실행하지 않고 끝난다."""
        work = self._make_workdir()
        (work / "norun.ksj").write_text(
            '출력("실행되면_안됨")\n',
            encoding="utf-8",
            newline="\n",
        )
        res = run("--debug", "norun.ksj", stdin="quit\n", cwd=work)

        self.assertEqual(res.code, 0)
        self.assertEqual(res.err, "")
        self.assertIn("디버거", res.out)
        self.assertNotIn("실행되면_안됨", res.out)

    def test_syntax_error_exits_one(self) -> None:
        """구문 오류가 있는 파일은 디버거를 띄우지 않고 종료 코드 1로 끝난다."""
        work = self._make_workdir()
        (work / "bad.ksj").write_text("x = (\n", encoding="utf-8", newline="\n")
        res = run("--debug", "bad.ksj", cwd=work)

        self.assertEqual(res.code, 1)
        self.assertEqual(res.out, "")
        self.assertNotEqual(res.err.strip(), "")
        self.assertIn("bad.ksj", res.err)


if __name__ == "__main__":
    unittest.main()

"""REPL 실행 파일 종단 테스트."""

from __future__ import annotations

import unittest

from ksj_client import run


class ReplE2ETest(unittest.TestCase):
    """``kingsejong`` 대화형 REPL 의 표준 입출력 동작을 검증한다."""

    def test_variables_persist_across_lines(self) -> None:
        """앞 줄에서 정의한 변수가 다음 줄에서도 유지된다."""
        res = run(stdin="x = 10\ny = x + 32\ny\n")
        self.assertEqual(res.code, 0)
        self.assertEqual(res.err, "")
        self.assertIn("42", res.out)

    def test_multiline_function_definition_and_call(self) -> None:
        """여러 줄에 걸친 함수 정의를 받아들이고 이어서 호출할 수 있다."""
        script = "함수 제곱(n) {\n    반환 n * n\n}\n제곱(7)\n"
        res = run(stdin=script)
        self.assertEqual(res.code, 0)
        self.assertEqual(res.err, "")
        self.assertIn("... ", res.out)
        self.assertIn("49", res.out)

    def test_error_goes_to_stderr_and_session_continues(self) -> None:
        """오류 메시지는 표준 오류로 나오고 세션은 종료되지 않고 이어진다."""
        res = run(stdin="값 = 123\n1 / 0\n값 + 1\n")
        self.assertEqual(res.code, 0)
        self.assertNotEqual(res.err.strip(), "")
        self.assertIn("124", res.out)

    def test_dot_commands_vars_clear_and_help(self) -> None:
        """.vars, .clear, .help 특수 명령이 차례대로 동작한다."""
        res = run(stdin="항목 = 99\n.vars\n.clear\n.vars\n.help\n")
        self.assertEqual(res.code, 0)
        self.assertEqual(res.err, "")

        i_var = res.out.find("항목 = 99")
        i_clear = res.out.find("초기화")
        i_empty = res.out.find("정의된 변수가 없습니다")
        self.assertNotEqual(i_var, -1, res.out)
        self.assertNotEqual(i_clear, -1, res.out)
        self.assertNotEqual(i_empty, -1, res.out)
        self.assertLess(i_var, i_clear)
        self.assertLess(i_clear, i_empty)
        self.assertIn(".help", res.out)
        self.assertIn(".clear", res.out)
        self.assertIn(".vars", res.out)

    def test_eof_prints_goodbye_and_exits_zero(self) -> None:
        """표준 입력이 끝나면 인사말을 출력하고 종료 코드 0으로 끝난다."""
        res = run(stdin=b"")
        self.assertEqual(res.code, 0)
        self.assertEqual(res.err, "")
        self.assertIn("안녕히 가세요!", res.out)


if __name__ == "__main__":
    unittest.main()

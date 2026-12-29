"""CLI(``kingsejong``) 실행 파일 종단 테스트."""

from __future__ import annotations

import os
import tempfile
import unittest
from pathlib import Path

import ksj_client
from ksj_client import run

REPO_ROOT = Path(__file__).resolve().parents[2]


class CliE2ETest(unittest.TestCase):
    """CLI 플래그, 실행기, fmt, lint, workflow 잠금 검증을 실행 파일로 확인한다."""

    def _make_workdir(self) -> Path:
        tmpdir = tempfile.TemporaryDirectory()
        self.addCleanup(tmpdir.cleanup)
        return Path(tmpdir.name)

    def test_version_and_help_exit_zero(self) -> None:
        """--version 과 --help 는 종료 코드 0으로 안내 문구를 출력한다."""
        ver = run("--version")
        self.assertEqual(ver.code, 0)
        self.assertEqual(ver.err, "")
        self.assertIn("KingSejong", ver.out)

        hlp = run("--help")
        self.assertEqual(hlp.code, 0)
        self.assertEqual(hlp.err, "")
        self.assertIn("kingsejong", hlp.out)
        self.assertIn("--vm", hlp.out)

    def test_success_and_error_exit_codes_for_evaluator_and_vm(self) -> None:
        """성공은 0, 구문·의미·실행 오류는 1이며 오류는 표준 오류에만 나온다."""
        work = self._make_workdir()
        (work / "ok.ksj").write_text("x = 20 + 22\n출력(x)\n", encoding="utf-8", newline="\n")
        (work / "syntax.ksj").write_text("x = (\n", encoding="utf-8", newline="\n")
        (work / "semantic.ksj").write_text("x = 1\n출력(없는변수)\n", encoding="utf-8", newline="\n")
        (work / "runtime.ksj").write_text("a = 1\nb = 0\n출력(a / b)\n", encoding="utf-8", newline="\n")

        for flags in ([], ["--vm"]):
            with self.subTest(flags=flags):
                ok = run(*flags, "ok.ksj", cwd=work)
                self.assertEqual(ok.code, 0)
                self.assertEqual(ok.out.strip(), "42")
                self.assertEqual(ok.err, "")

                for name in ("syntax.ksj", "semantic.ksj", "runtime.ksj"):
                    res = run(*flags, name, cwd=work)
                    self.assertEqual(res.code, 1, f"{flags} {name}")
                    self.assertEqual(res.out, "", f"{flags} {name}: stdout must be empty")
                    self.assertNotEqual(res.err.strip(), "", f"{flags} {name}: stderr must be non-empty")

    def test_runtime_error_reports_file_and_line(self) -> None:
        """실행 오류 메시지에 파일 이름과 줄 번호(파일:줄)가 들어 있다."""
        work = self._make_workdir()
        (work / "boom.ksj").write_text("a = 10\nb = 0\n출력(a / b)\n", encoding="utf-8", newline="\n")

        for flags in ([], ["--vm"]):
            with self.subTest(flags=flags):
                res = run(*flags, "boom.ksj", cwd=work)
                self.assertEqual(res.code, 1)
                self.assertEqual(res.out, "")
                self.assertIn("boom.ksj:3", res.err)

    def test_missing_file_and_unknown_option_exit_one(self) -> None:
        """없는 파일과 모르는 옵션은 종료 코드 1과 오류 메시지를 낸다."""
        work = self._make_workdir()
        missing = run("no_such_file.ksj", cwd=work)
        self.assertEqual(missing.code, 1)
        self.assertEqual(missing.out, "")
        self.assertNotEqual(missing.err.strip(), "")

        unknown = run("--definitely-unknown-option")
        self.assertEqual(unknown.code, 1)
        self.assertNotEqual(unknown.err.strip(), "")

    def test_double_dash_forwards_arguments_verbatim(self) -> None:
        """-- 뒤의 값은 옵션으로 해석하지 않고 프로그램에 그대로 전달한다."""
        work = self._make_workdir()
        (work / "args.ksj").write_text("출력(명령줄_인자())\n", encoding="utf-8", newline="\n")

        res = run("args.ksj", "first", "two words", "--", "-n", "--vm", "--help", cwd=work)
        self.assertEqual(res.code, 0)
        self.assertEqual(res.err, "")
        self.assertEqual(res.out.strip(), "[args.ksj, first, two words, -n, --vm, --help]")

    def test_fmt_check_and_format_cycle(self) -> None:
        """fmt --check 는 포맷 전 1과 안내를 내고, fmt 뒤에는 내용이 정리되며 --check 가 0이 된다."""
        work = self._make_workdir()
        target = work / "unfmt.ksj"
        original = 'x=1\n만약 (x==1) {\n출력("a")\n}\n'
        target.write_text(original, encoding="utf-8", newline="\n")

        before = run("fmt", "--check", "unfmt.ksj", cwd=work)
        self.assertEqual(before.code, 1)
        self.assertIn("포맷 필요: ", before.out)
        self.assertIn("unfmt.ksj", before.out)
        self.assertEqual(target.read_text(encoding="utf-8"), original)

        formatted = run("fmt", "unfmt.ksj", cwd=work)
        self.assertEqual(formatted.code, 0)
        self.assertEqual(formatted.err, "")
        updated = target.read_text(encoding="utf-8")
        self.assertIn("x = 1", updated)
        self.assertIn("만약 (x == 1)", updated)
        self.assertIn('    출력("a")', updated)

        after = run("fmt", "--check", "unfmt.ksj", cwd=work)
        self.assertEqual(after.code, 0)
        self.assertEqual(after.out, "")
        self.assertEqual(after.err, "")

    def test_lint_reports_location_rule_name_and_summary(self) -> None:
        """lint 출력에 위치, 규칙 이름, 합계 줄이 들어 있다."""
        work = self._make_workdir()
        src = (
            "함수 검사(안씀) {\n"
            "    만약 (참) {\n"
            "    }\n"
            "    반환 0\n"
            "}\n"
            "출력(검사(1))\n"
        )
        (work / "lint_case.ksj").write_text(src, encoding="utf-8", newline="\n")

        res = run("lint", "lint_case.ksj", cwd=work)
        self.assertEqual(res.code, 0)
        self.assertEqual(res.err, "")
        self.assertIn("lint_case.ksj:2:", res.out)
        self.assertIn("[empty-block]", res.out)
        self.assertIn("[constant-condition]", res.out)
        self.assertIn("[no-unused-parameter]", res.out)
        self.assertIn("검사 완료:", res.out)
        self.assertIn("파일 1개", res.out)

    def test_workflow_lock_verify_and_tamper_rejection(self) -> None:
        """잠금 파일을 만들고 검증하면 같은 출력이 나오고, 원문을 바꾸면 1이고 출력이 없다."""
        work = self._make_workdir()
        md_file = work / "sample.md"
        lock_file = work / "sample.lock"
        md_file.write_text(
            "# 잠금 시험\n\n## 절차\n1. 철수는 사과를 5개 가지고 있다.\n2. 철수_사과를 출력한다.\n",
            encoding="utf-8",
            newline="\n",
        )

        # Windows 에서는 argv[0] 이 역슬래시라 실행 파일 옆 stdlib 탐색을 건너뛰므로 저장소 루트에서 실행한다.
        locked = run("workflow", "--lock", lock_file, md_file, cwd=REPO_ROOT)
        self.assertEqual(locked.code, 0)
        self.assertEqual(locked.err, "")
        self.assertEqual(locked.out.strip(), "5")
        self.assertTrue(lock_file.is_file())

        verified = run("workflow", "--verify-lock", lock_file, md_file, cwd=REPO_ROOT)
        self.assertEqual(verified.code, 0)
        self.assertEqual(verified.err, "")
        self.assertEqual(verified.out, locked.out)

        md_file.write_text(
            "# 잠금 시험\n\n## 절차\n1. 철수는 사과를 6개 가지고 있다.\n2. 철수_사과를 출력한다.\n",
            encoding="utf-8",
            newline="\n",
        )
        tampered = run("workflow", "--verify-lock", lock_file, md_file, cwd=REPO_ROOT)
        self.assertEqual(tampered.code, 1)
        self.assertEqual(tampered.out, "")
        self.assertNotEqual(tampered.err.strip(), "")

    def test_relative_kingsejong_path_works_in_other_cwd(self) -> None:
        """KINGSEJONG 이 상대 경로여도 다른 작업 디렉터리에서 실행 파일을 찾는다."""
        work = self._make_workdir()
        orig = os.environ.get("KINGSEJONG")
        abs_bin = ksj_client._binary()
        try:
            rel_bin = os.path.relpath(abs_bin, start=os.getcwd())
        except ValueError:
            self.skipTest("Windows 에서 실행 파일과 현재 디렉터리가 다른 드라이브에 있어 상대 경로를 만들 수 없다")

        missing_name = "kingsejong_definitely_missing_binary_for_test"
        try:
            os.environ["KINGSEJONG"] = rel_bin
            ksj_client._BINARY_CACHE.pop(rel_bin, None)
            ver = run("--version", cwd=work)
            self.assertEqual(ver.code, 0)
            self.assertEqual(ver.err, "")
            self.assertIn("KingSejong", ver.out)

            # PATH 에 없는 이름만 지정하면 분명한 오류를 낸다.
            os.environ["KINGSEJONG"] = missing_name
            ksj_client._BINARY_CACHE.pop(missing_name, None)
            with self.assertRaises(RuntimeError):
                run("--version", cwd=work)
        finally:
            ksj_client._BINARY_CACHE.pop(rel_bin, None)
            ksj_client._BINARY_CACHE.pop(missing_name, None)
            if orig is None:
                os.environ.pop("KINGSEJONG", None)
            else:
                os.environ["KINGSEJONG"] = orig


if __name__ == "__main__":
    unittest.main()

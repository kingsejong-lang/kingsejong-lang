"""LSP 서버(``kingsejong --lsp``) 실행 파일 종단 테스트."""

from __future__ import annotations

import os
import sys
import tempfile
import time
import unittest
from pathlib import Path

import ksj_client
from ksj_client import Lsp, Timeout


class LspE2ETest(unittest.TestCase):
    """프로세스 경계에서 JSON-RPC 기반 LSP 요청·응답을 검증한다."""

    def test_initialize_advertises_capabilities(self) -> None:
        """initialize 응답이 hover·정의·참조·이름 바꾸기·완성 기능을 알린다."""
        with Lsp() as client:
            result = client.initialize()
            caps = result.get("capabilities", {})
            self.assertTrue(caps.get("hoverProvider"))
            self.assertTrue(caps.get("definitionProvider"))
            self.assertTrue(caps.get("referencesProvider"))
            self.assertTrue(caps.get("renameProvider"))
            self.assertTrue(caps.get("completionProvider"))
            self.assertEqual(client.finish(), 0)

    def test_initialize_params_disable_lint_diagnostics(self) -> None:
        """initialize 에 최상위 InitializeParams 를 넘겨 린터 진단을 끌 수 있다."""
        uri = "file:///lint_option.ksj"
        src = (
            "함수 검사(안씀) {\n"
            "    만약 (참) {\n"
            "    }\n"
            "    반환 0\n"
            "}\n"
            "출력(검사(1))\n"
        )
        with Lsp() as client:
            client.initialize()
            default_diags = client.open(uri, src)
            self.assertGreater(len(default_diags), 0)
            self.assertEqual(client.finish(), 0)

        init_params = {"initializationOptions": {"lint": {"enable": False}}}
        snapshot = {"initializationOptions": {"lint": {"enable": False}}}
        with Lsp() as client:
            client.initialize(init_params)
            disabled_diags = client.open(uri, src)
            self.assertEqual(disabled_diags, [])
            self.assertEqual(init_params, snapshot)
            self.assertEqual(client.finish(), 0)

    def test_diagnostics_cleared_after_fix(self) -> None:
        """틀린 문서를 열면 진단이 나오고, 고치면 진단 목록이 비어 돌아온다."""
        uri = "file:///diag_fix.ksj"
        with Lsp() as client:
            client.initialize()
            bad = client.open(uri, "x = (\n")
            self.assertGreater(len(bad), 0)

            fixed = client.change(uri, "x = 1\n출력(x)\n", version=2)
            self.assertEqual(fixed, [])
            client.close(uri)
            self.assertEqual(client.finish(), 0)

    def test_utf16_positions_with_emoji_and_korean(self) -> None:
        """이모지(서로게이트 쌍)와 한글이 섞인 줄의 위치가 UTF-16 단위다."""
        uri = "file:///utf16_emoji.ksj"
        # 3번 줄: 출력("😀한글", 계산(1))
        # UTF-16 단위 오프셋: 출(0) 력(1) ((2) "(3) 😀(4,5) 한(6) 글(7) "(8) ,(9)  (10) 계(11) 산(12)
        src = '함수 계산(값) {\n    반환 값\n}\n출력("😀한글", 계산(1))\n'
        with Lsp() as client:
            client.initialize()
            client.open(uri, src)

            defn = client.at("definition", uri, 3, 11)
            self.assertNotIn("error", defn)
            self.assertEqual(defn["result"]["uri"], uri)
            self.assertEqual(
                defn["result"]["range"],
                {
                    "start": {"line": 0, "character": 3},
                    "end": {"line": 0, "character": 5},
                },
            )

            refs = client.at(
                "references",
                uri,
                0,
                3,
                context={"includeDeclaration": True},
            )
            self.assertNotIn("error", refs)
            call_refs = [
                item["range"]
                for item in refs["result"]
                if item["range"]["start"]["line"] == 3
            ]
            self.assertEqual(
                call_refs,
                [
                    {
                        "start": {"line": 3, "character": 11},
                        "end": {"line": 3, "character": 13},
                    }
                ],
            )
            self.assertEqual(client.finish(), 0)

    def test_hover_references_and_rename_for_function(self) -> None:
        """함수의 hover 문자열, 참조 개수, 이름 바꾸기 편집 개수를 돌려준다."""
        uri = "file:///func_symbols.ksj"
        src = (
            "함수 더하기(첫째, 둘째) {\n"
            "    반환 첫째 + 둘째\n"
            "}\n"
            "결과1 = 더하기(1, 2)\n"
            "결과2 = 더하기(3, 4)\n"
            "출력(결과1 + 결과2)\n"
        )
        with Lsp() as client:
            client.initialize()
            client.open(uri, src)

            hover = client.at("hover", uri, 0, 3)
            self.assertNotIn("error", hover)
            self.assertIsNotNone(hover["result"])
            hover_text = hover["result"]["contents"]["value"]
            self.assertIn("더하기", hover_text)
            self.assertIn("첫째", hover_text)
            self.assertIn("둘째", hover_text)

            refs = client.at(
                "references",
                uri,
                0,
                3,
                context={"includeDeclaration": True},
            )
            self.assertNotIn("error", refs)
            self.assertEqual(len(refs["result"]), 3)

            rename = client.at("rename", uri, 0, 3, newName="합산")
            self.assertNotIn("error", rename)
            edits = rename["result"]["changes"][uri]
            self.assertEqual(len(edits), 3)
            self.assertTrue(all(edit["newText"] == "합산" for edit in edits))
            self.assertEqual(client.finish(), 0)

    def test_completion_includes_user_function_and_builtins(self) -> None:
        """완성 목록에 사용자 정의 함수와 출력·만약이 들어 있다."""
        uri = "file:///completion.ksj"
        src = "함수 인사하기(이름) {\n    출력(이름)\n}\n"
        with Lsp() as client:
            client.initialize()
            client.open(uri, src)

            comp = client.at("completion", uri, 2, 0)
            self.assertNotIn("error", comp)
            labels = {item["label"] for item in comp["result"]["items"]}
            self.assertIn("인사하기", labels)
            self.assertIn("출력", labels)
            self.assertIn("만약", labels)
            self.assertEqual(client.finish(), 0)

    def test_unknown_method_returns_method_not_found(self) -> None:
        """알지 못하는 메서드 요청은 JSON-RPC 오류 코드 -32601 을 돌려준다."""
        with Lsp() as client:
            client.initialize()
            resp = client.request("kingsejong/unknownMethod", {})
            self.assertIn("error", resp)
            self.assertEqual(resp["error"]["code"], -32601)
            self.assertEqual(client.finish(), 0)

    def test_shutdown_and_exit_return_zero(self) -> None:
        """shutdown 뒤 exit 를 보내면 종료 코드 0으로 끝난다."""
        with Lsp() as client:
            client.initialize()
            shutdown_resp = client.request("shutdown")
            self.assertNotIn("error", shutdown_resp)
            client.notify("exit")
            self.assertEqual(client.wait(), 0)

    def test_did_open_followed_immediately_by_stdin_close_delivers_diagnostics(self) -> None:
        """notify 직후 p.stdin 을 닫아도 보낸 메시지가 버려지지 않고 진단이 돌아온다."""
        uri = "file:///close_after_open.ksj"
        with Lsp() as client:
            client.initialize()
            client.notify(
                "textDocument/didOpen",
                {
                    "textDocument": {
                        "uri": uri,
                        "languageId": "kingsejong",
                        "version": 1,
                        "text": "x = (\n",
                    }
                },
            )
            assert client.p.stdin is not None
            client.p.stdin.close()
            diags = client.diagnostics(uri)
            self.assertGreater(len(diags), 0)
            # shutdown 없이 입력이 끝난 경우의 종료 코드는 규격과 달라 여기서 고정하지 않고 종료 여부만 본다.
            client.wait()

    @unittest.skipIf(
        sys.platform == "win32",
        "Windows 에서는 셸 래퍼 없이 exec sleep 프로세스를 띄우기 어려워 건너뛴다",
    )
    def test_large_write_to_unreading_server_times_out_promptly(self) -> None:
        """입력을 읽지 않는 서버에 큰 문서를 보내도 파이프 쓰기에 막히지 않고 한도 안에 Timeout 난다."""
        orig = os.environ.get("KINGSEJONG")
        with tempfile.TemporaryDirectory() as td:
            wrapper = Path(td) / "sleepy"
            wrapper.write_text("#!/bin/sh\nexec sleep 60\n", encoding="utf-8", newline="\n")
            wrapper.chmod(0o755)
            wrapper_str = str(wrapper)
            try:
                os.environ["KINGSEJONG"] = wrapper_str
                ksj_client._BINARY_CACHE.pop(wrapper_str, None)
                start = time.monotonic()
                with Lsp(timeout=0.5) as client:
                    with self.assertRaises(Timeout) as ctx:
                        client.open("file:///big.ksj", "a" * 600_000)
                elapsed = time.monotonic() - start
                self.assertEqual(str(ctx.exception), "no message from the server")
                self.assertLess(elapsed, 20.0)
                self.assertIsNotNone(client.p.poll())
            finally:
                ksj_client._BINARY_CACHE.pop(wrapper_str, None)
                if orig is None:
                    os.environ.pop("KINGSEJONG", None)
                else:
                    os.environ["KINGSEJONG"] = orig


if __name__ == "__main__":
    unittest.main()

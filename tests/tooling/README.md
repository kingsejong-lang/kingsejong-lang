# 개발 도구 실행 파일 종단 테스트 (`tests/tooling`)

`kingsejong` 실행 파일을 실제로 띄워 CLI, LSP(`--lsp`), 디버거(`--debug`), REPL 의
표준 입출력·종료 코드·프로토콜 동작을 검증하는 Python 표준 라이브러리 기반 테스트 묶음이다.

## 구성

- `ksj_client.py`: 실행 파일 호출(`run`)과 LSP JSON-RPC 대화(`Lsp`) 도우미
- `test_cli.py`: CLI 옵션, 평가기/`--vm` 오류 처리, `--` 인자 전달, `fmt`, `lint`, `workflow --lock`/`--verify-lock`
- `test_lsp.py`: `initialize`, 진단 갱신, UTF-16 위치, hover/참조/이름 바꾸기, 완성, 모르는 메서드 오류, `shutdown`/`exit`
- `test_debugger.py`: 중단점, 값 출력, `bt`, `next`, `run` 전 `quit`, 구문 오류 종료 코드
- `test_repl.py`: 변수 유지, 여러 줄 함수, 표준 오류 후 세션 지속, `.vars`/`.clear`/`.help`, EOF 종료

## 실행 방법

### CTest 로 전체 실행

```bash
ctest --test-dir build -R '^tooling-' --output-on-failure
```

### 개별 묶음 직접 실행

```bash
KINGSEJONG=build/bin/kingsejong PYTHONDONTWRITEBYTECODE=1 python3 tests/tooling/test_cli.py
KINGSEJONG=build/bin/kingsejong PYTHONDONTWRITEBYTECODE=1 python3 tests/tooling/test_lsp.py
KINGSEJONG=build/bin/kingsejong PYTHONDONTWRITEBYTECODE=1 python3 tests/tooling/test_debugger.py
KINGSEJONG=build/bin/kingsejong PYTHONDONTWRITEBYTECODE=1 python3 tests/tooling/test_repl.py
```

Windows PowerShell 예:

```powershell
$env:KINGSEJONG = "build\bin\Release\kingsejong.exe"
$env:PYTHONIOENCODING = "utf-8"
$env:PYTHONDONTWRITEBYTECODE = "1"
python tests/tooling/test_lsp.py
```

## 환경 변수

| 변수 | 기본값 | 설명 |
|---|---|---|
| `KINGSEJONG` | (필수) | 시험할 `kingsejong` 실행 파일 경로 |
| `KSJ_TEST_TIMEOUT` | `10` | LSP 메시지 하나 또는 서버 종료를 기다리는 한도(초) |
| `PYTHONIOENCODING` | (시스템 기본) | Windows 등에서 표준 입출력을 `utf-8` 로 고정할 때 사용 |
| `PYTHONDONTWRITEBYTECODE` | (비어 있음) | `1` 로 두면 `tests/tooling/__pycache__` 를 남기지 않는다 |

## 사례 추가 예

### CLI / REPL / 디버거 사례 (`run`)

```python
import tempfile
import unittest
from pathlib import Path
from ksj_client import run


class MyCliTest(unittest.TestCase):
    def test_example(self) -> None:
        with tempfile.TemporaryDirectory() as d:
            work = Path(d)
            (work / "hello.ksj").write_text('출력("안녕")\n', encoding="utf-8", newline="\n")
            res = run("hello.ksj", cwd=work)
            self.assertEqual(res.code, 0)
            self.assertEqual(res.err, "")
            self.assertEqual(res.out.strip(), "안녕")
```

### LSP 사례 (`Lsp`)

```python
import unittest
from ksj_client import Lsp


class MyLspTest(unittest.TestCase):
    def test_hover(self) -> None:
        uri = "file:///example.ksj"
        with Lsp() as client:
            # 최상위 InitializeParams 를 덮어쓰려면 사전을 넘긴다(예: {"initializationOptions": {"lint": {"enable": False}}}).
            client.initialize()
            diags = client.open(uri, "값 = 1\n출력(값)\n")
            self.assertEqual(diags, [])

            resp = client.at("hover", uri, 0, 0)
            self.assertIn("값", resp["result"]["contents"]["value"])
            self.assertEqual(client.finish(), 0)
```

### 작성 시 주의할 점

- 임시 파일은 `tempfile.TemporaryDirectory()` 안에 만들고 쓰기가 끝난 뒤 닫힌 상태로 실행 파일에 넘긴다(Windows 에서는 열린 파일을 덮어쓰거나 지울 수 없다).
- 디버거의 `break <file>:<line>` 은 첫 번째 `:` 로 나누므로 `cwd` 를 임시 폴더로 두고 상대 파일 이름을 넘긴다.
- 기대값은 문구 전체 대신 뜻이 있는 핵심 부분만 비교하되, 종료 코드와 빈 표준 출력(`res.out == ""`)은 정확히 확인한다.
- LSP 테스트는 반드시 `with Lsp() as client:` 안에서 돌려 실패 시에도 서버 프로세스가 남지 않게 한다.

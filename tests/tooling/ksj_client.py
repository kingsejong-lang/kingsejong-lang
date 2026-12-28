"""KingSejong 실행 파일(CLI·LSP·디버거·REPL) 종단 테스트용 표준 라이브러리 도우미.

실행 파일 경로는 환경 변수 ``KINGSEJONG`` 에서, LSP 메시지 대기 한도(초)는
``KSJ_TEST_TIMEOUT`` (기본 10초)에서 읽는다.
"""

from __future__ import annotations

import json
import os
import queue
import re
import shutil
import subprocess
import threading
from dataclasses import dataclass
from typing import Any

# ANSI 제어 시퀀스(색 코드 등) 제거용 패턴
_ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")
_CRLF_RE = re.compile(r"\r+\n")


def _read_default_timeout() -> float:
    raw = os.environ.get("KSJ_TEST_TIMEOUT", "10").strip()
    return float(raw) if raw else 10.0


KSJ_TEST_TIMEOUT: float = _read_default_timeout()


class Timeout(AssertionError):
    """실행 파일이나 서버가 제한 시간 안에 응답·종료하지 않았을 때 던진다."""


@dataclass
class Result:
    """실행 파일 호출 결과.

    ``out`` 과 ``err`` 는 UTF-8 로 디코딩한 뒤 ANSI 색 코드를 떼고 줄바꿈을 ``\\n`` 으로
    맞춘 문자열이다. ``raw_out`` 과 ``raw_err`` 는 파이프에서 받은 바이트 그대로다.
    """

    code: int
    out: str
    err: str
    raw_out: bytes
    raw_err: bytes


_BINARY_CACHE: dict[str, str] = {}


def _binary() -> str:
    raw = os.environ.get("KINGSEJONG", "").strip()
    if not raw:
        raise RuntimeError(
            "KINGSEJONG 환경 변수가 비어 있습니다. 실행 파일 경로를 지정하세요."
        )
    cached = _BINARY_CACHE.get(raw)
    if cached is not None:
        return cached

    has_sep = (
        os.sep in raw
        or (os.altsep is not None and os.altsep in raw)
        or bool(os.path.splitdrive(raw)[0])
    )
    if has_sep:
        abspath = os.path.abspath(raw)
        resolved = shutil.which(abspath) or abspath
    else:
        found = shutil.which(raw)
        if found is None:
            raise RuntimeError(
                f"KINGSEJONG 실행 파일을 PATH 에서 찾을 수 없습니다: {raw}"
            )
        resolved = os.path.abspath(found)

    _BINARY_CACHE[raw] = resolved
    return resolved


def _clean_text(data: bytes) -> str:
    text = data.decode("utf-8", errors="replace")
    text = _ANSI_RE.sub("", text)
    return _CRLF_RE.sub("\n", text)


def _merge_env(env: dict[str, str | None] | None) -> dict[str, str] | None:
    if env is None:
        return None
    merged = os.environ.copy()
    for key, value in env.items():
        if value is None:
            merged.pop(key, None)
        else:
            merged[key] = value
    return merged


def run(
    *args: Any,
    stdin: bytes | str = b"",
    cwd: str | os.PathLike[str] | None = None,
    env: dict[str, str | None] | None = None,
    timeout: float = 30,
) -> Result:
    """``kingsejong`` 실행 파일을 인자와 함께 실행하고 결과를 돌려준다."""
    stdin_bytes = stdin.encode("utf-8") if isinstance(stdin, str) else stdin
    cmd = [_binary(), *(str(arg) for arg in args)]
    try:
        proc = subprocess.run(
            cmd,
            input=stdin_bytes,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            cwd=cwd,
            env=_merge_env(env),
            timeout=timeout,
            check=False,
        )
    except subprocess.TimeoutExpired as exc:
        raise Timeout(f"command timed out after {timeout}s") from exc

    return Result(
        code=proc.returncode,
        out=_clean_text(proc.stdout),
        err=_clean_text(proc.stderr),
        raw_out=proc.stdout,
        raw_err=proc.stderr,
    )


def _read_exact(stream: Any, length: int) -> bytes:
    chunks: list[bytes] = []
    remaining = length
    while remaining > 0:
        chunk = stream.read(remaining)
        if not chunk:
            break
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


class Lsp:
    """``kingsejong --lsp`` 와 JSON-RPC(LSP)로 대화하는 클라이언트.

    반드시 ``with`` 문으로 사용해 테스트가 끝나거나 실패해도 서버 프로세스를 정리한다.
    """

    def __init__(
        self,
        timeout: float | None = None,
        *,
        cwd: str | os.PathLike[str] | None = None,
        env: dict[str, str | None] | None = None,
    ) -> None:
        self.timeout: float = (
            _read_default_timeout() if timeout is None else float(timeout)
        )
        self.notes: list[dict[str, Any]] = []
        self._next_id: int = 1
        self._eof: bool = False
        self._queue: queue.Queue[tuple[str, Any]] = queue.Queue()
        self._write_queue: queue.Queue[tuple[bytes, threading.Event] | None] = (
            queue.Queue()
        )
        self._write_closed = threading.Event()
        self._stderr_chunks: list[bytes] = []

        self.p: subprocess.Popen[bytes] = subprocess.Popen(
            [_binary(), "--lsp"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            cwd=cwd,
            env=_merge_env(env),
        )
        self._writer = threading.Thread(target=self._write_loop, daemon=True)
        self._writer.start()
        self._reader = threading.Thread(target=self._read_loop, daemon=True)
        self._reader.start()
        self._stderr_drainer = threading.Thread(
            target=self._drain_stderr, daemon=True
        )
        self._stderr_drainer.start()

    def __enter__(self) -> Lsp:
        return self

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        self._cleanup()

    def _write_loop(self) -> None:
        stream = self.p.stdin
        if stream is None:
            self._write_closed.set()
            return
        try:
            while True:
                item = self._write_queue.get()
                if item is None:
                    return
                data, done = item
                try:
                    if stream.closed:
                        return
                    stream.write(data)
                    stream.flush()
                except (BrokenPipeError, OSError, ValueError):
                    # 이미 끝난 서버에 쓰다 나는 오류는 숨기고, 이어지는 읽기가 EOF 예외를 낸다.
                    return
                finally:
                    done.set()
        finally:
            self._write_closed.set()
            # 쓰기 스레드 종료 시점에 큐에 남아 대기 중인 호출을 모두 깨운다.
            while True:
                try:
                    pending = self._write_queue.get_nowait()
                except queue.Empty:
                    break
                if pending is not None:
                    pending[1].set()

    def _drain_stderr(self) -> None:
        stream = self.p.stderr
        if stream is None:
            return
        try:
            while True:
                chunk = stream.read(4096)
                if not chunk:
                    break
                self._stderr_chunks.append(chunk)
        except OSError:
            pass

    def _read_loop(self) -> None:
        stream = self.p.stdout
        if stream is None:
            self._queue.put(("eof", None))
            return
        try:
            while True:
                headers: dict[str, str] = {}
                saw_header = False
                while True:
                    line = stream.readline()
                    if not line:
                        self._queue.put(("eof", None))
                        return
                    # Windows 텍스트 모드 stdout 이 \r\r\n 을 내보내도 빈 줄을 인식한다.
                    stripped = line.rstrip(b"\r\n")
                    if not stripped:
                        if saw_header:
                            break
                        continue
                    saw_header = True
                    if b":" in stripped:
                        key, val = stripped.split(b":", 1)
                        k = key.strip().lower().decode("ascii", errors="replace")
                        v = val.strip().decode("ascii", errors="replace")
                        headers[k] = v

                length_str = headers.get("content-length")
                if length_str is None:
                    self._queue.put(
                        (
                            "error",
                            AssertionError(
                                f"missing Content-Length header: {headers}"
                            ),
                        )
                    )
                    return

                length = int(length_str)
                body = _read_exact(stream, length)
                if len(body) < length:
                    self._queue.put(("eof", None))
                    return
                message = json.loads(body.decode("utf-8"))
                self._queue.put(("msg", message))
        except Exception as exc:  # noqa: BLE001
            self._queue.put(("error", exc))

    def _cleanup(self) -> None:
        self._write_queue.put(None)

        # 쓰는 스레드가 파이프에 막혀 있어도 교착하지 않도록 프로세스를 먼저 끝낸다.
        if self.p.poll() is None:
            try:
                self.p.terminate()
                self.p.wait(timeout=1.0)
            except subprocess.TimeoutExpired:
                self.p.kill()
                self.p.wait()
            except OSError:
                pass
        else:
            try:
                self.p.wait(timeout=1.0)
            except (subprocess.TimeoutExpired, OSError):
                pass

        self._writer.join(timeout=1.0)
        self._reader.join(timeout=1.0)
        self._stderr_drainer.join(timeout=1.0)

        # 스레드가 버퍼 잠금을 놓은 뒤에만 파이프를 닫는다.
        for stream, thread in (
            (self.p.stdin, self._writer),
            (self.p.stdout, self._reader),
            (self.p.stderr, self._stderr_drainer),
        ):
            if stream is not None and not stream.closed and not thread.is_alive():
                try:
                    stream.close()
                except OSError:
                    pass

    def raw(self, data: bytes) -> None:
        """규약에 어긋난 바이트열을 포함해 서버 표준 입력에 순서대로 보낸다.

        데이터가 파이프에 다 쓰일 때까지 ``self.timeout`` 한도 안에서 기다리며,
        한도를 넘으면 ``Timeout("no message from the server")`` 를 던진다.
        쓰기 스레드가 이미 끝났거나 서버가 닫힌 경우에는 기다리지 않고 돌아온다.
        """
        if self._write_closed.is_set():
            return
        done = threading.Event()
        self._write_queue.put((data, done))
        if self._write_closed.is_set():
            return
        if not done.wait(timeout=self.timeout):
            raise Timeout("no message from the server")

    def _send(self, payload: dict[str, Any]) -> None:
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        header = f"Content-Length: {len(body)}\r\n\r\n".encode("ascii")
        self.raw(header + body)

    def receive(self) -> dict[str, Any]:
        """서버가 보낸 다음 JSON-RPC 메시지 하나를 돌려준다."""
        if self._eof:
            raise AssertionError("the server closed its output")
        try:
            kind, value = self._queue.get(timeout=self.timeout)
        except queue.Empty:
            raise Timeout("no message from the server") from None

        if kind == "eof":
            self._eof = True
            raise AssertionError("the server closed its output")
        if kind == "error":
            if isinstance(value, BaseException):
                raise value
            raise AssertionError(str(value))
        return value

    def notify(self, method: str, params: Any = None) -> None:
        """응답을 기대하지 않는 JSON-RPC 알림을 보낸다."""
        payload: dict[str, Any] = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            payload["params"] = params
        self._send(payload)

    def request(
        self,
        method: str,
        params: Any = None,
        id: Any = None,
    ) -> dict[str, Any]:
        """요청을 보내고 같은 ``id`` 의 응답 전체를 돌려준다.

        응답 전에 도착한 알림 등 다른 메시지는 ``notes`` 에 차례로 쌓는다.
        """
        if id is None:
            req_id: Any = self._next_id
            self._next_id += 1
        else:
            req_id = id

        payload: dict[str, Any] = {
            "jsonrpc": "2.0",
            "id": req_id,
            "method": method,
        }
        if params is not None:
            payload["params"] = params
        self._send(payload)

        while True:
            msg = self.receive()
            if (
                "id" in msg
                and msg["id"] == req_id
                and "method" not in msg
            ):
                return msg
            self.notes.append(msg)

    def initialize(
        self,
        params: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        """``initialize`` 와 ``initialized`` 를 보내고 결과(capabilities 등)를 돌려준다.

        ``params`` 는 LSP ``InitializeParams`` 최상위 필드를 기본값에 얕게 덮어쓴다.
        예: ``client.initialize({"initializationOptions": {"lint": {"enable": False}}})``
        """
        payload: dict[str, Any] = {
            "processId": None,
            "rootUri": None,
            "capabilities": {},
        }
        if params is not None:
            payload = {**payload, **params}
        resp = self.request("initialize", payload)
        if "error" in resp:
            raise AssertionError(f"initialize failed: {resp['error']}")
        self.notify("initialized", {})
        return resp["result"]

    def diagnostics(self, uri: str) -> list[dict[str, Any]]:
        """``uri`` 에 대한 가장 오래된 ``publishDiagnostics`` 목록을 꺼내 돌려준다."""
        for idx, note in enumerate(self.notes):
            if (
                note.get("method") == "textDocument/publishDiagnostics"
                and note.get("params", {}).get("uri") == uri
            ):
                self.notes.pop(idx)
                return note["params"]["diagnostics"]

        while True:
            msg = self.receive()
            if (
                msg.get("method") == "textDocument/publishDiagnostics"
                and msg.get("params", {}).get("uri") == uri
            ):
                return msg["params"]["diagnostics"]
            self.notes.append(msg)

    def open(
        self,
        uri: str,
        text: str,
        language: str = "kingsejong",
    ) -> list[dict[str, Any]]:
        """문서를 열고 그 문서의 진단 목록을 돌려준다."""
        self.notify(
            "textDocument/didOpen",
            {
                "textDocument": {
                    "uri": uri,
                    "languageId": language,
                    "version": 1,
                    "text": text,
                }
            },
        )
        return self.diagnostics(uri)

    def change(
        self,
        uri: str,
        text: str,
        version: int,
    ) -> list[dict[str, Any]]:
        """문서 전체 내용을 바꾸고 갱신된 진단 목록을 돌려준다."""
        self.notify(
            "textDocument/didChange",
            {
                "textDocument": {"uri": uri, "version": version},
                "contentChanges": [{"text": text}],
            },
        )
        return self.diagnostics(uri)

    def close(self, uri: str) -> None:
        """문서를 닫는다."""
        self.notify("textDocument/didClose", {"textDocument": {"uri": uri}})

    def at(
        self,
        method: str,
        uri: str,
        line: int,
        character: int,
        **extra: Any,
    ) -> dict[str, Any]:
        """``textDocument/<method>`` 요청을 특정 위치로 보내고 응답 전체를 돌려준다."""
        params: dict[str, Any] = {
            "textDocument": {"uri": uri},
            "position": {"line": line, "character": character},
        }
        params.update(extra)
        return self.request(f"textDocument/{method}", params)

    def wait(self) -> int:
        """서버가 끝나기를 기다려 종료 코드를 돌려준다. 한도를 넘으면 죽이고 Timeout."""
        try:
            return self.p.wait(timeout=self.timeout)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()
            raise Timeout("the server did not exit") from None

    def finish(self) -> int:
        """``shutdown`` 과 ``exit`` 를 보내고 서버 종료 코드를 돌려준다."""
        self.request("shutdown")
        self.notify("exit")
        return self.wait()

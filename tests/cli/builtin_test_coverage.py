#!/usr/bin/env python3
"""src/ 에 등록된 모든 내장 함수가 tests/ 에 낱말로 나타나는지 확인한다.

등록만 해 두고 아무 시험도 부르지 않는 내장 함수가 다시 생기지 않도록 막는다.
`tests/evaluator/BuiltinRegistrationTest.cpp` 처럼 등록 여부만 보는 파일과
자기 자신은 검사 대상에서 뺀다.

    python3 tests/cli/builtin_test_coverage.py

CMake 가 ctest 항목(builtin-test-coverage)으로 등록한다.
"""
from __future__ import annotations

import io
import re
import sys
import tokenize
from pathlib import Path

CPP_TOKEN_RE = re.compile(
    r'R"([A-Za-z0-9_]*)\(.*?\)\1"'
    r'|"(?:\\.|[^"\\])*"'
    r"|'(?:\\.|[^'\\])*'"
    r"|//[^\n]*"
    r"|/\*.*?\*/",
    re.DOTALL,
)

KSJ_TOKEN_RE = re.compile(
    r'"(?:\\.|[^"\\])*"'
    r"|'(?:\\.|[^'\\])*'"
    r"|//[^\n]*"
    r"|#[^\n]*"
    r"|/\*.*?\*/",
    re.DOTALL,
)

PY_TOKEN_RE = re.compile(
    r'"""(?:\\.|[^\\])*?"""'
    r"|'''(?:\\.|[^\\])*?'''"
    r'|"(?:\\.|[^"\\\n])*"'
    r"|'(?:\\.|[^'\\\n])*'"
    r"|#[^\n]*",
    re.DOTALL,
)

REGISTER_BUILTIN_RE = re.compile(r'\bregisterBuiltin\s*\(\s*"([^"]+)"')

EXCLUDED_REL_PATHS = {
    "tests/evaluator/BuiltinRegistrationTest.cpp",
}

TEST_SUFFIXES = {".cpp", ".ksj", ".py"}


def configure_utf8_streams() -> None:
    """Windows 등 기본 인코딩이 UTF-8 이 아닌 환경에서도 한글 출력이 깨지지 않게 한다."""
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")


def strip_cpp_comments(text: str) -> str:
    def replace(match: re.Match[str]) -> str:
        token = match.group(0)
        if token.startswith("//") or token.startswith("/*"):
            return "\n" if "\n" in token else " "
        return token

    return CPP_TOKEN_RE.sub(replace, text)


def strip_ksj_comments(text: str) -> str:
    def replace(match: re.Match[str]) -> str:
        token = match.group(0)
        if token.startswith("//") or token.startswith("#") or token.startswith("/*"):
            return "\n" if "\n" in token else " "
        return token

    return KSJ_TOKEN_RE.sub(replace, text)


def strip_py_comments(text: str) -> str:
    try:
        tokens = tokenize.generate_tokens(io.StringIO(text).readline)
        out: list[str] = []
        last_line = 1
        last_col = 0
        for tok in tokens:
            if tok.type == tokenize.COMMENT:
                continue
            start_line, start_col = tok.start
            if start_line > last_line:
                out.append("\n" * (start_line - last_line))
                last_col = 0
            if start_col > last_col:
                out.append(" " * (start_col - last_col))
            out.append(tok.string)
            last_line, last_col = tok.end
        return "".join(out)
    except (tokenize.TokenError, IndentationError):
        def replace(match: re.Match[str]) -> str:
            token = match.group(0)
            return " " if token.startswith("#") else token

        return PY_TOKEN_RE.sub(replace, text)


def strip_comments(path: Path, text: str) -> str:
    if path.suffix == ".cpp":
        return strip_cpp_comments(text)
    if path.suffix == ".ksj":
        return strip_ksj_comments(text)
    if path.suffix == ".py":
        return strip_py_comments(text)
    return text


def collect_builtins(src_dir: Path) -> list[str]:
    names: set[str] = set()
    for path in sorted(src_dir.rglob("*.cpp")):
        if not path.is_file():
            continue
        text = strip_cpp_comments(path.read_text(encoding="utf-8", errors="replace"))
        for match in REGISTER_BUILTIN_RE.finditer(text):
            names.add(match.group(1))
    return sorted(names)


def collect_test_words(repo_root: Path, tests_dir: Path, self_path: Path) -> set[str]:
    words: set[str] = set()
    word_re = re.compile(r"\w+", re.UNICODE)
    for path in sorted(tests_dir.rglob("*")):
        if not path.is_file() or path.suffix not in TEST_SUFFIXES:
            continue
        if "__pycache__" in path.parts:
            continue
        if path.resolve() == self_path:
            continue
        rel = path.relative_to(repo_root).as_posix()
        if rel in EXCLUDED_REL_PATHS:
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        cleaned = strip_comments(path, text)
        words.update(word_re.findall(cleaned))
    return words


def main() -> int:
    configure_utf8_streams()
    self_path = Path(__file__).resolve()
    repo_root = self_path.parents[2]
    src_dir = repo_root / "src"
    tests_dir = repo_root / "tests"

    if not src_dir.is_dir() or not tests_dir.is_dir():
        print(f"저장소 경로가 올바르지 않습니다: {repo_root}", file=sys.stderr)
        return 2

    builtins = collect_builtins(src_dir)
    if not builtins:
        print(f"등록된 내장 함수를 찾지 못했습니다: {src_dir}", file=sys.stderr)
        return 2

    words = collect_test_words(repo_root, tests_dir, self_path)
    missing = [name for name in builtins if name not in words]

    for name in missing:
        print(f"시험 없는 내장 함수: {name}")
    print(f"내장 함수 {len(builtins)}개, 시험 없음 {len(missing)}개")
    return 1 if missing else 0


if __name__ == "__main__":
    raise SystemExit(main())

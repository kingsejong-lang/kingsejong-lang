#!/usr/bin/env python3
"""실제로 쓰는 외부 코드와 THIRD_PARTY_NOTICES.md 를 대조한다. 어긋나면 종료 코드 1 이다.

    python3 scripts/check_third_party.py [--root 폴더]

의존성은 CMakeLists.txt 와 cmake/**/*.cmake, include/third_party/, third_party/ 에서 찾는다.
고지의 절은 "- 확인 이름:" 줄에 아래 이름을 적어 의존성과 이어진다.

    cmake:<이름>      FetchContent_Declare, find_package, pkg_check_modules 의 첫 인자
    tool:emscripten   CMake 파일이 EMSCRIPTEN 을 쓴다
    file:<경로>       third_party 폴더의 파일. 여러 파일이면 폴더 경로 하나로 적고, 이때는 버전을 대조하지 않는다
    manual:<이름>     여기서 찾지 못하는 것 (정적으로 연결한 런타임, 옮겨 적은 코드, 글꼴)
    npm:<이름>        라이선스 파일이 없는 npm 패키지 (third-party-licenses.mjs 가 읽는다)

manual: 과 npm: 은 쓰는지 대조하지 않고 전문만 본다.

고지의 제목에 버전이 있으면 실제 버전과 대조한다. 버전은 GIT_TAG, 커밋 SHA 뒤의 주석, URL 의 파일 이름,
헤더의 "…_VERSION" 문자열에서 읽는다. 읽지 못하면 넘어가지 않고 오류로 한다. find_package 는 버전이 없는
것이 보통이라 대조하지 않는다.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path
from typing import NamedTuple

NOTICES = "THIRD_PARTY_NOTICES.md"
EXCLUDED_TITLE = "배포물에 들어가지 않는 것"
VENDOR_DIRS = ("include/third_party", "third_party")
MIN_LICENSE_LENGTH = 500
# 뒤에 붙는 -rc1, -beta.2 도 버전에 든다
VERSION = re.compile(r"\d+(?:\.\d+)+(?:-?[A-Za-z][0-9A-Za-z]*(?:\.\d+)*)?")
VERSION_DEFINE = re.compile(rf'#\s*define\s+\w+_VERSION\s+"v?({VERSION.pattern})')
CMAKE_DEPENDENCY = re.compile(
    r"\b(FetchContent_Declare|find_package|pkg_check_modules|pkg_search_module)\s*\(\s*([^\s()]+)[^()]*", re.I)


class Dependency(NamedTuple):
    where: str
    version: str | None = None
    pinned: bool = False  # 버전을 정해 가져온다. 버전을 읽지 못하면 오류다


def blank_comments(text: str) -> str:
    """CMake 주석을 같은 길이의 공백으로 바꾼다. 위치가 그대로라 줄 번호를 셀 수 있다."""
    return re.sub(r'"(?:\\.|[^"\\])*"|#\[(=*)\[.*?\]\1\]|#[^\n]*',
                  lambda m: m[0] if m[0].startswith('"') else re.sub(r"[^\n]", " ", m[0]), text, flags=re.S)


def fetched_version(call: str, original: str) -> str | None:
    """FetchContent_Declare 가 가져오는 버전. original 은 주석을 지우지 않은 같은 글이다."""
    tag = re.search(r'\bGIT_TAG\s+"?([^\s"]+)', call)
    url = re.search(r'\bURL\s+"?([^\s"]+)', call)
    if tag and re.fullmatch(r"[0-9a-fA-F]{40}", tag[1]):
        source = original[tag.end():].split("\n", 1)[0]
    elif tag:
        source = tag[1]
    elif url:
        source = re.sub(r"\.(?:tar(?:\.\w+)?|t[gbx]z2?|zip|7z)$", "", url[1].rpartition("/")[2])
    else:
        return None
    version = VERSION.search(source)
    return version[0] if version else None


def used_dependencies(root: Path) -> dict[str, Dependency]:
    """확인 이름 -> 의존성. 같은 이름이 여러 번 나오면 처음 것을 쓰되, 버전을 정해 가져오는 선언이 앞선다."""
    used: dict[str, Dependency] = {}
    for path in [root / "CMakeLists.txt", *sorted((root / "cmake").rglob("*.cmake"))]:
        text = path.read_text(encoding="utf-8")
        code = blank_comments(text)

        def where(start: int) -> str:
            return f"{path.relative_to(root).as_posix()}:{code.count(chr(10), 0, start) + 1}"

        for call in CMAKE_DEPENDENCY.finditer(code):
            found = Dependency(where(call.start()))
            if call[1].lower() == "fetchcontent_declare":
                version = fetched_version(call[0], text[call.start():call.end()])
                found = found._replace(version=version, pinned=True)
            name = "cmake:" + call[2].strip('"')
            if name not in used or found.pinned and not used[name].pinned:
                used[name] = found
        emscripten = re.search(r"\bEMSCRIPTEN\b", code)
        if emscripten:
            used.setdefault("tool:emscripten", Dependency(where(emscripten.start())))
    for folder in VENDOR_DIRS:
        for path in sorted((root / folder).rglob("*")):
            if path.is_file() and not path.name.startswith("."):
                name = path.relative_to(root).as_posix()
                define = VERSION_DEFINE.search(path.read_text(encoding="utf-8", errors="replace"))
                used[f"file:{name}"] = Dependency(name, define[1] if define else None, pinned=True)
    return used


def parse_sections(markdown: str) -> list[tuple[str, str, list[str]]]:
    """'## ' 제목마다 (제목, 코드 블록 밖의 글, 코드 블록들). 코드 블록 안의 '## ' 은 제목이 아니다."""
    sections: list[tuple[str, list[str], list[list[str]]]] = [("", [], [])]
    fence = ""
    for line in markdown.splitlines():
        mark = re.match(r"(~{3,}|`{3,})(.*)", line)
        if fence:
            if mark and mark[1].startswith(fence) and not mark[2].strip():
                fence = ""
            else:
                sections[-1][2][-1].append(line)
        elif mark:
            fence = mark[1]
            sections[-1][2].append([])
        elif line.startswith("## "):
            sections.append((line[3:].strip(), [], []))
        else:
            sections[-1][1].append(line)
    return [(title, "\n".join(prose), ["\n".join(b) for b in blocks]) for title, prose, blocks in sections[1:]]


def has_license_text(prose: str, blocks: list[str]) -> bool:
    if re.search(r"^- 라이선스: 퍼블릭 도메인", prose, re.M):
        return True
    return bool(blocks) and all(len(b.strip()) >= MIN_LICENSE_LENGTH and "copyright" in b.lower() for b in blocks)


def read_notices(markdown: str) -> tuple[dict[str, str | None], list[str]]:
    """확인 이름 -> 절 제목(배포물에 들어가지 않는 것은 None), 그리고 절 자체의 오류"""
    listed: dict[str, str | None] = {}
    errors = []
    for title, prose, blocks in parse_sections(markdown):
        if title == EXCLUDED_TITLE:
            listed.update((name, None) for name in re.findall(r"^- `([^`]+)`: *\S", prose, re.M))
            continue
        names = re.search(r"^- 확인 이름: .*", prose, re.M)
        if not names:
            errors.append(f"확인 이름이 없는 절: {title}")
            continue
        listed.update((name, title) for name in re.findall(r"`([^`]+)`", names[0]))
        if not has_license_text(prose, blocks):
            errors.append(f"라이선스 전문이 없는 절: {title}")
    return listed, errors


def find_notice(name: str, listed: dict[str, str | None]) -> str | None:
    """의존성을 다루는 확인 이름. 파일은 그 파일이 든 폴더의 고지로도 된다(third_party 자체는 안 된다)."""
    while name not in listed:
        name = name.rpartition("/")[0]
        if not name or name in (f"file:{folder}" for folder in VENDOR_DIRS):
            return None
    return name


def compare(used: dict[str, Dependency], listed: dict[str, str | None]) -> list[str]:
    errors = []
    matched = set()
    for name, dependency in used.items():
        notice = find_notice(name, listed)
        matched.add(notice)
        if notice is None:
            errors.append(f"고지가 없는 의존성: {name} ({dependency.where})")
            continue
        # 폴더로 적은 고지(notice != name)와 배포물에 들어가지 않는 것은 버전을 대조하지 않는다
        title = listed[notice] if notice == name else None
        noted = VERSION.findall(title or "")
        if noted and dependency.pinned and not dependency.version:
            errors.append(f"버전을 읽을 수 없는 의존성: {name} ({dependency.where})")
        elif title and dependency.version and dependency.version not in noted:
            errors.append(f"버전이 다른 고지: {title} (지금은 {dependency.version})")
    unused = [n for n in listed if n not in matched and not n.startswith(("manual:", "npm:"))]
    return errors + [f"쓰지 않는 의존성의 고지: {name}" for name in unused]


def main() -> int:
    # Windows 의 기본 인코딩은 한글을 출력하지 못한다
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description="외부 코드와 제3자 고지를 대조한다")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1], help="저장소 폴더")
    root = parser.parse_args().root
    for required in (NOTICES, "CMakeLists.txt"):
        if not (root / required).is_file():
            print(f"에러: {required} 가 없습니다", file=sys.stderr)
            return 1

    used = used_dependencies(root)
    listed, errors = read_notices((root / NOTICES).read_text(encoding="utf-8"))
    errors += compare(used, listed)
    for error in errors:
        print(f"에러: {error}", file=sys.stderr)
    print(f"의존성 {len(used)}개 확인, 어긋남 {len(errors)}개")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())

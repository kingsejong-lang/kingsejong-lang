#!/usr/bin/env python3
"""제3자 고지를 다루는 두 스크립트의 정상·오류 사례.

    python3 tests/cli/third_party_test.py

scripts/check_third_party.py 는 작은 저장소를, scripts/third-party-licenses.mjs 는 작은
node_modules 를 임시 폴더에 만들어 돌린다. Node 가 없으면 뒤쪽은 건너뛴다고 출력한다.
세 package.json 의 빌드가 고지를 빠뜨리지 않는지도 본다.
CMake 가 ctest 항목(third-party-scripts)으로 등록한다.
"""
from __future__ import annotations

import json
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SCRIPTS = REPO / "scripts"
NODE = shutil.which("node")
LICENSE = "Copyright (c) 2020 Someone\n" + "Permission is hereby granted, free of charge.\n" * 20

CMAKE = """\
# find_package(Commented)
find_package(SQLite3)  # find_package(Trailing)
FetchContent_Declare(
    json
    GIT_REPOSITORY https://example.com/json.git
    GIT_TAG v3.11.3
)
FetchContent_Declare(googletest GIT_TAG v1.14.0)
message(STATUS "색 # 1")
if(EMSCRIPTEN)
endif()
"""


def section(title: str, name: str, body: str | None = LICENSE, license_name: str = "MIT") -> str:
    text = f"## {title}\n- 확인 이름: `{name}`\n- 라이선스: {license_name}\n"
    return text + (f"~~~text\n{body}~~~\n\n" if body is not None else "\n")


SECTIONS = {
    "json": section("nlohmann/json 3.11.3", "cmake:json"),
    "http": section("cpp-httplib 0.27.0", "file:include/third_party/httplib.h"),
    "emscripten": section("Emscripten", "tool:emscripten"),
    "sqlite": section("SQLite", "cmake:SQLite3", None, "퍼블릭 도메인"),
}
EXCLUDED = "## 배포물에 들어가지 않는 것\n\n- `cmake:googletest`: 테스트에만 쓴다\n"


class TempDirTest(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def write(self, path: str, text: str) -> None:
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")

    def run_script(self, *command: object) -> subprocess.CompletedProcess[str]:
        return subprocess.run([str(c) for c in command], capture_output=True, encoding="utf-8", timeout=60)


class CheckThirdPartyTest(TempDirTest):
    def setUp(self) -> None:
        super().setUp()
        self.write("CMakeLists.txt", CMAKE)
        self.write("include/third_party/httplib.h", '#define CPPHTTPLIB_VERSION "0.27.0"\n')

    def check(self, *errors: str, excluded: str = EXCLUDED, **changed: str) -> None:
        """고지를 쓰고 검사를 돌려 표준 오류가 errors 와 똑같은지 본다. changed 는 바꾸거나 더할 절이다."""
        self.write("THIRD_PARTY_NOTICES.md", "# 고지\n\n" + "".join({**SECTIONS, **changed}.values()) + excluded)
        result = self.run_script(sys.executable, SCRIPTS / "check_third_party.py", "--root", self.root)
        self.assertEqual(result.stderr.splitlines(), [f"에러: {e}" for e in errors])
        self.assertTrue(result.stdout.endswith(f"개 확인, 어긋남 {len(errors)}개\n"), result.stdout)
        self.assertEqual(result.returncode, 1 if errors else 0)

    def test_complete_notices_pass(self) -> None:
        self.check()

    def test_missing_notices_file(self) -> None:
        result = self.run_script(sys.executable, SCRIPTS / "check_third_party.py", "--root", self.root)
        self.assertEqual((result.returncode, result.stderr), (1, "에러: THIRD_PARTY_NOTICES.md 가 없습니다\n"))

    def test_new_cmake_dependencies(self) -> None:
        added = ["find_package(PCRE2)", 'FIND_PACKAGE( "Zlib" REQUIRED)', "pkg_check_modules(CURL libcurl)",
                 "FetchContent_Declare(fmt GIT_TAG 11.0.0)", "find_package(${NAME})"]
        first = CMAKE.count("\n") + 1
        self.write("CMakeLists.txt", CMAKE + "\n".join(added) + "\n")
        names = ["PCRE2", "Zlib", "CURL", "fmt", "${NAME}"]
        self.check(*(f"고지가 없는 의존성: cmake:{n} (CMakeLists.txt:{first + i})" for i, n in enumerate(names)))

    def test_new_dependency_in_cmake_module(self) -> None:
        self.write("cmake/deps/ssl.cmake", "#[[\nfind_package(Old)\n]]\nfind_package(OpenSSL)\n")
        self.check("고지가 없는 의존성: cmake:OpenSSL (cmake/deps/ssl.cmake:4)")

    def test_new_vendored_files(self) -> None:
        self.write("third_party/tiny.c", "int tiny;\n")
        self.write("include/third_party/stb/image.h", "int image;\n")
        self.check("고지가 없는 의존성: file:include/third_party/stb/image.h (include/third_party/stb/image.h)",
                   "고지가 없는 의존성: file:third_party/tiny.c (third_party/tiny.c)")

    def test_vendored_folder_needs_one_section(self) -> None:
        self.write("third_party/lib/a.c", "int a;\n")
        self.write("third_party/lib/src/b.c", "int b;\n")
        self.check(lib=section("lib", "file:third_party/lib"))

    def test_whole_third_party_folder_is_not_a_section(self) -> None:
        self.write("third_party/lib/a.c", "int a;\n")
        self.check("고지가 없는 의존성: file:third_party/lib/a.c (third_party/lib/a.c)",
                   "쓰지 않는 의존성의 고지: file:third_party", all=section("모두", "file:third_party"))

    def test_changed_version(self) -> None:
        for tag in ("v3.12.0", "9cca280a4d0ccf0c08f47a99aa71d1b0e52f8d03 # v3.12.0 (json)"):
            self.write("CMakeLists.txt", CMAKE.replace("GIT_TAG v3.11.3", f"# GIT_TAG v3.11.3\n    GIT_TAG {tag}"))
            self.check("버전이 다른 고지: nlohmann/json 3.11.3 (지금은 3.12.0)")
        self.write("CMakeLists.txt", CMAKE)
        self.write("include/third_party/httplib.h", '#define CPPHTTPLIB_VERSION "0.28.0"\n')
        self.check("버전이 다른 고지: cpp-httplib 0.27.0 (지금은 0.28.0)")

    def replace_json_pin(self, pin: str) -> None:
        self.write("CMakeLists.txt", CMAKE.replace("GIT_TAG v3.11.3", pin))

    def test_prerelease_suffix_is_part_of_the_version(self) -> None:
        for tag in ("3.11.3-rc1", "3.11.3-beta.2", "3.11.3rc1"):
            self.replace_json_pin(f"GIT_TAG v{tag}")
            self.check(f"버전이 다른 고지: nlohmann/json 3.11.3 (지금은 {tag})")
            self.check(json=section(f"nlohmann/json {tag}", "cmake:json"))
        self.write("CMakeLists.txt", CMAKE)
        self.write("include/third_party/httplib.h", '#define CPPHTTPLIB_VERSION "0.27.0-rc1"\n')
        self.check("버전이 다른 고지: cpp-httplib 0.27.0 (지금은 0.27.0-rc1)")

    def test_version_from_url_file_name(self) -> None:
        url = "https://example.com/v9.9.9/json-{}.tar.bz2"
        for version in ("3.11.3", "3.12.0", "3.11.3-rc1"):
            for pin in (f"URL {url.format(version)}\n    URL_HASH SHA256=0", f'URL_HASH SHA256=1.2.3 URL "{url.format(version)}"'):
                self.replace_json_pin(pin)
                self.check(*([] if version == "3.11.3" else [f"버전이 다른 고지: nlohmann/json 3.11.3 (지금은 {version})"]))

    def test_unreadable_version(self) -> None:
        sha = "9cca280a4d0ccf0c08f47a99aa71d1b0e52f8d03"
        line = CMAKE[:CMAKE.index("FetchContent_Declare(\n")].count("\n") + 1
        for pin in (f"GIT_TAG {sha}", f"GIT_TAG {sha} # json", "GIT_TAG develop", "GIT_TAG develop # v3.11.3",
                    "GIT_TAG ${JSON_TAG}", "URL https://example.com/3.11.3/json.tar.xz", "SOURCE_DIR ../json-3.11.3"):
            self.replace_json_pin(pin)
            self.check(f"버전을 읽을 수 없는 의존성: cmake:json (CMakeLists.txt:{line})")
            self.check(json=section("nlohmann/json", "cmake:json"))
        self.write("CMakeLists.txt", CMAKE)
        self.write("include/third_party/httplib.h", "#define CPPHTTPLIB_VERSION_MAJOR 0\n")
        name = "include/third_party/httplib.h"
        self.check(f"버전을 읽을 수 없는 의존성: file:{name} ({name})")

    def test_find_package_needs_no_version(self) -> None:
        self.check(sqlite=section("SQLite 3.45.0", "cmake:SQLite3", None, "퍼블릭 도메인"))

    def test_find_package_does_not_hide_the_fetched_version(self) -> None:
        self.write("CMakeLists.txt", "find_package(json QUIET)\n" + CMAKE.replace("v3.11.3", "v3.12.0"))
        self.check("버전이 다른 고지: nlohmann/json 3.11.3 (지금은 3.12.0)")

    def test_version_is_compared_whole(self) -> None:
        self.check("버전이 다른 고지: nlohmann/json 3.11.30 (지금은 3.11.3)",
                   json=section("nlohmann/json 3.11.30", "cmake:json"))

    def test_missing_license_text(self) -> None:
        no_owner = "Permission is hereby granted, free of charge.\n" * 20
        for body in (None, "MIT License\n", "Copyright (c) 2020 Someone\n", no_owner):
            self.check("라이선스 전문이 없는 절: cpp-httplib 0.27.0",
                       http=section("cpp-httplib 0.27.0", "file:include/third_party/httplib.h", body))

    def test_every_block_needs_license_text(self) -> None:
        self.check("라이선스 전문이 없는 절: Emscripten",
                   emscripten=SECTIONS["emscripten"] + "~~~text\nMIT License\n~~~\n\n")

    def test_public_domain_is_read_from_the_license_line(self) -> None:
        self.check("라이선스 전문이 없는 절: Emscripten",
                   emscripten=section("Emscripten", "tool:emscripten", "MIT\n") + "malloc 은 퍼블릭 도메인이다.\n\n")

    def test_heading_inside_license_text(self) -> None:
        self.check(json=section("nlohmann/json 3.11.3", "cmake:json", "## License\n```\n" + LICENSE))

    def test_section_without_name(self) -> None:
        self.check("확인 이름이 없는 절: 이름 없음", extra="## 이름 없음\n\n설명\n\n")

    def test_unused_notice(self) -> None:
        (self.root / "include/third_party/httplib.h").unlink()
        self.check("쓰지 않는 의존성의 고지: file:include/third_party/httplib.h")

    def test_manual_and_npm_sections_need_only_text(self) -> None:
        self.check(m=section("런타임", "manual:runtime"), n=section("b", "npm:b"))
        self.check("라이선스 전문이 없는 절: 런타임", "라이선스 전문이 없는 절: b",
                   m=section("런타임", "manual:runtime", None), n=section("b", "npm:b", "MIT\n"))

    def test_exclusion_needs_a_reason(self) -> None:
        line = CMAKE[:CMAKE.index("FetchContent_Declare(googletest")].count("\n") + 1
        self.check(f"고지가 없는 의존성: cmake:googletest (CMakeLists.txt:{line})",
                   excluded="## 배포물에 들어가지 않는 것\n\n- `cmake:googletest`:\n")


@unittest.skipUnless(NODE, "node 가 없다")
class CollectNpmLicensesTest(TempDirTest):
    def setUp(self) -> None:
        super().setUp()
        self.out = self.root / "dist/licenses.txt"
        packages = {
            "": {"dependencies": {"a": "1"}, "devDependencies": {"tool": "1", "@s/c": "3"}},
            "node_modules/a": {"version": "1.0.0", "license": "MIT", "dependencies": {"b": "2"}},
            "node_modules/a/node_modules/b": {"version": "2.0.0", "license": "ISC"},
            "node_modules/b": {"version": "1.5.0", "license": "ISC", "dev": True},
            "node_modules/@s/c": {"version": "3.0.0", "license": "MIT", "dev": True, "dependencies": {"b": "1"}},
            "node_modules/tool": {"version": "1.0.0", "license": "MIT", "dev": True},
        }
        self.write("package-lock.json", json.dumps({"packages": packages}))
        self.write("node_modules/a/LICENSE", "Copyright A\n")
        self.write("node_modules/a/ThirdPartyNotices.txt", "Copyright A-inner\n")
        self.write("node_modules/a/node_modules/b/licence.md", "Copyright B2\n")
        self.write("node_modules/b/COPYING", "Copyright B1\n")
        self.write("node_modules/@s/c/LICENSE.txt", "Copyright C\n")
        self.write("node_modules/tool/LICENSE", "Copyright Tool\n")

    def collect(self, *options: object) -> subprocess.CompletedProcess[str]:
        return self.run_script(NODE, SCRIPTS / "third-party-licenses.mjs", self.root, self.out, *options)

    def assert_collected(self, result: subprocess.CompletedProcess[str], packages: list[str]) -> str:
        self.assertEqual((result.stderr, result.stdout), ("", f"제3자 라이선스: 패키지 {len(packages)}개\n"))
        self.assertEqual(result.returncode, 0)
        text = self.out.read_text(encoding="utf-8")
        rule = "=" * 78
        lines = text.splitlines()
        self.assertEqual([lines[i + 1] for i in range(len(lines) - 2) if lines[i] == lines[i + 2] == rule], packages)
        return text

    def assert_failed(self, result: subprocess.CompletedProcess[str], message: str) -> None:
        self.assertEqual((result.returncode, result.stderr), (1, f"에러: {message}\n"))
        self.assertFalse(self.out.exists())

    def test_collects_production_dependencies(self) -> None:
        text = self.assert_collected(self.collect(), ["a 1.0.0 (MIT)", "b 2.0.0 (ISC)"])
        rule = "=" * 78
        self.assertEqual(text, f"{rule}\na 1.0.0 (MIT)\n{rule}\n\nCopyright A\n\nCopyright A-inner\n\n"
                               f"{rule}\nb 2.0.0 (ISC)\n{rule}\n\nCopyright B2\n")

    def test_roots(self) -> None:
        text = self.assert_collected(self.collect("--roots", "a!,@s/c"),
                                     ["@s/c 3.0.0 (MIT)", "a 1.0.0 (MIT)", "b 1.5.0 (ISC)"])
        self.assertNotIn("Copyright B2", text)

    def test_notices_come_first(self) -> None:
        self.write("notices.md", "# 고지\n")
        text = self.assert_collected(self.collect("--notices", self.root / "notices.md"),
                                     ["a 1.0.0 (MIT)", "b 2.0.0 (ISC)"])
        self.assertTrue(text.startswith("# 고지\n"))

    def test_missing_license_fails_without_output(self) -> None:
        path = self.root / "node_modules/a/node_modules/b/licence.md"
        path.write_text("\n", encoding="utf-8")
        self.assert_failed(self.collect(), "라이선스 파일이 없습니다: b@2.0.0")
        path.unlink()
        self.write("node_modules/a/node_modules/b/NOTICE", "This product includes B.\n")
        self.assert_failed(self.collect(), "라이선스 파일이 없습니다: b@2.0.0")

    def test_fallback_section_replaces_missing_license(self) -> None:
        (self.root / "node_modules/a/node_modules/b/licence.md").unlink()
        other = "## 이름 없음\n~~~text\nOTHER\n~~~\n\n## 다른 것\n- 확인 이름: `npm:bb`\n~~~text\nOTHER\n~~~\n"
        self.write("n.md", "## b\n- 확인 이름: `npm:b`\n~~~text\n## B\nCopyright B2\n~~~\n\n" + other)
        text = self.assert_collected(self.collect("--fallback", self.root / "n.md"), ["a 1.0.0 (MIT)", "b 2.0.0 (ISC)"])
        self.assertIn("## B\nCopyright B2\n", text)
        self.assertNotIn("OTHER", text)
        self.out.unlink()
        self.write("n.md", "## b\n- 확인 이름: `npm:b`\n\n본문 없음\n\n" + other)
        self.assert_failed(self.collect("--fallback", self.root / "n.md"), "라이선스 파일이 없습니다: b@2.0.0")

    def test_aliased_package_uses_its_real_name(self) -> None:
        packages = {"": {"dependencies": {"alias": "npm:@s/real@4"}},
                    "node_modules/alias": {"name": "@s/real", "version": "4.0.0", "license": "MIT"}}
        self.write("package-lock.json", json.dumps({"packages": packages}))
        self.write("n.md", section("alias", "npm:alias", "WRONG\n") + section("real", "npm:@s/real", "Copyright R\n"))
        text = self.assert_collected(self.collect("--fallback", self.root / "n.md"), ["@s/real 4.0.0 (MIT)"])
        self.assertIn("Copyright R", text)
        self.assertNotIn("WRONG", text)

    def test_unknown_root_and_empty_result(self) -> None:
        self.assert_failed(self.collect("--roots", "a,none"), "잠금 파일에 없는 패키지입니다: none")
        self.write("package-lock.json", json.dumps({"packages": {"": {"devDependencies": {"tool": "1"}}}}))
        self.assert_failed(self.collect(), "모을 패키지가 없습니다. --roots 로 고르거나 dependencies 에 적으세요")


class BuildScriptsTest(unittest.TestCase):
    """빌드 명령에서 고지가 빠져도 빌드는 성공하므로 저장소의 package.json 을 직접 본다."""

    def assert_collects(self, package: str, script: str, output: str, notices: bool) -> None:
        manifest = json.loads((REPO / package / "package.json").read_text(encoding="utf-8"))
        # 앞 명령과 && 로 이어져야 모으기에 실패했을 때 빌드도 실패한다
        last = shlex.split(manifest["scripts"][script].split("&&")[-1])
        self.assertEqual(last[:4], ["node", "../scripts/third-party-licenses.mjs", ".", output])
        self.assertFalse({"||", ";", "|", "&"} & set(last), last)
        if notices:
            self.assertIn("--notices", last)
            self.assertEqual(last[last.index("--notices") + 1], "../THIRD_PARTY_NOTICES.md")

    def test_web_build(self) -> None:
        self.assert_collects("web", "build", "dist/THIRD_PARTY_LICENSES.txt", notices=True)

    def test_site_build(self) -> None:
        self.assert_collects("site", "build", ".vitepress/dist/THIRD_PARTY_LICENSES.txt", notices=True)

    def test_vscode_extension_prepublish(self) -> None:
        self.assert_collects("vscode-extension", "vscode:prepublish", "THIRD_PARTY_LICENSES.txt", notices=False)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
    if not NODE:
        print("건너뜀: node 가 없어 third-party-licenses.mjs 를 시험하지 않는다", flush=True)
    unittest.main()

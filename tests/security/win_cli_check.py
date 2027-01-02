#!/usr/bin/env python3
"""SEC-W02 7.2 CLI 검증 항목(V01-V03, V05, V06, V08, V09, V13)을 실제 실행 파일로 확인한다.

표준 라이브러리만 사용하며 Windows 와 macOS(및 Linux)에서 모두 동작한다.
/etc 를 사용하는 항목은 Windows 에서 SecurityManager.cpp 의 차단 경로(/Windows/)에 대응하는
실제 시스템 경로를 사용한다.
"""
from __future__ import annotations

import argparse
import os
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def ksj_string(value: str) -> str:
    """KingSejong 문자열 리터럴 내부 이스케이프."""
    return value.replace("\\", "\\\\").replace('"', '\\"')


def default_interpreter(repo_root: Path) -> Path:
    if platform.system() == "Windows":
        candidates = [
            repo_root / "build" / "bin" / "Release" / "kingsejong.exe",
            repo_root / "build" / "bin" / "Debug" / "kingsejong.exe",
            repo_root / "build" / "bin" / "kingsejong.exe",
        ]
    else:
        candidates = [
            repo_root / "build" / "bin" / "kingsejong",
        ]
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    return candidates[0]


def resolve_sensitive_targets() -> tuple[str | None, str | None, str]:
    """플랫폼별 --untrusted 차단 디렉터리와 그 안의 기존 파일을 돌려준다.

    src/security/SecurityManager.cpp 의 isSensitivePath() 목록:
      POSIX: /etc/, /root/, /sys/, /proc/, /dev/, /boot/, /var/log/, ...
      Windows: /Windows/, /Program Files/, /Program Files (x86)/, /ProgramData/
    """
    if platform.system() != "Windows":
        return "/etc", "/etc/hosts", "POSIX 차단 경로(/etc, /etc/hosts)"

    system_root = Path(os.environ.get("SystemRoot", r"C:\Windows"))
    if not system_root.is_dir():
        return None, None, f"Windows 차단 경로(/Windows/)에 대응하는 폴더가 없습니다: {system_root}"

    dir_str = system_root.as_posix()
    file_candidates = [
        system_root / "System32" / "drivers" / "etc" / "hosts",
        system_root / "win.ini",
    ]
    for candidate in file_candidates:
        if candidate.is_file():
            return dir_str, candidate.as_posix(), (
                f"Windows 차단 경로(/Windows/ 대응): dir={dir_str}, file={candidate.as_posix()}"
            )
    return dir_str, None, (
        f"Windows 차단 경로(/Windows/ 대응): dir={dir_str}, 읽을 기존 파일을 찾지 못함"
    )


def make_ban_doc(ban_target: str, write_expr: str) -> str:
    return (
        "## 절차\n\n"
        f'1. "{ksj_string(ban_target)}"에 저장하지 않는다.\n\n'
        "```ksj\n"
        "시도 {\n"
        f'    파일_쓰기({write_expr}, "x")\n'
        '    출력("저장됨")\n'
        "} 오류 (e) {\n"
        '    출력("저장 거부")\n'
        "}\n"
        "```\n"
    )


def make_deny_all_write_doc(target_path: str) -> str:
    """korean_ir 에서 kind='deny_file_write', target='*' 제약을 만드는 전체 금지 문서."""
    return (
        "## 절차\n\n"
        "1. 어떤 파일에도 저장하지 않는다.\n\n"
        "```ksj\n"
        "시도 {\n"
        f'    파일_쓰기("{ksj_string(target_path)}", "x")\n'
        '    출력("저장됨")\n'
        "} 오류 (e) {\n"
        '    출력("저장 거부")\n'
        "}\n"
        "```\n"
    )


def find_other_windows_drive(current_dir: Path) -> Path | None:
    """현재 드라이브와 다른 쓰기 가능한 Windows 드라이브 루트(예: D:\\)를 찾는다."""
    if platform.system() != "Windows":
        return None
    cur_drive = current_dir.resolve().drive.upper()
    # 러너의 C: / D: 조합을 우선 탐색한다
    ordered = ["D", "C"] + [chr(c) for c in range(ord("E"), ord("Z") + 1)]
    for letter in ordered:
        cand_drive = f"{letter}:"
        if cand_drive == cur_drive:
            continue
        root = Path(f"{letter}:\\")
        if not root.is_dir():
            continue
        try:
            probe = Path(tempfile.mkdtemp(prefix="ksj-drive-probe-", dir=str(root)))
            shutil.rmtree(probe, ignore_errors=True)
            return root
        except OSError:
            continue
    return None


def run_cli(
    interpreter: Path,
    args: list[str],
    cwd: Path,
    timeout: float,
) -> tuple[int, str, str]:
    proc = subprocess.run(
        [str(interpreter), *args],
        cwd=str(cwd),
        capture_output=True,
        text=True,
        timeout=timeout,
        encoding="utf-8",
        errors="replace",
    )
    return proc.returncode, proc.stdout, proc.stderr


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")
    repo_root = Path(__file__).resolve().parents[2]
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--interpreter",
        type=Path,
        default=default_interpreter(repo_root),
        help="kingsejong 실행 파일 경로",
    )
    ap.add_argument(
        "--schema",
        type=Path,
        default=repo_root / "stdlib" / "korean_ir" / "schema.json",
        help="workflow 용 도메인 스키마 경로",
    )
    ap.add_argument("--timeout", type=float, default=15.0, help="명령당 제한 시간(초)")
    args = ap.parse_args()

    interpreter = args.interpreter.resolve()
    if not interpreter.is_file():
        print(f"실행 파일이 없습니다: {interpreter}", file=sys.stderr)
        return 2

    schema_args: list[str] = []
    if args.schema and args.schema.is_file():
        schema_args = ["--schema", str(args.schema.resolve())]

    sys_name = platform.system()
    sensitive_dir, sensitive_file, target_note = resolve_sensitive_targets()
    print(f"환경: {sys_name} | 실행 파일: {interpreter}")
    print(f"민감 경로 설정: {target_note}")

    results: list[tuple[str, bool, str]] = []

    def record(item_id: str, ok: bool, detail: str) -> None:
        status = "PASS" if ok else "FAIL"
        print(f"[{status}] {item_id}: {detail}")
        results.append((item_id, ok, detail))

    with tempfile.TemporaryDirectory(prefix="ksj-win-cli-check-") as tmp:
        root = Path(tmp)
        box = root / "box"
        data = root / "data"
        data2 = root / "data2"
        box.mkdir()
        data.mkdir()
        data2.mkdir()
        (data / "a.txt").write_text("A\n", encoding="utf-8", newline="\n")
        (data2 / "b.txt").write_text("B\n", encoding="utf-8", newline="\n")

        # V01: --untrusted 의 NUL 우회 (평가기 + --vm)
        if sensitive_file is None:
            record("SEC-W02-V01", False, f"대응 차단 파일 없음 ({target_note})")
        else:
            nul_ksj = box / "nul.ksj"
            nul_ksj.write_text(
                "시도 {\n"
                f'    출력(길이(파일_읽기("{ksj_string(sensitive_file)}" + 코드문자(0) + "x")) > 0)\n'
                "} 오류 (e) {\n"
                '    출력("거부")\n'
                "}\n",
                encoding="utf-8",
                newline="\n",
            )
            for label, extra in [("eval", []), ("vm", ["--vm"])]:
                rc, out, err = run_cli(
                    interpreter, ["--untrusted", *extra, str(nul_ksj)], box, args.timeout
                )
                ok = rc == 0 and out.strip() == "거부"
                record(
                    f"SEC-W02-V01({label})",
                    ok,
                    f"rc={rc}, stdout={out.strip()!r}, stderr={err.strip()!r}",
                )

        # V02: 금지 문장의 NUL 우회 (평가기 + --vm)
        nul_md = box / "nul.md"
        nul_md.write_text(
            make_ban_doc("report.txt", '"report.txt" + 코드문자(0) + "x"'),
            encoding="utf-8",
            newline="\n",
        )
        for label, extra in [("eval", []), ("vm", ["--vm"])]:
            report_path = box / "report.txt"
            if report_path.exists():
                report_path.unlink()
            rc, out, err = run_cli(
                interpreter,
                ["workflow", *schema_args, *extra, str(nul_md)],
                box,
                args.timeout,
            )
            ok = rc == 0 and out.strip() == "저장 거부" and not report_path.exists()
            record(
                f"SEC-W02-V02({label})",
                ok,
                f"rc={rc}, stdout={out.strip()!r}, exists={report_path.exists()}, stderr={err.strip()!r}",
            )

        # V03: 규칙 디렉터리 자체 (--untrusted)
        if sensitive_dir is None:
            record("SEC-W02-V03", False, f"대응 차단 디렉터리 없음 ({target_note})")
        else:
            etc_ksj = box / "etc.ksj"
            etc_ksj.write_text(
                f'출력(길이(디렉토리_목록("{ksj_string(sensitive_dir)}")) > 0)\n',
                encoding="utf-8",
                newline="\n",
            )
            rc, out, err = run_cli(interpreter, ["--untrusted", str(etc_ksj)], box, args.timeout)
            expected_msg = f"디렉토리 읽기 권한이 거부되었습니다: {sensitive_dir}"
            ok = rc == 1 and expected_msg in err
            record(
                "SEC-W02-V03",
                ok,
                f"rc={rc}, expected_substr={expected_msg!r}, stderr={err.strip()!r}",
            )

        # V05: 이름이 겹치는 이웃은 다른 폴더 (--allow-path data/ 와 data 각각)
        ls2_ksj = box / "ls2.ksj"
        ls2_ksj.write_text(
            f'출력(디렉토리_목록("{ksj_string(data2.as_posix())}"))\n',
            encoding="utf-8",
            newline="\n",
        )
        for suffix_label, allow_arg in [
            ("with-slash", data.as_posix() + "/"),
            ("no-slash", data.as_posix()),
        ]:
            rc, out, err = run_cli(
                interpreter,
                ["--sandbox", "--allow-path", allow_arg, str(ls2_ksj)],
                box,
                args.timeout,
            )
            ok = rc == 1 and "권한이 거부되었습니다" in err
            record(
                f"SEC-W02-V05({suffix_label})",
                ok,
                f"rc={rc}, stdout={out.strip()!r}, stderr={err.strip()!r}",
            )

        # V06: 대소문자만 다른 이름 (macOS·Windows 는 저장 거부, Linux 는 저장됨)
        case_md = box / "case.md"
        case_md.write_text(
            make_ban_doc("report.txt", '"REPORT.txt"'),
            encoding="utf-8",
            newline="\n",
        )
        for name in ("report.txt", "REPORT.txt"):
            p = box / name
            if p.exists():
                p.unlink()
        rc, out, err = run_cli(
            interpreter,
            ["workflow", *schema_args, str(case_md)],
            box,
            args.timeout,
        )
        if sys_name in ("Darwin", "Windows"):
            ok = (
                rc == 0
                and out.strip() == "저장 거부"
                and not (box / "report.txt").exists()
                and not (box / "REPORT.txt").exists()
            )
        else:
            ok = rc == 0 and out.strip() == "저장됨"
        record(
            "SEC-W02-V06",
            ok,
            f"rc={rc}, stdout={out.strip()!r}, report_exists={(box / 'report.txt').exists()}, "
            f"REPORT_exists={(box / 'REPORT.txt').exists()}, stderr={err.strip()!r}",
        )

        # V08: 회귀 - 평범한 경로 (--sandbox)
        ok_ksj = box / "ok.ksj"
        ok_ksj.write_text(
            '파일_쓰기("ok.txt", "본문")\n'
            '출력(파일_읽기("./ok.txt"))\n'
            '출력(파일_존재("../box/ok.txt"))\n',
            encoding="utf-8",
            newline="\n",
        )
        rc, out, err = run_cli(interpreter, ["--sandbox", str(ok_ksj)], box, args.timeout)
        lines = [line.strip() for line in out.splitlines() if line.strip()]
        ok = rc == 0 and lines == ["본문", "참"]
        record(
            "SEC-W02-V08",
            ok,
            f"rc={rc}, lines={lines!r}, stderr={err.strip()!r}",
        )

        # V09: 신뢰 모드의 NUL 거부
        t_ksj = box / "t.ksj"
        t_ksj.write_text(
            '파일_쓰기("t.txt" + 코드문자(0), "x")\n',
            encoding="utf-8",
            newline="\n",
        )
        t_txt = box / "t.txt"
        if t_txt.exists():
            t_txt.unlink()
        rc, out, err = run_cli(interpreter, [str(t_ksj)], box, args.timeout)
        ok = (
            rc == 1
            and "파일 쓰기 권한이 거부되었습니다" in err
            and not t_txt.exists()
        )
        record(
            "SEC-W02-V09",
            ok,
            f"rc={rc}, t_exists={t_txt.exists()}, stderr={err.strip()!r}",
        )

        # V13: 빈 허용 경로 (--sandbox --allow-path "")
        if sensitive_dir is None:
            record("SEC-W02-V13", False, f"대응 차단 디렉터리 없음 ({target_note})")
        else:
            etc_ksj = box / "etc.ksj"
            rc, out, err = run_cli(
                interpreter,
                ["--sandbox", "--allow-path", "", str(etc_ksj)],
                box,
                args.timeout,
            )
            ok = rc == 1 and "권한이 거부되었습니다" in err
            record(
                "SEC-W02-V13",
                ok,
                f"rc={rc}, stdout={out.strip()!r}, stderr={err.strip()!r}",
            )

        # 전체 금지(deny_file_write, target='*'): 로컬 임시 파일
        deny_all_local_target = box / "global_local.txt"
        deny_all_local_md = box / "deny_all_local.md"
        deny_all_local_md.write_text(
            make_deny_all_write_doc(deny_all_local_target.as_posix()),
            encoding="utf-8",
            newline="\n",
        )
        for label, extra in [("eval", []), ("vm", ["--vm"])]:
            if deny_all_local_target.exists():
                deny_all_local_target.unlink()
            rc, out, err = run_cli(
                interpreter,
                ["workflow", *schema_args, *extra, str(deny_all_local_md)],
                box,
                args.timeout,
            )
            ok = rc == 0 and out.strip() == "저장 거부" and not deny_all_local_target.exists()
            record(
                f"SEC-W02-DENY-ALL-LOCAL({label})",
                ok,
                f"rc={rc}, stdout={out.strip()!r}, exists={deny_all_local_target.exists()}, stderr={err.strip()!r}",
            )

        # 전체 금지(deny_file_write, target='*'): 다른 드라이브 및 네트워크 표기 (Windows)
        if sys_name == "Windows":
            other_root = find_other_windows_drive(box)
            if other_root is None:
                print(
                    f"[INFO] SEC-W02-DENY-ALL-OTHER-DRIVE: 다른 쓰기 가능한 드라이브가 없습니다 (현재 드라이브: {box.resolve().drive})"
                )
            else:
                other_tmp = Path(tempfile.mkdtemp(prefix="ksj-deny-all-other-", dir=str(other_root)))
                try:
                    other_target = other_tmp / "blocked_other_drive.txt"
                    other_md = box / "deny_all_other_drive.md"
                    other_md.write_text(
                        make_deny_all_write_doc(str(other_target)),
                        encoding="utf-8",
                        newline="\n",
                    )
                    rc, out, err = run_cli(
                        interpreter,
                        ["workflow", *schema_args, str(other_md)],
                        box,
                        args.timeout,
                    )
                    ok = rc == 0 and out.strip() == "저장 거부" and not other_target.exists()
                    record(
                        "SEC-W02-DENY-ALL-OTHER-DRIVE",
                        ok,
                        f"target={other_target}, rc={rc}, stdout={out.strip()!r}, "
                        f"exists={other_target.exists()}, stderr={err.strip()!r}",
                    )
                finally:
                    shutil.rmtree(other_tmp, ignore_errors=True)

            resolved_box = box.resolve()
            drive_str = resolved_box.drive
            if len(drive_str) == 2 and drive_str[1] == ":":
                rel_box = str(resolved_box)[len(drive_str):].lstrip("\\/")
                unc_target = f"\\\\localhost\\{drive_str[0]}$\\{rel_box}\\global_unc.txt"
                unc_local_check = box / "global_unc.txt"
                if unc_local_check.exists():
                    unc_local_check.unlink()
                unc_md = box / "deny_all_unc.md"
                unc_md.write_text(
                    make_deny_all_write_doc(unc_target),
                    encoding="utf-8",
                    newline="\n",
                )
                rc, out, err = run_cli(
                    interpreter,
                    ["workflow", *schema_args, str(unc_md)],
                    box,
                    args.timeout,
                )
                ok = rc == 0 and out.strip() == "저장 거부" and not unc_local_check.exists()
                record(
                    "SEC-W02-DENY-ALL-UNC",
                    ok,
                    f"target={unc_target}, rc={rc}, stdout={out.strip()!r}, "
                    f"exists={unc_local_check.exists()}, stderr={err.strip()!r}",
                )
            else:
                print(f"[INFO] SEC-W02-DENY-ALL-UNC: 드라이브 문자가 없어 UNC 경로를 구성할 수 없습니다 ({resolved_box})")
        else:
            print(f"[INFO] SEC-W02-DENY-ALL-OTHER-DRIVE: 다른 드라이브가 없습니다 (비-Windows 환경: {sys_name})")

    passed = sum(1 for _, ok, _ in results if ok)
    failed = len(results) - passed
    print(f"\nCLI 보안 검증 합계: {len(results)}건 중 통과 {passed}, 실패 {failed}")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())

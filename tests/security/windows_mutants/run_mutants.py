#!/usr/bin/env python3
"""Apply each Windows security mutant patch, rebuild incrementally, and verify expected failures."""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from pathlib import Path

CTEST_FILTER = "PathNormalization|SecurityManager|DestructiveBoundary"
MAX_DETAIL_LINES_PER_TEST = 20

CTEST_FAILED_SUMMARY_RE = re.compile(r"^\s*\d+\s+-\s+(\S+)\s+\(([^)]+)\)")
CTEST_FAILED_LINE_RE = re.compile(
    r"Test\s+#\d+:\s+(\S+)\s+\.+\*+(Failed|Timeout|Exception|SEGFAULT|Subprocess\s+aborted)"
)
CTEST_NEXT_TEST_RE = re.compile(r"^\s*(Start\s+\d+:|(\d+/\d+\s+)?Test\s+#\d+:|\d+%\s+tests\s+passed)")
CLI_FAIL_RE = re.compile(r"^\[FAIL\]\s+([^:]+):\s*(.*)$")

GTEST_BOILERPLATE_PREFIXES = (
    "Running main() from ",
    "Note: Google Test filter =",
    "[==========]",
    "[----------]",
    "[ RUN      ]",
    "[  PASSED  ]",
    "[  FAILED  ] 1 test, listed below:",
    "1 FAILED TEST",
)

EXPECTED_KILLERS: dict[str, set[str]] = {
    "01_disable_stream_stripping.patch": {
        "DestructiveBoundaryWindowsTest.NtfsAlternateDataStreamDeniedByBlocklistAndReadOnly",
        "DestructiveBoundaryWindowsTest.NtfsStreamVariantsAllOpsDeniedAcrossModes",
        "DestructiveBoundaryWindowsTest.NtfsShortNameMixedWithStreamDeniedAcrossModes",
        "PathNormalizationWindowsTest.MissingTrailingDotAndSpaceAreDenied",
        "PathNormalizationWindowsTest.BlockedLinkCannotBeDeletedViaShortNameOrTrailingDot",
        "PathNormalizationWindowsTest.PrefixedTrailingDotOrSpaceCannotBypassCreateDirectory",
        "PathNormalizationWindowsOracleTest.ReadOracleMatchesActualOpenedFile",
    },
    "02_disable_non_drive_root_denial.patch": {
        "DestructiveBoundaryWindowsTest.UncLocalhostPathDeniedInSandboxBlocklistReadOnly",
        "DestructiveBoundaryWindowsTest.NetworkAndDevicePrefixesAllOpsDeniedAcrossModes",
        "DestructiveBoundaryWindowsTest.VolumeGuidPathAllOpsDeniedAcrossModes",
        "DestructiveBoundaryWindowsTest.UntrustedModeSensitivePathReadDenied",
        "PathNormalizationWindowsTest.ReservedDeviceNamesAreDeniedUnderRestrictions",
    },
    "03_disable_win32_path_canonicalization.patch": {
        "PathNormalizationWindowsTest.MissingTrailingDotAndSpaceAreDenied",
        "PathNormalizationWindowsTest.ReservedDeviceNamesAreDeniedUnderRestrictions",
        "PathNormalizationWindowsTest.PrefixedTrailingDotOrSpaceCannotBypassCreateDirectory",
        "DestructiveBoundaryWindowsTest.DriveRelativePathDeniedInSandboxBlocklistReadOnly",
    },
    "04_disable_entry_long_name_lookup.patch": {
        "PathNormalizationWindowsTest.BlockedLinkCannotBeDeletedViaShortNameOrTrailingDot",
    },
    "05_disable_junction_as_link.patch": {
        "PathNormalizationWindowsTest.DanglingJunctionOutsideSandboxCannotCreateDirectory",
        "PathNormalizationWindowsTest.DanglingSubstituteNameOnlyJunctionIsDeniedByBlocklist",
    },
    "06_revert_deny_all_to_single_drive_root.patch": {
        "win_cli_check:SEC-W02-DENY-ALL-OTHER-DRIVE",
    },
    "07_disable_nt_prefix_translation.patch": {
        "PathNormalizationWindowsTest.DanglingSubstituteNameOnlyJunctionIsDeniedByBlocklist",
    },
    "08_disable_post_resolve_recanonicalization.patch": {
        "PathNormalizationWindowsTest.PrefixedTrailingDotOrSpaceCannotBypassCreateDirectory",
    },
    "09_disable_verbatim_mismatch_denial.patch": {
        "PathNormalizationWindowsTest.SingleFileSandboxRejectsVerbatimNormalizationMismatch",
        "PathNormalizationWindowsTest.TrailingSpaceIntermediateDirCannotEscapeSandbox",
        "PathNormalizationWindowsOracleTest.ReadOracleMatchesActualOpenedFile",
        "PathNormalizationWindowsOracleTest.CreateDirectoryOracleOnlyCreatesInsideAllowedDir",
    },
}


def run_cmd(
    cmd: list[str],
    cwd: Path,
    env: dict[str, str] | None = None,
) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        cmd,
        cwd=str(cwd),
        env=env,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )


def _handle_remove_readonly(func, path, _exc_info) -> None:
    try:
        os.chmod(path, stat.S_IWRITE | stat.S_IREAD)
    except OSError:
        pass
    func(path)


def rmtree_safe(path: Path) -> None:
    if not path.exists():
        return
    target: str | Path = path
    if os.name == "nt":
        resolved = str(path.resolve())
        if len(resolved) >= 2 and resolved[1] == ":" and not resolved.startswith("\\\\?\\"):
            target = "\\\\?\\" + resolved
    try:
        shutil.rmtree(target, onexc=_handle_remove_readonly)
    except TypeError:
        shutil.rmtree(target, onerror=_handle_remove_readonly)
    except OSError as exc:
        print(f"WARNING: failed to remove temp dir {path}: {exc}", file=sys.stderr, flush=True)


def make_isolated_env(temp_dir: Path) -> dict[str, str]:
    env = os.environ.copy()
    temp_str = str(temp_dir.resolve())
    env["TMP"] = temp_str
    env["TEMP"] = temp_str
    env["TMPDIR"] = temp_str
    return env


def _clean_gtest_details(raw_lines: list[str]) -> list[str]:
    filtered: list[str] = []
    for line in raw_lines:
        stripped = line.strip()
        if not stripped:
            continue
        if any(stripped.startswith(prefix) for prefix in GTEST_BOILERPLATE_PREFIXES):
            continue
        filtered.append(line.rstrip())
    chosen = filtered if filtered else [l.rstrip() for l in raw_lines if l.strip()]
    return chosen[:MAX_DETAIL_LINES_PER_TEST]


def parse_ctest_failures(output: str) -> tuple[set[str], dict[str, list[str]]]:
    failed: set[str] = set()
    raw_blocks: dict[str, list[str]] = {}
    in_failed_summary = False
    current_test: str | None = None

    for line in output.splitlines():
        if "The following tests FAILED:" in line:
            in_failed_summary = True
            current_test = None
            continue
        if in_failed_summary:
            m = CTEST_FAILED_SUMMARY_RE.match(line)
            if m:
                failed.add(m.group(1))
                continue
            if line.strip() and not line.startswith("\t") and not line.startswith(" "):
                in_failed_summary = False

        m2 = CTEST_FAILED_LINE_RE.search(line)
        if m2:
            test_name = m2.group(1)
            failed.add(test_name)
            current_test = test_name
            raw_blocks.setdefault(test_name, [])
            continue

        if current_test is not None:
            if CTEST_NEXT_TEST_RE.match(line):
                current_test = None
            else:
                raw_blocks[current_test].append(line)

    details = {name: _clean_gtest_details(lines) for name, lines in raw_blocks.items()}
    return failed, details


def parse_cli_failures(output: str) -> tuple[set[str], dict[str, list[str]]]:
    failed: set[str] = set()
    details: dict[str, list[str]] = {}
    for line in output.splitlines():
        stripped = line.strip()
        m = CLI_FAIL_RE.match(stripped)
        if m:
            name = f"win_cli_check:{m.group(1).strip()}"
            failed.add(name)
            details.setdefault(name, []).append(stripped)
    for name in details:
        details[name] = details[name][:MAX_DETAIL_LINES_PER_TEST]
    return failed, details


def run_security_suite(
    repo: Path,
    build_dir: Path,
    config: str,
    interpreter: Path,
    temp_prefix: str,
) -> tuple[set[str], dict[str, list[str]], int, int]:
    temp_dir = Path(tempfile.mkdtemp(prefix=temp_prefix))
    env = make_isolated_env(temp_dir)
    try:
        ctest_cmd = ["ctest", "-R", CTEST_FILTER, "--output-on-failure"]
        if config:
            ctest_cmd[1:1] = ["-C", config]
        ctest_res = run_cmd(ctest_cmd, build_dir, env=env)
        ctest_out = ctest_res.stdout + "\n" + ctest_res.stderr
        unit_failed, unit_details = parse_ctest_failures(ctest_out)
        if ctest_res.returncode != 0 and not unit_failed:
            fallback = f"ctest_exit_{ctest_res.returncode}"
            unit_failed.add(fallback)
            unit_details[fallback] = [l.rstrip() for l in ctest_out.splitlines() if l.strip()][
                -MAX_DETAIL_LINES_PER_TEST:
            ]

        cli_cmd = [
            sys.executable,
            str(repo / "tests" / "security" / "win_cli_check.py"),
            "--interpreter",
            str(interpreter),
        ]
        cli_res = run_cmd(cli_cmd, repo, env=env)
        cli_out = cli_res.stdout + "\n" + cli_res.stderr
        cli_failed, cli_details = parse_cli_failures(cli_out)
        if cli_res.returncode != 0 and not cli_failed:
            fallback = f"win_cli_check_exit_{cli_res.returncode}"
            cli_failed.add(fallback)
            cli_details[fallback] = [l.rstrip() for l in cli_out.splitlines() if l.strip()][
                -MAX_DETAIL_LINES_PER_TEST:
            ]

        all_details = dict(unit_details)
        all_details.update(cli_details)
        return unit_failed | cli_failed, all_details, ctest_res.returncode, cli_res.returncode
    finally:
        rmtree_safe(temp_dir)


def build_targets(repo: Path, build_dir: Path, config: str, jobs: int | None) -> subprocess.CompletedProcess[str]:
    build_cmd = ["cmake", "--build", str(build_dir), "--target", "kingsejong", "kingsejong_tests"]
    if config:
        build_cmd[3:3] = ["--config", config]
    if jobs is not None and jobs > 0:
        build_cmd.extend(["-j", str(jobs)])
    return run_cmd(build_cmd, repo)


def revert_sources(repo: Path) -> bool:
    res = run_cmd(["git", "checkout", "--", "src/", "include/"], repo)
    if res.returncode != 0:
        print(f"ERROR: failed to revert sources: {res.stderr.strip()}", file=sys.stderr, flush=True)
        return False
    return True


def print_failure_details(test_names: list[str], details: dict[str, list[str]], indent: str = "    ") -> None:
    for test_name in test_names:
        print(f"  - {test_name}", flush=True)
        lines = details.get(test_name, [])
        for detail_line in lines[:MAX_DETAIL_LINES_PER_TEST]:
            print(f"{indent}{detail_line}", flush=True)


def load_expected_killers(expected_file: Path | None) -> dict[str, set[str]]:
    if expected_file is None:
        return {k: set(v) for k, v in EXPECTED_KILLERS.items()}
    data = json.loads(expected_file.read_text(encoding="utf-8"))
    return {str(k): {str(item) for item in v} for k, v in data.items()}


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace", line_buffering=True)
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace", line_buffering=True)

    repo_default = Path(__file__).resolve().parents[3]
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", type=Path, default=repo_default)
    ap.add_argument("--build-dir", type=Path, default=repo_default / "build")
    ap.add_argument("--config", default="Release", help="CMake multi-config name (empty for single-config)")
    ap.add_argument("--interpreter", type=Path, default=None)
    ap.add_argument("--mutants-dir", type=Path, default=Path(__file__).resolve().parent)
    ap.add_argument("--expected-file", type=Path, default=None, help="Optional JSON mapping patch name to expected killer tests")
    ap.add_argument("--jobs", type=int, default=None, help="Optional parallel build jobs (-j)")
    args = ap.parse_args()

    repo = args.repo.resolve()
    build_dir = args.build_dir.resolve()
    mutants_dir = args.mutants_dir.resolve()
    if args.interpreter is not None:
        interpreter = args.interpreter.resolve()
    elif args.config:
        interpreter = build_dir / "bin" / args.config / "kingsejong.exe"
    else:
        interpreter = build_dir / "bin" / "kingsejong"

    expected_map = load_expected_killers(args.expected_file.resolve() if args.expected_file else None)
    patches = sorted(mutants_dir.glob("*.patch"))
    if not patches:
        print(f"No mutant patches found in {mutants_dir}", file=sys.stderr, flush=True)
        return 2

    if not build_dir.is_dir():
        print(f"Build directory not found: {build_dir}", file=sys.stderr, flush=True)
        return 2

    print(f"Running baseline security suite before applying {len(patches)} mutant(s)...", flush=True)
    baseline_failed, baseline_details, base_ctest_rc, base_cli_rc = run_security_suite(
        repo, build_dir, args.config, interpreter, "ksj-mutant-baseline-"
    )
    print(
        f"Baseline: ctest_rc={base_ctest_rc}, cli_rc={base_cli_rc}, "
        f"baseline_failed_count={len(baseline_failed)}",
        flush=True,
    )
    if baseline_failed:
        print_failure_details(sorted(baseline_failed), baseline_details)

    killed: list[str] = []
    survived: list[str] = []
    unexpected: list[str] = []
    contaminated: list[str] = []
    build_errors: list[str] = []
    apply_errors: list[str] = []

    for patch in patches:
        print(f"\n=== Mutant: {patch.name} ===", flush=True)
        expected_set = expected_map.get(patch.name, set())
        if not expected_set:
            print(f"[UNEXPECTED] {patch.name}: no expected killer tests configured", flush=True)
            unexpected.append(patch.name)
            continue

        chk = run_cmd(["git", "apply", "--check", str(patch)], repo)
        if chk.returncode != 0:
            print(f"[APPLY_ERROR] {patch.name}: {chk.stderr.strip()}", flush=True)
            apply_errors.append(patch.name)
            continue

        applied = False
        mutant_status: str | None = None
        new_failed: list[str] = []
        matched_expected: list[str] = []
        extra_failed: list[str] = []
        mutant_details: dict[str, list[str]] = {}
        ctest_rc = 0
        cli_rc = 0

        try:
            ap_res = run_cmd(["git", "apply", str(patch)], repo)
            if ap_res.returncode != 0:
                print(f"[APPLY_ERROR] {patch.name}: {ap_res.stderr.strip()}", flush=True)
                apply_errors.append(patch.name)
                continue
            applied = True

            b_res = build_targets(repo, build_dir, args.config, args.jobs)
            if b_res.returncode != 0:
                print(f"[BUILD_ERROR] {patch.name}: rebuild failed (rc={b_res.returncode})", flush=True)
                tail = "\n".join((b_res.stdout + "\n" + b_res.stderr).splitlines()[-30:])
                print(tail, flush=True)
                mutant_status = "BUILD_ERROR"
            else:
                all_failed, mutant_details, ctest_rc, cli_rc = run_security_suite(
                    repo, build_dir, args.config, interpreter, f"ksj-mutant-{patch.stem}-"
                )
                new_failed_set = all_failed - baseline_failed
                new_failed = sorted(new_failed_set)
                matched_expected = sorted(new_failed_set & expected_set)
                extra_failed = sorted(new_failed_set - expected_set)

                if matched_expected:
                    mutant_status = "KILLED"
                elif new_failed:
                    mutant_status = "UNEXPECTED"
                else:
                    mutant_status = "SURVIVED"
        finally:
            if applied:
                reverted_ok = revert_sources(repo)
                if not reverted_ok:
                    print(f"[CONTAMINATED] {patch.name}: failed to revert sources", flush=True)
                    mutant_status = "CONTAMINATED"
                else:
                    rb_res = build_targets(repo, build_dir, args.config, args.jobs)
                    if rb_res.returncode != 0:
                        print(
                            f"[CONTAMINATED] {patch.name}: post-revert rebuild failed (rc={rb_res.returncode})",
                            flush=True,
                        )
                        tail = "\n".join((rb_res.stdout + "\n" + rb_res.stderr).splitlines()[-30:])
                        print(tail, flush=True)
                        mutant_status = "CONTAMINATED"
                    else:
                        post_failed, post_details, post_ctest_rc, post_cli_rc = run_security_suite(
                            repo, build_dir, args.config, interpreter, f"ksj-postrevert-{patch.stem}-"
                        )
                        if post_failed:
                            print(
                                f"[CONTAMINATED] {patch.name}: post-revert security suite failed "
                                f"(failed={len(post_failed)}, ctest_rc={post_ctest_rc}, cli_rc={post_cli_rc})",
                                flush=True,
                            )
                            print_failure_details(sorted(post_failed), post_details)
                            mutant_status = "CONTAMINATED"

        if mutant_status == "CONTAMINATED":
            contaminated.append(patch.name)
            if new_failed:
                print(
                    f"  (during mutant run: newly_failed={len(new_failed)}, "
                    f"expected_matched={len(matched_expected)}, extra={len(extra_failed)})",
                    flush=True,
                )
                print_failure_details(new_failed, mutant_details)
        elif mutant_status == "BUILD_ERROR":
            build_errors.append(patch.name)
        elif mutant_status == "KILLED":
            killed.append(patch.name)
            print(
                f"[KILLED] {patch.name}: expected_failed={len(matched_expected)}, "
                f"extra_failed={len(extra_failed)}, newly_failed={len(new_failed)} "
                f"(ctest_rc={ctest_rc}, cli_rc={cli_rc}, post_revert=CLEAN)",
                flush=True,
            )
            print_failure_details(matched_expected, mutant_details)
            if extra_failed:
                print(f"  [extra failures ({len(extra_failed)})]", flush=True)
                print_failure_details(extra_failed, mutant_details)
        elif mutant_status == "UNEXPECTED":
            unexpected.append(patch.name)
            print(
                f"[UNEXPECTED] {patch.name}: expected_failed=0, unexpected_failed={len(extra_failed)} "
                f"(ctest_rc={ctest_rc}, cli_rc={cli_rc}, post_revert=CLEAN)",
                flush=True,
            )
            print(f"  Expected at least one of: {', '.join(sorted(expected_set))}", flush=True)
            print_failure_details(extra_failed, mutant_details)
        elif mutant_status == "SURVIVED":
            survived.append(patch.name)
            print(
                f"[SURVIVED] {patch.name}: newly_failed=0 "
                f"(ctest_rc={ctest_rc}, cli_rc={cli_rc}, post_revert=CLEAN)",
                flush=True,
            )
            print(f"  Expected at least one of: {', '.join(sorted(expected_set))}", flush=True)

    print("\n=== Windows Mutation Summary ===", flush=True)
    print(f"Total:        {len(patches)}", flush=True)
    print(f"Killed:       {len(killed)}", flush=True)
    print(f"Survived:     {len(survived)}", flush=True)
    print(f"Unexpected:   {len(unexpected)}", flush=True)
    print(f"Contaminated: {len(contaminated)}", flush=True)
    print(f"Build errors: {len(build_errors)}", flush=True)
    print(f"Apply errors: {len(apply_errors)}", flush=True)
    for label, bucket in [
        ("Survived mutants", survived),
        ("Unexpected-only mutants", unexpected),
        ("Contaminated mutants", contaminated),
        ("Build-error mutants (not counted as killed)", build_errors),
        ("Apply-error mutants (not counted as killed)", apply_errors),
    ]:
        if bucket:
            print(f"{label}:", flush=True)
            for name in bucket:
                print(f"  - {name}", flush=True)

    ok = (
        len(killed) == len(patches)
        and not survived
        and not unexpected
        and not contaminated
        and not build_errors
        and not apply_errors
    )
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())

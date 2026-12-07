#!/usr/bin/env python3
"""Phase 3 Verification Acceptance Gate Runner (V13-V15).

Usage:
  python3 tests/korean_ir/verify_phase3.py --interpreter build/bin/kingsejong --gate ALL
  python3 tests/korean_ir/verify_phase3.py --interpreter build/bin/kingsejong --gate V13
"""

from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import List, Tuple


REPO_ROOT = Path(__file__).resolve().parents[2]
TEST_DIR = Path(__file__).resolve().parent


def run_cmd(cmd: List[str], cwd: Path = REPO_ROOT, timeout: int = 30) -> Tuple[int, str, str]:
    proc = subprocess.run(
        cmd,
        cwd=cwd,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
    )
    return proc.returncode, proc.stdout, proc.stderr


def check_positive_fixture(
    interpreter: Path,
    fixture_name: str,
    expected_name: str,
    tmp_dir: Path,
) -> List[str]:
    errs: List[str] = []
    fx_path = TEST_DIR / "fixtures" / fixture_name
    exp_path = TEST_DIR / "expected" / expected_name
    exp_stdout = exp_path.read_text(encoding="utf-8")

    # Run with default official schema (no --schema flag)
    base_cmd = [str(interpreter), "workflow"]
    rc_eval, out_eval, err_eval = run_cmd([*base_cmd, str(fx_path)])
    if rc_eval != 0 or out_eval != exp_stdout:
        errs.append(
            f"{fixture_name} (Evaluator): rc={rc_eval}, got={out_eval!r}, "
            f"expected={exp_stdout!r}, err={err_eval!r}"
        )

    # VM parity
    rc_vm, out_vm, err_vm = run_cmd([*base_cmd, "--vm", str(fx_path)])
    if rc_vm != rc_eval or out_vm != out_eval:
        errs.append(
            f"{fixture_name} (VM parity): eval=({rc_eval},{out_eval!r}) "
            f"vs vm=({rc_vm},{out_vm!r}, err={err_vm!r})"
        )

    # Lockfile + 1-byte tamper rejection
    lock_file = tmp_dir / f"{fx_path.stem}.ksj.lock"
    rc_l, _, err_l = run_cmd([*base_cmd, "--lock", str(lock_file), str(fx_path)])
    if rc_l != 0 or not lock_file.is_file():
        errs.append(f"{fixture_name}: --lock failed (rc={rc_l}, err={err_l!r})")
    else:
        lock_data = json.loads(lock_file.read_text(encoding="utf-8"))
        expected_sha = hashlib.sha256(fx_path.read_bytes()).hexdigest()
        if lock_data.get("source_sha256") != expected_sha:
            errs.append(f"{fixture_name}: lock sha256 mismatch")
        rc_v, out_v, err_v = run_cmd([*base_cmd, "--verify-lock", str(lock_file), str(fx_path)])
        if rc_v != 0 or out_v != exp_stdout:
            errs.append(f"{fixture_name}: --verify-lock failed ({err_v!r})")
        tampered = tmp_dir / f"{fx_path.stem}_tampered.md"
        tampered.write_bytes(fx_path.read_bytes() + b" ")
        rc_t, _, _ = run_cmd([*base_cmd, "--verify-lock", str(lock_file), str(tampered)])
        if rc_t == 0:
            errs.append(f"{fixture_name}: --verify-lock ACCEPTED tampered source!")

    # Emitted KSJ lint check (0 josa-agreement warnings)
    rc_e, ksj_src, err_e = run_cmd([*base_cmd, "--emit-ksj", str(fx_path)])
    if rc_e == 0:
        ksj_tmp = tmp_dir / f"{fx_path.stem}.ksj"
        ksj_tmp.write_text(ksj_src, encoding="utf-8")
        rc_lint, out_lint, err_lint = run_cmd([str(interpreter), "lint", str(ksj_tmp)])
        _ = rc_lint
        if "josa-agreement" in (out_lint + err_lint):
            errs.append(f"{fixture_name}: emitted KSJ triggered josa-agreement lint warning")
    else:
        errs.append(f"{fixture_name}: --emit-ksj failed (rc={rc_e}, err={err_e!r})")

    return errs


def verify_v13(interpreter: Path, tmp_dir: Path) -> List[str]:
    return check_positive_fixture(
        interpreter,
        "16_phase3_stdlib_and_user_proc.md",
        "16_phase3_stdlib_and_user_proc.out",
        tmp_dir,
    )


def verify_v14(interpreter: Path, tmp_dir: Path) -> List[str]:
    errs = check_positive_fixture(
        interpreter,
        "17_phase3_irregular_and_endings.md",
        "17_phase3_irregular_and_endings.out",
        tmp_dir,
    )

    # Negative checks: unknown verb ('검토한다') and typo verb ('삭재한다') MUST fail
    unknown_md = tmp_dir / "v14_unknown_verb.md"
    unknown_md.write_text("## 절차\n1. 보고서를 검토한다.\n", encoding="utf-8")
    rc_u, _, _ = run_cmd([str(interpreter), "workflow", str(unknown_md)])
    if rc_u == 0:
        errs.append("V14 negative: '검토한다' unexpectedly succeeded")

    typo_md = tmp_dir / "v14_typo_verb.md"
    typo_md.write_text("## 절차\n1. 로그파일을 삭재한다.\n", encoding="utf-8")
    rc_t, _, err_t = run_cmd([str(interpreter), "workflow", str(typo_md)])
    if rc_t == 0:
        errs.append("V14 negative: '삭재한다' unexpectedly succeeded")
    elif "삭제한다" not in err_t:
        errs.append(f"V14 negative: '삭재한다' stderr missing suggestion '삭제한다': {err_t!r}")

    return errs


def verify_v15(interpreter: Path, tmp_dir: Path) -> List[str]:
    errs = check_positive_fixture(
        interpreter,
        "18_phase3_table_event_bullets.md",
        "18_phase3_table_event_bullets.out",
        tmp_dir,
    )

    # Negative: runtime invariant violation on BOTH Evaluator & VM
    inv_fx = TEST_DIR / "fixtures" / "19_phase3_constraint_violation.md"
    rc_inv_eval, _, _ = run_cmd([str(interpreter), "workflow", str(inv_fx)])
    if rc_inv_eval == 0:
        errs.append("19_phase3_constraint_violation.md (Evaluator): expected non-zero exit, got 0")
    rc_inv_vm, _, _ = run_cmd([str(interpreter), "workflow", "--vm", str(inv_fx)])
    if rc_inv_vm == 0:
        errs.append("19_phase3_constraint_violation.md (VM): expected non-zero exit, got 0")

    # Security: '파일을 삭제하지 않는다.' must block deletion of sentinel file in /tmp
    sb_template = (TEST_DIR / "fixtures" / "20_phase3_sandbox_constraint.md").read_text(encoding="utf-8")
    with tempfile.NamedTemporaryFile(
        mode="w", prefix="ksj_p3_sentinel_", suffix=".txt", dir="/tmp", delete=False, encoding="utf-8"
    ) as tf:
        tf.write("SENTINEL_UNTOUCHED")
        sentinel_path = Path(tf.name)

    try:
        sb_md = tmp_dir / "20_sandbox_run.md"
        sb_md.write_text(
            sb_template.replace("/tmp/ksj_phase3_sentinel.txt", str(sentinel_path)),
            encoding="utf-8",
        )
        for mode_label, extra_flags in [("Evaluator", []), ("VM", ["--vm"])]:
            rc_sb, _, _ = run_cmd([str(interpreter), "workflow", *extra_flags, str(sb_md)])
            if rc_sb == 0:
                errs.append(f"20_phase3_sandbox_constraint.md ({mode_label}): expected non-zero exit, got 0")
            if not sentinel_path.is_file() or sentinel_path.read_text(encoding="utf-8") != "SENTINEL_UNTOUCHED":
                errs.append(f"20_phase3_sandbox_constraint.md ({mode_label}): sentinel file was modified or deleted!")
    finally:
        sentinel_path.unlink(missing_ok=True)

    # E02 regression: multi-clause negation scope ambiguity MUST remain AMBIGUITY_ERROR
    e02_md = tmp_dir / "v15_e02_negation_scope.md"
    e02_md.write_text("## 절차\n1. 점수를 정렬하고 출력하지 않는다.\n", encoding="utf-8")
    rc_e02, _, err_e02 = run_cmd([str(interpreter), "workflow", str(e02_md)])
    if rc_e02 == 0:
        errs.append("V15 E02: '점수를 정렬하고 출력하지 않는다.' unexpectedly succeeded")
    elif not any(tok in err_e02 for tok in ("AMBIGUITY", "ambiguity", "모호", "Negation")):
        errs.append(f"V15 E02: stderr missing ambiguity diagnostic: {err_e02!r}")

    return errs


def main() -> int:
    parser = argparse.ArgumentParser(description="Phase 3 Korean IR Verification Gate Runner")
    parser.add_argument("--interpreter", type=Path, required=True, help="Path to compiled kingsejong binary")
    parser.add_argument(
        "--gate",
        choices=["V13", "V14", "V15", "ALL"],
        default="ALL",
        help="Specific Phase 3 gate or ALL",
    )
    args = parser.parse_args()

    if not args.interpreter.is_file():
        print(f"ERROR: interpreter not found: {args.interpreter}", file=sys.stderr)
        return 2

    gates = ["V13", "V14", "V15"] if args.gate == "ALL" else [args.gate]
    runners = {
        "V13": verify_v13,
        "V14": verify_v14,
        "V15": verify_v15,
    }

    all_passed = True
    print(f"=== PHASE 3 ACCEPTANCE GATE REPORT ({args.gate}) ===")
    with tempfile.TemporaryDirectory(prefix="ksj_p3_") as tmp:
        tmp_dir = Path(tmp)
        for gate_name in gates:
            gate_errs = runners[gate_name](args.interpreter, tmp_dir)
            ok = len(gate_errs) == 0
            if not ok:
                all_passed = False
            status = "PASS" if ok else "FAIL"
            summary = "OK" if ok else "; ".join(gate_errs[:3])
            print(f"  [{status}] {gate_name:6s}: {summary}")

    return 0 if all_passed else 1


if __name__ == "__main__":
    raise SystemExit(main())

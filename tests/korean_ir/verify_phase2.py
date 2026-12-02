#!/usr/bin/env python3
"""Phase 2 Verification Acceptance Gate Runner (V8-V12 + Full 50/50 Corpus Parity).

Usage:
  python3 tests/korean_ir/verify_phase2.py --interpreter build/bin/kingsejong --gate ALL
  python3 tests/korean_ir/verify_phase2.py --interpreter build/bin/kingsejong --gate V12
"""

from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any, Dict, List, Tuple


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


def check_corpus_case(
    interpreter: Path,
    schema_path: Path,
    item: Dict[str, Any],
    tmp_dir: Path,
) -> Tuple[bool, str]:
    md_path = tmp_dir / f"{item['id']}.md"
    md_path.write_text(item["source"], encoding="utf-8")
    rc, out, err = run_cmd(
        [str(interpreter), "workflow", "--schema", str(schema_path), "--emit-ksj", str(md_path)]
    )
    exp = item["expected_outcome"]
    if exp == "COMPILED":
        ok = rc == 0 and all(n in out for n in item.get("expected_ksj_contains", []))
        if ok:
            ok = all(f not in out for f in item.get("expected_ksj_not_contains", []))
        return ok, f"{item['id']}: rc={rc}, out={out.strip()!r}, err={err.strip()!r}"
    if exp == "IGNORED_PROSE":
        ok = rc == 0 and out.strip() == ""
        return ok, f"{item['id']}: prose emitted {out!r}"
    ok = rc != 0
    return ok, f"{item['id']}: expected failure ({exp}), got rc={rc}"


def check_fixture(
    interpreter: Path,
    schema_path: Path,
    fx: Dict[str, Any],
    tmp_dir: Path,
) -> List[str]:
    errs: List[str] = []
    fx_path = TEST_DIR / fx["file"]
    flags = fx.get("flags", [])
    base_cmd = [str(interpreter), "workflow", "--schema", str(schema_path), *flags]

    if fx["expected_exit"] == 0:
        exp_stdout = (TEST_DIR / fx["expected_out"]).read_text(encoding="utf-8")

        # Evaluator run
        rc_eval, out_eval, err_eval = run_cmd([*base_cmd, str(fx_path)])
        if rc_eval != 0 or out_eval != exp_stdout:
            errs.append(
                f"{fx['id']} (Evaluator): rc={rc_eval}, got={out_eval!r}, expected={exp_stdout!r}, err={err_eval!r}"
            )

        # Stack VM parity run
        if fx.get("verify_vm_parity"):
            rc_vm, out_vm, err_vm = run_cmd([*base_cmd, "--vm", str(fx_path)])
            if rc_vm != rc_eval or out_vm != out_eval:
                errs.append(
                    f"{fx['id']} (VM parity): eval=({rc_eval},{out_eval!r}) vs vm=({rc_vm},{out_vm!r}, err={err_vm!r})"
                )

        # Lockfile determinism & 1-byte tamper rejection
        if fx.get("verify_lock"):
            lock_file = tmp_dir / f"{fx['id']}.ksj.lock"
            rc_l, _, err_l = run_cmd([*base_cmd, "--lock", str(lock_file), str(fx_path)])
            if rc_l != 0 or not lock_file.is_file():
                errs.append(f"{fx['id']}: --lock failed (rc={rc_l}, err={err_l!r})")
            else:
                lock_data = json.loads(lock_file.read_text(encoding="utf-8"))
                expected_sha = hashlib.sha256(fx_path.read_bytes()).hexdigest()
                if lock_data.get("source_sha256") != expected_sha:
                    errs.append(f"{fx['id']}: lock sha256 mismatch")
                rc_v, out_v, err_v = run_cmd([*base_cmd, "--verify-lock", str(lock_file), str(fx_path)])
                if rc_v != 0 or out_v != exp_stdout:
                    errs.append(f"{fx['id']}: --verify-lock failed ({err_v!r})")
                tampered = tmp_dir / f"{fx['id']}_tampered.md"
                tampered.write_bytes(fx_path.read_bytes() + b" ")
                rc_t, _, _ = run_cmd([*base_cmd, "--verify-lock", str(lock_file), str(tampered)])
                if rc_t == 0:
                    errs.append(f"{fx['id']}: --verify-lock ACCEPTED tampered source!")

        # Emitted KSJ lint check (0 josa-agreement warnings)
        if fx.get("verify_lint"):
            rc_e, ksj_src, _ = run_cmd([*base_cmd, "--emit-ksj", str(fx_path)])
            if rc_e == 0:
                ksj_tmp = tmp_dir / f"{fx['id']}.ksj"
                ksj_tmp.write_text(ksj_src, encoding="utf-8")
                rc_lint, out_lint, err_lint = run_cmd([str(interpreter), "lint", str(ksj_tmp)])
                if "josa-agreement" in (out_lint + err_lint):
                    errs.append(f"{fx['id']}: emitted KSJ triggered josa-agreement lint warning")
            else:
                errs.append(f"{fx['id']}: --emit-ksj failed (rc={rc_e})")
    else:
        rc_neg, _, err_neg = run_cmd([*base_cmd, str(fx_path)])
        if rc_neg == 0:
            errs.append(f"{fx['id']}: expected non-zero exit, got 0")
        elif fx.get("expected_stderr_any"):
            if not any(tok in err_neg for tok in fx["expected_stderr_any"]):
                errs.append(
                    f"{fx['id']}: stderr missing tokens {fx['expected_stderr_any']}: {err_neg!r}"
                )

    return errs


def main() -> int:
    parser = argparse.ArgumentParser(description="Phase 2 Korean IR Verification Gate Runner")
    parser.add_argument("--interpreter", type=Path, required=True, help="Path to compiled kingsejong binary")
    parser.add_argument(
        "--gate",
        choices=["V8", "V9", "V10", "V11", "V12", "ALL"],
        default="ALL",
        help="Specific Phase 2 gate or ALL",
    )
    args = parser.parse_args()

    if not args.interpreter.is_file():
        print(f"ERROR: interpreter not found: {args.interpreter}", file=sys.stderr)
        return 2

    manifest = json.loads((TEST_DIR / "phase2_manifest.json").read_text(encoding="utf-8"))
    schema_path = REPO_ROOT / manifest["schema"]
    corpus = json.loads((REPO_ROOT / manifest["corpus"]).read_text(encoding="utf-8"))
    corpus_by_id = {c["id"]: c for c in corpus}
    fixtures_by_id = {f["id"]: f for f in manifest["fixtures"]}

    selected_gates = list(manifest["gates"].keys()) if args.gate == "ALL" else [args.gate]
    all_passed = True

    print(f"=== PHASE 2 ACCEPTANCE GATE REPORT ({args.gate}) ===")
    with tempfile.TemporaryDirectory(prefix="ksj_p2_") as tmp:
        tmp_dir = Path(tmp)
        for gate_name in selected_gates:
            gate_def = manifest["gates"][gate_name]
            gate_errs: List[str] = []

            for cid in gate_def["corpus_ids"]:
                ok, detail = check_corpus_case(args.interpreter, schema_path, corpus_by_id[cid], tmp_dir)
                if not ok:
                    gate_errs.append(detail)

            for fid in gate_def["fixtures"]:
                gate_errs.extend(check_fixture(args.interpreter, schema_path, fixtures_by_id[fid], tmp_dir))

            ok_gate = len(gate_errs) == 0
            if not ok_gate:
                all_passed = False
            status = "PASS" if ok_gate else "FAIL"
            summary = "OK" if ok_gate else "; ".join(gate_errs[:3])
            print(f"  [{status}] {gate_name:6s}: {summary}")

        if args.gate == "ALL":
            passed_50 = 0
            failed_50: List[str] = []
            for item in corpus:
                ok, detail = check_corpus_case(args.interpreter, schema_path, item, tmp_dir)
                if ok:
                    passed_50 += 1
                else:
                    failed_50.append(detail)
            full_ok = passed_50 == len(corpus)
            if not full_ok:
                all_passed = False
            status = "PASS" if full_ok else "FAIL"
            print(f"  [{status}] FULL50: {passed_50}/{len(corpus)} corpus cases passed")
            for f in failed_50[:5]:
                print(f"    - {f}")

    return 0 if all_passed else 1


if __name__ == "__main__":
    raise SystemExit(main())

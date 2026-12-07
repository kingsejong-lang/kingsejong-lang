#!/usr/bin/env python3
"""Phase 4 Verification Acceptance Gate Runner (V16-V18).

Usage:
  python3 tests/korean_ir/verify_phase4.py --interpreter build/bin/kingsejong --gate ALL
  python3 tests/korean_ir/verify_phase4.py --interpreter build/bin/kingsejong --gate V16
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple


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


def extract_json_object(text: str) -> Optional[Dict[str, Any]]:
    stripped = text.strip()
    if stripped.startswith("{"):
        try:
            obj = json.loads(stripped)
            if isinstance(obj, dict):
                return obj
        except json.JSONDecodeError:
            pass
    start = text.find("{")
    end = text.rfind("}")
    if start != -1 and end > start:
        try:
            obj = json.loads(text[start : end + 1])
            if isinstance(obj, dict):
                return obj
        except json.JSONDecodeError:
            pass
    return None


def verify_v16(interpreter: Path, tmp_dir: Path) -> List[str]:
    errs: List[str] = []

    # 1. --disambiguate JSON emission (>= 2 candidates)
    fx_dis = TEST_DIR / "fixtures" / "21_phase4_disambiguate.md"
    rc_dis, out_dis, err_dis = run_cmd([str(interpreter), "workflow", "--disambiguate", str(fx_dis)])
    report = extract_json_object(out_dis) or extract_json_object(err_dis)
    if report is None:
        errs.append(f"V16 --disambiguate did not emit valid JSON: rc={rc_dis}, out={out_dis!r}, err={err_dis!r}")
    else:
        cands = report.get("candidates", [])
        if not isinstance(cands, list) or len(cands) < 2:
            errs.append(f"V16 --disambiguate expected >= 2 candidates, got {len(cands) if isinstance(cands, list) else cands!r}")

    # 2. --approve-candidate C1 --lock <tmp.lock> + --verify-lock <tmp.lock>
    lock_file = tmp_dir / "disambig.ksj.lock"
    rc_app, _, err_app = run_cmd(
        [str(interpreter), "workflow", "--approve-candidate", "C1", "--lock", str(lock_file), str(fx_dis)]
    )
    if rc_app != 0 or not lock_file.is_file():
        errs.append(f"V16 --approve-candidate C1 --lock failed: rc={rc_app}, err={err_app!r}")
    else:
        lock_data = json.loads(lock_file.read_text(encoding="utf-8"))
        expected_sha = hashlib.sha256(fx_dis.read_bytes()).hexdigest()
        if lock_data.get("source_sha256") != expected_sha:
            errs.append("V16 approved lock source_sha256 mismatch")
        if lock_data.get("deterministic") is not True:
            errs.append(f"V16 approved lock expected deterministic=true, got {lock_data.get('deterministic')!r}")

        for mode_label, extra_flags in [("Evaluator", []), ("VM", ["--vm"])]:
            rc_ver, out_ver, err_ver = run_cmd(
                [str(interpreter), "workflow", "--verify-lock", str(lock_file), *extra_flags, str(fx_dis)]
            )
            if rc_ver != 0 or out_ver != "내부참\n":
                errs.append(
                    f"V16 --verify-lock ({mode_label}) failed: rc={rc_ver}, out={out_ver!r}, err={err_ver!r}"
                )

    # 3. `kingsejong fmt --fix` safe typo convergence & safety boundaries
    fx_fmt = TEST_DIR / "fixtures" / "22_phase4_fmt_fix.md"
    fmt_copy = tmp_dir / "22_fmt_copy.md"
    shutil.copy2(fx_fmt, fmt_copy)
    rc_fmt, _, err_fmt = run_cmd([str(interpreter), "fmt", "--fix", str(fmt_copy)])
    if rc_fmt != 0:
        errs.append(f"V16 fmt --fix failed: rc={rc_fmt}, err={err_fmt!r}")
    else:
        fixed_text = fmt_copy.read_text(encoding="utf-8")
        if "4. 점수들을 정렬한다." not in fixed_text:
            errs.append(f"V16 fmt --fix did not converge safe typo '정력한다' -> '정렬한다':\n{fixed_text}")
        if "설명이므로 점수들을 정력한다 표현이" not in fixed_text:
            errs.append("V16 fmt --fix unexpectedly modified out-of-gate prose")
        if "3. 합겨선은 80이다." not in fixed_text:
            errs.append("V16 fmt --fix unexpectedly modified new definition site '합겨선'")
        if "5. 로그파일을 삭재한다." not in fixed_text:
            errs.append("V16 fmt --fix unexpectedly modified privileged verb '삭재한다'")

    # 4. Validate typo_benchmark.json presence & minimum corpus size
    bench_path = TEST_DIR / "typo_benchmark.json"
    if not bench_path.is_file():
        errs.append("V16 missing tests/korean_ir/typo_benchmark.json")
    else:
        bench_data = json.loads(bench_path.read_text(encoding="utf-8"))
        cases = bench_data.get("cases", [])
        if not isinstance(cases, list) or len(cases) < 50:
            errs.append(f"V16 typo_benchmark.json must contain >= 50 cases, found {len(cases)}")

    return errs


def verify_v17(interpreter: Path, tmp_dir: Path) -> List[str]:
    errs: List[str] = []
    fx_qual = TEST_DIR / "fixtures" / "23_phase4_qualitative_mock.md"
    exp_out = (TEST_DIR / "expected" / "23_phase4_qualitative_mock.out").read_text(encoding="utf-8")

    # 1. Without --allow-qualitative -> must exit non-zero
    rc_no, _, _ = run_cmd([str(interpreter), "workflow", str(fx_qual)])
    if rc_no == 0:
        errs.append("V17: qualitative workflow unexpectedly succeeded without --allow-qualitative")

    # 2. With --allow-qualitative --mock-qualitative -> Evaluator == --vm
    rc_eval, out_eval, err_eval = run_cmd(
        [str(interpreter), "workflow", "--allow-qualitative", "--mock-qualitative", str(fx_qual)]
    )
    if rc_eval != 0 or out_eval != exp_out:
        errs.append(f"V17 (Evaluator): rc={rc_eval}, got={out_eval!r}, expected={exp_out!r}, err={err_eval!r}")

    rc_vm, out_vm, err_vm = run_cmd(
        [str(interpreter), "workflow", "--allow-qualitative", "--mock-qualitative", "--vm", str(fx_qual)]
    )
    if rc_vm != rc_eval or out_vm != out_eval:
        errs.append(
            f"V17 (VM parity): eval=({rc_eval},{out_eval!r}) vs vm=({rc_vm},{out_vm!r}, err={err_vm!r})"
        )

    # 3. Rate limit exceeded + FailureSnapshot JSON
    snap_path = tmp_dir / "v17_snapshot.json"
    rc_lim, _, _ = run_cmd(
        [
            str(interpreter),
            "workflow",
            "--allow-qualitative",
            "--mock-qualitative",
            "--max-qualitative-calls",
            "0",
            "--qualitative-snapshot",
            str(snap_path),
            str(fx_qual),
        ]
    )
    if rc_lim == 0:
        errs.append("V17: --max-qualitative-calls 0 unexpectedly succeeded")
    if not snap_path.is_file():
        errs.append("V17: FailureSnapshot file was not written")
    else:
        snap = json.loads(snap_path.read_text(encoding="utf-8"))
        for key in ("prompt", "provider", "reason", "call_index", "policy_allowed"):
            if key not in snap:
                errs.append(f"V17: FailureSnapshot missing key '{key}'")

    # 4. Qualitative lockfile records deterministic: false and requires --allow-qualitative on verify
    q_lock = tmp_dir / "qual.ksj.lock"
    rc_ql, _, err_ql = run_cmd(
        [str(interpreter), "workflow", "--allow-qualitative", "--mock-qualitative", "--lock", str(q_lock), str(fx_qual)]
    )
    if rc_ql != 0 or not q_lock.is_file():
        errs.append(f"V17: --lock failed: rc={rc_ql}, err={err_ql!r}")
    else:
        q_data = json.loads(q_lock.read_text(encoding="utf-8"))
        if q_data.get("deterministic") is not False:
            errs.append(f"V17: expected deterministic=false in lockfile, got {q_data.get('deterministic')!r}")

        rc_v_denied, _, _ = run_cmd([str(interpreter), "workflow", "--verify-lock", str(q_lock), str(fx_qual)])
        if rc_v_denied == 0:
            errs.append("V17: --verify-lock accepted qualitative lock without --allow-qualitative")

        rc_v_ok, out_v_ok, err_v_ok = run_cmd(
            [
                str(interpreter),
                "workflow",
                "--verify-lock",
                str(q_lock),
                "--allow-qualitative",
                "--mock-qualitative",
                str(fx_qual),
            ]
        )
        if rc_v_ok != 0 or out_v_ok != exp_out:
            errs.append(f"V17: --verify-lock with --allow-qualitative failed: rc={rc_v_ok}, out={out_v_ok!r}, err={err_v_ok!r}")

    return errs


def verify_v18(interpreter: Path, tmp_dir: Path) -> List[str]:
    errs: List[str] = []
    fx_sm = TEST_DIR / "fixtures" / "24_phase4_sourcemap_error.md"
    sm_file = tmp_dir / "sourcemap.json"

    # 1. --emit-sourcemap writes valid SourceMap JSON mapping back to .md line 8
    rc_sm, _, err_sm = run_cmd(
        [str(interpreter), "workflow", "--emit-ksj", "--emit-sourcemap", str(sm_file), str(fx_sm)]
    )
    if rc_sm != 0 or not sm_file.is_file():
        errs.append(f"V18: --emit-sourcemap failed: rc={rc_sm}, err={err_sm!r}")
    else:
        sm_json = json.loads(sm_file.read_text(encoding="utf-8"))
        mappings = sm_json.get("mappings", [])
        if not isinstance(mappings, list) or not mappings:
            errs.append("V18: SourceMap JSON has empty or missing 'mappings'")
        elif not any(isinstance(m, dict) and m.get("md_line") == 8 for m in mappings):
            errs.append(f"V18: SourceMap JSON missing mapping for md_line=8: {mappings!r}")

    # 2. Executing 24_phase4_sourcemap_error.md fails with error referencing .md line 8
    rc_run, _, err_run = run_cmd([str(interpreter), "workflow", str(fx_sm)])
    if rc_run == 0:
        errs.append("V18: 24_phase4_sourcemap_error.md unexpectedly succeeded")
    elif ":8:" not in err_run and "줄 8" not in err_run:
        errs.append(f"V18: error diagnostic did not remap to Markdown line 8: {err_run!r}")

    return errs


def main() -> int:
    parser = argparse.ArgumentParser(description="Phase 4 Korean IR Verification Gate Runner")
    parser.add_argument("--interpreter", type=Path, required=True, help="Path to compiled kingsejong binary")
    parser.add_argument(
        "--gate",
        choices=["V16", "V17", "V18", "ALL"],
        default="ALL",
        help="Specific Phase 4 gate or ALL",
    )
    args = parser.parse_args()

    if not args.interpreter.is_file():
        print(f"ERROR: interpreter not found: {args.interpreter}", file=sys.stderr)
        return 2

    gates = ["V16", "V17", "V18"] if args.gate == "ALL" else [args.gate]
    runners = {
        "V16": verify_v16,
        "V17": verify_v17,
        "V18": verify_v18,
    }

    all_passed = True
    print(f"=== PHASE 4 ACCEPTANCE GATE REPORT ({args.gate}) ===")
    with tempfile.TemporaryDirectory(prefix="ksj_p4_") as tmp:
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

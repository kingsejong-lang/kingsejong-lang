#!/usr/bin/env python3
"""Phase 1 Verification Acceptance Gate Runner (V1-V6).

Modes:
  --self-check
      Validates fixture/manifest integrity and compiles every fixture against the
      reference Python spike (scripts/korean_ir_spike/spike_parser.py) before C++
      Phase 1 implementation exists.
  --interpreter <path/to/kingsejong>
      Runs the full Phase 1 acceptance gate (V1-V6) against the compiled C++
      kingsejong binary, verifying:
        - V1: 50-case corpus parity (--emit-ksj)
        - V2: End-to-end execution parity (Evaluator == Stack VM --vm)
        - V3: Deterministic ksj.lock emission & 1-byte tamper rejection
        - V4: Sandbox & Layer 3 qualitative isolation
        - V5: Zero-guessing ambiguity & typo fail-fast diagnostics
        - V6: Lowered KSJ lint agreement (0 josa-agreement warnings)

Exit code: 0 iff ALL gates pass; non-zero otherwise.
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


def load_manifest() -> Dict[str, Any]:
    return json.loads((TEST_DIR / "manifest.json").read_text(encoding="utf-8"))


def self_check() -> int:
    """Verify manifest, fixtures, expected outputs, and reference spike compilation."""
    sys.path.insert(0, str(REPO_ROOT / "scripts" / "korean_ir_spike"))
    from spike_parser import KoreanProceduralCompiler  # type: ignore

    manifest = load_manifest()
    schema_path = REPO_ROOT / manifest["schema"]
    corpus_path = REPO_ROOT / manifest["corpus"]
    assert schema_path.is_file(), f"Missing schema: {schema_path}"
    assert corpus_path.is_file(), f"Missing corpus: {corpus_path}"

    failures: List[str] = []

    # Check all fixtures compile or fail as specified under the reference spike
    for fx in manifest["fixtures"]:
        fx_file = TEST_DIR / fx["file"]
        if not fx_file.is_file():
            failures.append(f"{fx['id']}: missing fixture file {fx_file}")
            continue
        if fx["expected_exit"] == 0:
            exp_out = TEST_DIR / fx["expected_out"]
            if not exp_out.is_file():
                failures.append(f"{fx['id']}: missing expected output {exp_out}")
                continue

        trace = "--trace-workflow" in fx.get("flags", [])
        compiler = KoreanProceduralCompiler(schema_path, trace_workflow=trace)
        res = compiler.compile_document(fx_file.read_text(encoding="utf-8"))

        if fx["expected_exit"] == 0:
            if res.outcome != "COMPILED":
                failures.append(f"{fx['id']}: expected COMPILED, got {res.outcome} ({res.errors})")
            if res.ksj_code.count("{") != res.ksj_code.count("}"):
                failures.append(f"{fx['id']}: unbalanced braces in lowered KSJ")
            for forbidden in fx.get("must_not_emit", []):
                if forbidden in res.ksj_code:
                    failures.append(f"{fx['id']}: forbidden token '{forbidden}' emitted")
        else:
            exp_outcome = fx.get("expected_spike_outcome")
            if exp_outcome and res.outcome != exp_outcome:
                failures.append(f"{fx['id']}: expected {exp_outcome}, got {res.outcome}")
            if res.outcome == "UNKNOWN_VERB_ERROR":
                err_blob = " ".join(res.errors)
                if not any(tok in err_blob for tok in fx.get("expected_stderr_any", [])):
                    failures.append(f"{fx['id']}: missing expected hint in errors: {res.errors}")

    # Verify V1 50-case corpus baseline against reference spike
    rc, out, err = run_cmd([sys.executable, str(REPO_ROOT / "scripts" / "korean_ir_spike" / "run_spike.py")])
    if rc != 0:
        failures.append(f"Reference spike failed: {err}")

    print("=== PHASE 1 HARNESS SELF-CHECK ===")
    print(f"  Fixtures validated : {len(manifest['fixtures'])}")
    print(f"  Schema & Corpus    : OK ({schema_path.name}, {corpus_path.name})")
    if failures:
        print("  STATUS             : FAIL")
        for f in failures:
            print(f"    - {f}")
        return 1
    print("  STATUS             : PASS (verification harness ready for C++ Phase 1)")
    return 0


def verify_cpp_binary(interpreter: Path) -> int:
    """Run full V1-V6 acceptance gates against compiled C++ kingsejong binary."""
    if not interpreter.is_file():
        print(f"ERROR: interpreter not found: {interpreter}", file=sys.stderr)
        return 2

    manifest = load_manifest()
    schema_path = REPO_ROOT / manifest["schema"]
    corpus = json.loads((REPO_ROOT / manifest["corpus"]).read_text(encoding="utf-8"))

    gate_results: Dict[str, Tuple[bool, str]] = {}

    # ------------------------------------------------------------------
    # V1: 50-case corpus parity via `kingsejong workflow --emit-ksj`
    # ------------------------------------------------------------------
    core_pass = core_total = amb_pass = amb_total = prose_pass = prose_total = 0
    v1_failures: List[str] = []
    with tempfile.TemporaryDirectory(prefix="ksj_v1_") as tmp:
        tmp_dir = Path(tmp)
        for item in corpus:
            md_path = tmp_dir / f"{item['id']}.md"
            md_path.write_text(item["source"], encoding="utf-8")
            rc, out, err = run_cmd(
                [str(interpreter), "workflow", "--schema", str(schema_path), "--emit-ksj", str(md_path)]
            )
            exp = item["expected_outcome"]
            ok = False
            if exp == "COMPILED":
                ok = rc == 0 and all(n in out for n in item.get("expected_ksj_contains", []))
                if ok:
                    ok = all(f not in out for f in item.get("expected_ksj_not_contains", []))
                if item["category"] != "phase2_stretch_unimplemented":
                    core_total += 1
                    core_pass += int(ok)
                    if not ok:
                        v1_failures.append(f"{item['id']}: rc={rc}, err={err.strip()}")
            elif exp == "IGNORED_PROSE":
                prose_total += 1
                ok = rc == 0 and out.strip() == ""
                prose_pass += int(ok)
                if not ok:
                    v1_failures.append(f"{item['id']}: prose emitted code: {out!r}")
            else:
                amb_total += 1
                ok = rc != 0
                amb_pass += int(ok)
                if not ok:
                    v1_failures.append(f"{item['id']}: expected failure ({exp}), got rc=0")

    v1_ok = (core_pass == core_total) and (amb_pass == amb_total) and (prose_pass == prose_total)
    gate_results["V1_CorpusParity"] = (
        v1_ok,
        f"core={core_pass}/{core_total}, amb={amb_pass}/{amb_total}, prose={prose_pass}/{prose_total}",
    )

    # ------------------------------------------------------------------
    # V2, V3, V4, V5, V6: End-to-End Fixtures
    # ------------------------------------------------------------------
    v2_errors: List[str] = []
    v3_errors: List[str] = []
    v4_errors: List[str] = []
    v5_errors: List[str] = []
    v6_errors: List[str] = []

    with tempfile.TemporaryDirectory(prefix="ksj_e2e_") as tmp:
        tmp_dir = Path(tmp)
        for fx in manifest["fixtures"]:
            fx_path = TEST_DIR / fx["file"]
            flags = fx.get("flags", [])
            base_cmd = [str(interpreter), "workflow", "--schema", str(schema_path), *flags]

            # Positive execution fixtures (V2, V3, V6)
            if fx["expected_exit"] == 0:
                exp_stdout = (TEST_DIR / fx["expected_out"]).read_text(encoding="utf-8")

                # Evaluator run
                rc_eval, out_eval, err_eval = run_cmd([*base_cmd, str(fx_path)])
                if rc_eval != 0 or out_eval != exp_stdout:
                    v2_errors.append(
                        f"{fx['id']} (Evaluator): rc={rc_eval}, got={out_eval!r}, expected={exp_stdout!r}, err={err_eval!r}"
                    )

                # VM parity run
                if fx.get("verify_vm_parity"):
                    rc_vm, out_vm, err_vm = run_cmd([*base_cmd, "--vm", str(fx_path)])
                    if rc_vm != rc_eval or out_vm != out_eval:
                        v2_errors.append(
                            f"{fx['id']} (VM parity): eval=({rc_eval},{out_eval!r}) vs vm=({rc_vm},{out_vm!r}, err={err_vm!r})"
                        )

                # V3: Lockfile round-trip + 1-byte tamper detection
                if fx.get("verify_lock"):
                    lock_file = tmp_dir / f"{fx['id']}.ksj.lock"
                    rc_l, _, err_l = run_cmd([*base_cmd, "--lock", str(lock_file), str(fx_path)])
                    if rc_l != 0 or not lock_file.is_file():
                        v3_errors.append(f"{fx['id']}: --lock failed (rc={rc_l}, err={err_l!r})")
                    else:
                        lock_data = json.loads(lock_file.read_text(encoding="utf-8"))
                        expected_sha = hashlib.sha256(fx_path.read_bytes()).hexdigest()
                        if lock_data.get("source_sha256") != expected_sha:
                            v3_errors.append(f"{fx['id']}: lock sha256 mismatch")
                        # Verify unchanged succeeds
                        rc_v, out_v, err_v = run_cmd([*base_cmd, "--verify-lock", str(lock_file), str(fx_path)])
                        if rc_v != 0 or out_v != exp_stdout:
                            v3_errors.append(f"{fx['id']}: --verify-lock failed on unchanged source ({err_v!r})")
                        # Verify 1-byte tamper fails
                        tampered = tmp_dir / f"{fx['id']}_tampered.md"
                        tampered.write_bytes(fx_path.read_bytes() + b" ")
                        rc_t, _, _ = run_cmd([*base_cmd, "--verify-lock", str(lock_file), str(tampered)])
                        if rc_t == 0:
                            v3_errors.append(f"{fx['id']}: --verify-lock ACCEPTED tampered source!")

                # V6: Emitted KSJ lint check (0 josa-agreement warnings)
                if fx.get("verify_lint"):
                    rc_e, ksj_src, _ = run_cmd([*base_cmd, "--emit-ksj", str(fx_path)])
                    if rc_e == 0:
                        ksj_tmp = tmp_dir / f"{fx['id']}.ksj"
                        ksj_tmp.write_text(ksj_src, encoding="utf-8")
                        rc_lint, out_lint, err_lint = run_cmd([str(interpreter), "lint", str(ksj_tmp)])
                        if "josa-agreement" in (out_lint + err_lint):
                            v6_errors.append(f"{fx['id']}: emitted KSJ triggered josa-agreement lint warning")
                    else:
                        v6_errors.append(f"{fx['id']}: --emit-ksj failed (rc={rc_e})")

            # Negative safety fixtures (V4, V5)
            else:
                rc_neg, _, err_neg = run_cmd([*base_cmd, str(fx_path)])
                target_list = v4_errors if fx["id"] == "F09_QUALITATIVE_GATE" else v5_errors
                if rc_neg == 0:
                    target_list.append(f"{fx['id']}: expected non-zero exit, got 0")
                elif fx.get("expected_stderr_any"):
                    if not any(tok in err_neg for tok in fx["expected_stderr_any"]):
                        target_list.append(
                            f"{fx['id']}: stderr missing expected diagnostic tokens {fx['expected_stderr_any']}: {err_neg!r}"
                        )

        # V4 extra: in-gate destructive delete blocked by --sandbox outside allowed path
        sandbox_md = tmp_dir / "sandbox_delete.md"
        sandbox_md.write_text(
            "## 절차\n```ksj\n대상 = \"/etc/hosts\"\n```\n1. 대상을 삭제한다.\n",
            encoding="utf-8",
        )
        rc_sb, _, _ = run_cmd(
            [str(interpreter), "workflow", "--sandbox", "--schema", str(schema_path), str(sandbox_md)]
        )
        if rc_sb == 0:
            v4_errors.append("Sandbox check: destructive delete of /etc/hosts unexpectedly succeeded under --sandbox")

    gate_results["V2_EvaluatorVmParity"] = (not v2_errors, "all positive E2E fixtures match Evaluator == --vm" if not v2_errors else "; ".join(v2_errors[:3]))
    gate_results["V3_LockfileTamper"] = (not v3_errors, "SHA-256 lock + 1-byte tamper rejection OK" if not v3_errors else "; ".join(v3_errors[:3]))
    gate_results["V4_SandboxQualitative"] = (not v4_errors, "sandbox & Layer 3 qualitative isolation OK" if not v4_errors else "; ".join(v4_errors[:3]))
    gate_results["V5_ZeroGuessingSafety"] = (not v5_errors, "ambiguity & typo fail-fast OK" if not v5_errors else "; ".join(v5_errors[:3]))
    gate_results["V6_EmittedKsjLint"] = (not v6_errors, "0 josa-agreement warnings on emitted KSJ" if not v6_errors else "; ".join(v6_errors[:3]))

    print("=== PHASE 1 ACCEPTANCE GATE REPORT (V1-V6) ===")
    all_passed = True
    for gate, (ok, detail) in gate_results.items():
        status = "PASS" if ok else "FAIL"
        if not ok:
            all_passed = False
        print(f"  [{status}] {gate:24s}: {detail}")

    if v1_failures:
        print("\nV1 Failures:")
        for f in v1_failures[:10]:
            print(f"  - {f}")

    return 0 if all_passed else 1


def main() -> int:
    parser = argparse.ArgumentParser(description="Phase 1 Korean IR Verification Gate Runner")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--self-check", action="store_true", help="Validate fixtures and harness against Python spike")
    group.add_argument("--interpreter", type=Path, help="Path to compiled C++ kingsejong binary")
    args = parser.parse_args()

    if args.self_check:
        return self_check()
    return verify_cpp_binary(args.interpreter)


if __name__ == "__main__":
    raise SystemExit(main())

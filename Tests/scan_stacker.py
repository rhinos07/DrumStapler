#!/usr/bin/env python3
"""Run DrumStaplerTest's Stacker preset scan and check its CSV report."""

import argparse
import csv
import math
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import NamedTuple


class Preset(NamedTuple):
    imported: bool
    finite: bool
    peak: float
    rms: float
    missing: int
    notes: str


def read_report(path: Path) -> dict[str, Preset]:
    presets = {}
    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = csv.DictReader(stream, delimiter=";", quoting=csv.QUOTE_NONE)
        required = {"preset", "imported", "finite", "peak_db", "rms_db", "missing", "notes"}
        if not required.issubset(rows.fieldnames or ()):
            raise ValueError(f"{path}: missing scan columns")

        for row in rows:
            name = row["preset"]
            if not name or name in presets or None in row or None in row.values():
                raise ValueError(f"{path}:{rows.line_num}: invalid or duplicate preset row")
            peak, rms = float(row["peak_db"]), float(row["rms_db"])
            missing = int(row["missing"])
            if row["imported"] not in ("0", "1") or row["finite"] not in ("0", "1") or missing < 0:
                raise ValueError(f"{path}:{rows.line_num}: invalid scan flags")
            presets[name] = Preset(
                row["imported"] == "1",
                row["finite"] == "1" and math.isfinite(peak) and math.isfinite(rms),
                peak,
                rms,
                missing,
                row["notes"],
            )
    return presets


def check_presets(presets: dict[str, Preset], expected: int | None) -> bool:
    passed = True
    if not presets:
        print("FAIL: no presets in scan report")
        passed = False
    if expected is not None and len(presets) != expected:
        print(f"FAIL: expected {expected} presets, scanned {len(presets)}")
        passed = False
    for name, preset in presets.items():
        problems = []
        if not preset.imported:
            problems.append("import failed")
        if not preset.finite:
            problems.append("non-finite output")
        if preset.missing:
            problems.append(f"{preset.missing} missing files")
        if preset.imported and preset.finite and preset.peak < -40:
            problems.append(f"peak {preset.peak:.1f} dB is below -40 dB")
        if problems:
            print(f"FAIL: {name}: {', '.join(problems)}")
            passed = False
    return passed


def compare_reports(current: dict[str, Preset], baseline: dict[str, Preset], threshold: float) -> None:
    for name in sorted(current.keys() - baseline.keys()):
        print(f"Added preset: {name}")
    for name in sorted(baseline.keys() - current.keys()):
        print(f"Removed preset: {name}")
    for name in sorted(current.keys() & baseline.keys()):
        before, after = baseline[name], current[name]
        if before.notes != after.notes:
            print(f"Import notes changed: {name}: {before.notes or '(none)'} → {after.notes or '(none)'}")
        if before.imported and after.imported and before.finite and after.finite:
            peak, rms = after.peak - before.peak, after.rms - before.rms
            if max(abs(peak), abs(rms)) >= threshold:
                print(f"Level changed: {name}: peak {peak:+.1f} dB, RMS {rms:+.1f} dB")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scanner", type=Path, help="path to the DrumStaplerTest executable")
    parser.add_argument("stacker_folder", type=Path, help="local folder containing AudioFiles and Presets")
    parser.add_argument("report", type=Path, help="path for the new CSV")
    parser.add_argument("--expect", type=int, help="expected number of presets")
    parser.add_argument("--baseline", type=Path, help="earlier scan CSV for comparison")
    parser.add_argument("--level-delta", type=float, default=3.0, help="report changes at or above this many dB")
    args = parser.parse_args()
    if args.expect is not None and args.expect < 1:
        parser.error("--expect must be positive")
    if not math.isfinite(args.level_delta) or args.level_delta <= 0:
        parser.error("--level-delta must be finite and positive")
    if not (args.stacker_folder / "Presets").is_dir():
        parser.error("stacker_folder must contain a Presets directory")
    if args.baseline and args.baseline.resolve() == args.report.resolve():
        parser.error("--baseline and report must be different files")

    try:
        baseline = read_report(args.baseline) if args.baseline else None
        # A previous CSV must never be treated as the output of a failed scan.
        with tempfile.TemporaryDirectory(dir=args.report.parent) as directory:
            temporary_report = Path(directory) / "scan.csv"
            scan = subprocess.run(
                [str(args.scanner.resolve()), "--scan", str(args.stacker_folder.resolve()),
                 str(temporary_report.resolve())],
                check=False,
            )
            presets = read_report(temporary_report)
            temporary_report.replace(args.report)
    except (OSError, ValueError, csv.Error) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1

    passed = check_presets(presets, args.expect)
    if scan.returncode != 0:
        print(f"FAIL: DrumStaplerTest exited with status {scan.returncode}")
        passed = False
    if baseline is not None:
        compare_reports(presets, baseline, args.level_delta)
    noted = sum(bool(preset.notes) for preset in presets.values())
    print(f"{'PASS' if passed else 'FAIL'}: {len(presets)} presets, {noted} with import notes. Report: {args.report}")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Summarize FED4 pellet-test _P.CSV files.

One block per run (file + RunId + Preset) using RowType == Pellet.
The charge file is raw meter readings, not precomputed charge. Type milliamps
and how long that reading lasted. Repeat rows for the same Preset and RunId
when you have more than one reading. Include the motor-off run as Preset Tid.

    Preset,RunId,Current_mA,Duration_s,Bucket
    Tid,1,51.2,60,
    T1a,1,80.4,40,100
    T1a,1,74.1,145.2,

Charge (mC) = current (mA) * time (s). The script then computes charge per
pellet, motor-only charge above the Tid current, pellets per minute, and
battery life at 100/300/600 pellets per day for 3300/6600/10050 mAh.
"""

import argparse
import csv
import sys
from collections import defaultdict


def percentile(values, pct):
    if not values:
        return float("nan")
    ordered = sorted(values)
    if len(ordered) == 1:
        return ordered[0]
    rank = (len(ordered) - 1) * (pct / 100.0)
    lo = int(rank)
    hi = min(lo + 1, len(ordered) - 1)
    frac = rank - lo
    return ordered[lo] * (1.0 - frac) + ordered[hi] * frac


def fnum(row, name):
    if name not in row:
        return None
    text = (row.get(name) or "").strip()
    if text == "":
        return None
    return float(text)


def col(row, *names):
    folded = {(key or "").strip().lower(): key for key in row.keys()}
    for name in names:
        key = folded.get(name.lower())
        if key is not None:
            return row.get(key)
    return None


def col_num(row, *names):
    text = col(row, *names)
    if text is None:
        return None
    text = str(text).strip()
    if text == "":
        return None
    return float(text)


def reading_charge(row):
    """Return (charge_mC, duration_s, current_mA) for one meter row."""
    duration = col_num(row, "Duration_s", "Time_s", "Seconds", "Duration", "Time")
    minutes = col_num(row, "Time_min", "Duration_min", "Minutes")
    if duration is None and minutes is not None:
        duration = minutes * 60.0
    current = col_num(row, "Current_mA", "mA", "I_mA", "Mean_mA", "I_mean_mA")
    charge = col_num(row, "Q_run_mC", "Q_mC", "Charge_mC")
    if charge is None and current is not None and duration is not None:
        charge = current * duration
    elif current is None and charge is not None and duration not in (None, 0):
        current = charge / duration
    return charge, duration, current


def load_charges(path):
    """Group raw readings by (Preset, RunId). Blank RunId matches any run of that preset."""
    groups = defaultdict(list)
    with open(path, newline="") as handle:
        for row in csv.DictReader(handle):
            preset = (col(row, "Preset") or "").strip()
            run_id = (col(row, "RunId") or "").strip()
            if preset == "" and run_id == "":
                continue
            groups[(preset, run_id)].append(row)
    return groups


def combine_readings(rows):
    charge = 0.0
    duration = 0.0
    have_charge = False
    have_duration = False
    bucket = None
    idle_ma = None
    for row in rows:
        q, t, _i = reading_charge(row)
        if q is not None:
            charge += q
            have_charge = True
        if t is not None:
            duration += t
            have_duration = True
        b = col_num(row, "Bucket", "BucketCount", "Bucket_Count")
        if b is not None:
            bucket = b
        idle = col_num(row, "Idle_mA", "I_idle_mA")
        if idle is not None:
            idle_ma = idle
    return {
        "charge_mC": charge if have_charge else None,
        "duration_s": duration if have_duration else None,
        "current_mA": (charge / duration) if (have_charge and have_duration and duration) else None,
        "bucket": bucket,
        "idle_mA": idle_ma,
    }


def idle_current_ma(charges):
    """Mean mA of every Tid / Idle reading in the charge file."""
    charge = 0.0
    duration = 0.0
    for (preset, _run_id), rows in charges.items():
        if preset.strip().lower() not in ("tid", "idle"):
            continue
        for row in rows:
            q, t, _i = reading_charge(row)
            if q is None or t in (None, 0):
                continue
            charge += q
            duration += t
    if duration == 0:
        return None
    return charge / duration


def lookup_charge(charges, preset, run_id):
    run_id = str(run_id).strip()
    if (preset, run_id) in charges:
        return combine_readings(charges[(preset, run_id)])
    if (preset, "") in charges:
        return combine_readings(charges[(preset, "")])
    return None


def battery_days(q_pellet_mC, pellets_per_day, capacity_mAh, sleep_mA):
    if q_pellet_mC is None:
        return None
    q_mAh = q_pellet_mC / 3600.0
    mah_per_day = sleep_mA * 24.0 + pellets_per_day * q_mAh
    if mah_per_day <= 0:
        return None
    return capacity_mAh / mah_per_day


def main():
    parser = argparse.ArgumentParser(description="Summarize FED4 _P.CSV pellet runs")
    parser.add_argument("csv", nargs="+", help="_P.CSV files")
    parser.add_argument("--charge", help="Meter CSV: Current_mA and Duration_s per reading")
    parser.add_argument("--sleep-ma", type=float, default=4.9,
                        help="Light-sleep current used for battery life (default 4.9 mA)")
    parser.add_argument("--idle-ma", type=float, default=None,
                        help="Motor-off current. Default is the Tid rows in the charge file.")
    args = parser.parse_args()

    charges = load_charges(args.charge) if args.charge else {}
    idle_ma = args.idle_ma if args.idle_ma is not None else idle_current_ma(charges)
    if idle_ma is not None:
        print(f"Idle current {idle_ma:.3f} mA", file=sys.stderr)
    groups = defaultdict(list)
    order = []

    for path in args.csv:
        with open(path, newline="") as handle:
            for row in csv.DictReader(handle):
                if (row.get("RowType") or "") != "Pellet":
                    continue
                key = (path, row.get("RunId", ""), row.get("Preset", ""))
                if key not in groups:
                    order.append(key)
                groups[key].append(row)

    if not order:
        print("No Pellet rows found.", file=sys.stderr)
        return 1

    headers = [
        "File", "RunId", "Preset", "Hopper", "Drive", "StepUs", "Direction", "Jam",
        "N", "IsrLast", "Drops", "MultiPct", "MeanSteps", "P95Steps",
        "MeanMotorMs", "MeanCycleMs", "HardFails", "MinorJams", "Vibrates", "Reversals",
        "MeanGas", "MeanLux", "MeanTempC",
        "Current_mA", "Duration_s", "Q_run_mC", "Q_pellet_mC", "Q_pellet_mAh",
        "Idle_mA", "Q_motor_mC", "Awake_mC", "MotorPct", "AwakePct", "ImprovePct",
        "PelletsPerMin",
        "Life100_3300", "Life100_6600", "Life100_10050",
        "Life300_3300", "Life300_6600", "Life300_10050",
        "Life600_3300", "Life600_6600", "Life600_10050",
    ]
    print(",".join(headers))
    figure_rows = []

    for key in order:
        rows = groups[key]
        path, run_id, preset = key
        steps = [fnum(r, "StepsToPellet") for r in rows]
        steps = [v for v in steps if v is not None]
        motor = [fnum(r, "MotorOnMs") for r in rows]
        motor = [v for v in motor if v is not None]
        cycle = [fnum(r, "CycleMs") for r in rows]
        cycle = [v for v in cycle if v is not None]
        drops = [fnum(r, "DropsThisCycle") or 0 for r in rows]
        multi = sum(1 for v in drops if v > 1)
        hard = sum(fnum(r, "HardFails") or 0 for r in rows)
        minor = sum(fnum(r, "MinorJams") or 0 for r in rows)
        vibrate = sum(fnum(r, "Vibrates") or 0 for r in rows)
        reversals = sum(fnum(r, "Reversals") or 0 for r in rows)
        gas = [fnum(r, "GasResistance") for r in rows]
        gas = [v for v in gas if v is not None and v > 0]
        lux = [fnum(r, "Lux") for r in rows]
        lux = [v for v in lux if v is not None and v >= 0]
        temp = [fnum(r, "Temperature") for r in rows]
        temp = [v for v in temp if v is not None and v > 0]
        isr_vals = [fnum(r, "IsrTotal") for r in rows]
        isr_vals = [v for v in isr_vals if v is not None]
        sample = rows[-1]

        charge = lookup_charge(charges, preset, run_id) if charges else None
        n_cycles = len(rows)
        n_for_charge = n_cycles
        current_s = duration_s = q_run = q_pellet = q_pellet_mAh = ""
        idle_s = q_motor = awake_s = motor_pct = awake_pct = per_min = ""
        q_pellet_v = q_motor_v = None
        lives = [""] * 9
        if charge:
            if charge["bucket"] is not None and charge["bucket"] > 0:
                n_for_charge = charge["bucket"]
            q_run_v = charge["charge_mC"]
            duration_v = charge["duration_s"]
            run_idle = charge["idle_mA"] if charge["idle_mA"] is not None else idle_ma
            if charge["current_mA"] is not None:
                current_s = f"{charge['current_mA']:.3f}"
            if duration_v is not None:
                duration_s = f"{duration_v:.3f}"
                if n_for_charge and duration_v > 0:
                    per_min = f"{(n_for_charge / duration_v * 60.0):.2f}"
            if q_run_v is not None and n_for_charge:
                q_pellet_v = q_run_v / n_for_charge
                q_run = f"{q_run_v:.3f}"
                q_pellet = f"{q_pellet_v:.3f}"
                q_pellet_mAh = f"{(q_pellet_v / 3600.0):.6f}"
                if run_idle is not None and duration_v is not None:
                    idle_s = f"{run_idle:.3f}"
                    q_motor_v = (q_run_v - run_idle * duration_v) / n_for_charge
                    awake_v = q_pellet_v - q_motor_v
                    q_motor = f"{q_motor_v:.3f}"
                    awake_s = f"{awake_v:.3f}"
                    if q_pellet_v > 0:
                        motor_pct = f"{(100.0 * q_motor_v / q_pellet_v):.1f}"
                        awake_pct = f"{(100.0 * awake_v / q_pellet_v):.1f}"
                rates = (100, 300, 600)
                packs = (3300, 6600, 10050)
                lives = []
                for rate in rates:
                    for pack in packs:
                        days = battery_days(q_pellet_v, rate, pack, args.sleep_ma)
                        lives.append(f"{days:.2f}" if days is not None else "")

        def mean(values):
            return f"{(sum(values) / len(values)):.2f}" if values else ""

        out = [
            path,
            run_id,
            preset,
            sample.get("HopperHoles", ""),
            sample.get("DriveMode", ""),
            sample.get("StepUs", ""),
            sample.get("Direction", ""),
            sample.get("JamMode", ""),
            str(len(rows)),
            str(int(isr_vals[-1])) if isr_vals else "",
            str(int(sum(drops))),
            f"{(100.0 * multi / len(rows)):.1f}",
            mean(steps),
            f"{percentile(steps, 95):.1f}" if steps else "",
            mean(motor),
            mean(cycle),
            str(int(hard)),
            str(int(minor)),
            str(int(vibrate)),
            str(int(reversals)),
            mean(gas),
            mean(lux),
            mean(temp),
            current_s,
            duration_s,
            q_run,
            q_pellet,
            q_pellet_mAh,
            idle_s,
            q_motor,
            awake_s,
            motor_pct,
            awake_pct,
            "",
            per_min,
            *lives,
        ]
        figure_rows.append({
            "preset": preset,
            "q_pellet": q_pellet_v,
            "q_motor": q_motor_v,
            "awake": awake_s,
            "motor_pct": motor_pct,
            "awake_pct": awake_pct,
            "out": out,
        })

    baseline = next((row for row in figure_rows if row["preset"] == "M8C2" and row["q_pellet"]), None)
    improve_at = headers.index("ImprovePct")
    if baseline and baseline["q_pellet"]:
        for row in figure_rows:
            if row["q_pellet"] is None:
                continue
            pct = 100.0 * (baseline["q_pellet"] - row["q_pellet"]) / baseline["q_pellet"]
            row["out"][improve_at] = f"{pct:.1f}"
            row["improve"] = pct
    for row in figure_rows:
        print(",".join(row["out"]))
    print_matrix(figure_rows, file=sys.stderr)
    return 0


def print_matrix(rows, file):
    by_preset = {}
    for row in rows:
        if row["preset"] not in by_preset and row["q_pellet"] is not None:
            by_preset[row["preset"]] = row
    order = ("M8C2", "M8C1", "M16C2", "M16C1")
    if not any(name in by_preset for name in order):
        return
    print("\nMatrix, mC per pellet. ImprovePct is versus M8C2.", file=file)
    print("        | 2 coils                         | 1 coil", file=file)
    labels = (("8 holes", "M8C2", "M8C1"), ("16 holes", "M16C2", "M16C1"))
    for label, left, right in labels:
        print(f"{label:8} | {cell_text(by_preset.get(left)):30} | {cell_text(by_preset.get(right))}", file=file)
    print("\nPie slices of Q_pellet: MotorPct is coil energy, AwakePct is the Tid overhead.", file=file)
    for name in order:
        row = by_preset.get(name)
        if row is None:
            continue
        print(
            f"{name}: motor {row['motor_pct'] or '?'}%  awake {row['awake_pct'] or '?'}%",
            file=file,
        )


def cell_text(row):
    if row is None or row["q_pellet"] is None:
        return "not run"
    improve = row.get("improve")
    improve_s = f"{improve:+.1f}%" if improve is not None else ""
    return f"{row['q_pellet']:.1f} mC {improve_s}".strip()


if __name__ == "__main__":
    sys.exit(main())

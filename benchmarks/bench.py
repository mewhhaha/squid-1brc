#!/usr/bin/env python3
"""Interleaved 1BRC benchmark and SHA-256 verification runner."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"


def run_once(cmd: list[str], data_path: Path) -> tuple[float, bytes]:
    t0 = time.perf_counter()
    proc = subprocess.run(
        [*cmd, str(data_path)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
    )
    dt = time.perf_counter() - t0
    return dt, proc.stdout


def cpu_model() -> str:
    try:
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return platform.processor() or "unknown"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("file", nargs="?", default=str(BUILD / "measurements.txt"))
    parser.add_argument("--rounds", type=int, default=5)
    parser.add_argument("--warmup", type=int, default=1)
    parser.add_argument("--threads", type=int, default=0, help="0 = default (all logical CPUs)")
    parser.add_argument("--out", type=Path, default=None)
    parser.add_argument("--only", type=str, default="", help="comma-separated subset of names")
    parser.add_argument("--extra", action="append", default=[], help="extra binary NAME=PATH (repeatable)")
    opts = parser.parse_args()

    data_path = Path(opts.file)
    if not data_path.exists():
        print(f"error: missing dataset {data_path}", file=sys.stderr)
        return 2
    file_bytes = data_path.stat().st_size

    extra = ["-j", str(opts.threads)] if opts.threads > 0 else []
    candidates = [
        ("squid-peak", [str(BUILD / "squid-1brc"), *extra]),
        ("squid-x64", [str(BUILD / "squid-1brc-x64"), *extra]),
        ("ref-c", [str(BUILD / "ref-c"), *extra]),
        ("ref-goose", [str(BUILD / "ref-goose"), *extra]),
        ("ref-rust", [str(BUILD / "ref-rust"), *extra]),
        ("ref-go", [str(BUILD / "ref-go"), *extra]),
    ]
    for spec in opts.extra:
        if "=" not in spec:
            print(f"error: --extra must be NAME=PATH, got {spec!r}", file=sys.stderr)
            return 2
        ename, epath = spec.split("=", 1)
        candidates.insert(0, (ename.strip(), [epath.strip()]))
    if opts.only:
        want = {x.strip() for x in opts.only.split(",") if x.strip()}
        candidates = [(n, c) for n, c in candidates if n in want]
    candidates = [(n, c) for n, c in candidates if Path(c[0]).exists()]
    if not candidates:
        print("error: no built binaries found", file=sys.stderr)
        return 2

    print(f"Dataset: {data_path} ({file_bytes / (1024**3):.2f} GiB / {file_bytes / 1e9:.2f} GB)")
    print(f"CPU:     {cpu_model()} ({os.cpu_count()} logical CPUs)")
    print(f"Threads: {opts.threads or os.cpu_count()}, warmup={opts.warmup}, rounds={opts.rounds}")
    print()

    # Warmup + exact SHA-256 verification across every binary
    expected_out: bytes | None = None
    expected_sha: str = ""
    for w in range(opts.warmup):
        for name, cmd in candidates:
            dt, out = run_once(cmd, data_path)
            sha = hashlib.sha256(out).hexdigest()
            if expected_out is None:
                expected_out = out
                expected_sha = sha
            elif out != expected_out:
                print(f"MISMATCH on warmup {w}: {name} sha={sha[:16]} != {expected_sha[:16]}", file=sys.stderr)
                return 1
            if w == 0:
                print(f"warmup  {name:12s}  {dt:6.3f} s  sha256={sha[:16]}")
    print()

    samples: dict[str, list[float]] = {name: [] for name, _ in candidates}
    for r in range(opts.rounds):
        rotated = candidates[r % len(candidates) :] + candidates[: r % len(candidates)]
        row_parts = []
        for name, cmd in rotated:
            dt, out = run_once(cmd, data_path)
            if out != expected_out:
                print(f"MISMATCH on round {r}: {name}", file=sys.stderr)
                return 1
            samples[name].append(dt)
            row_parts.append(f"{name}={dt:.3f}s")
        print(f"round {r + 1}/{opts.rounds}: " + "  ".join(row_parts))

    print()
    print(f"{'Implementation':14s} {'Median (s)':>10s} {'Min (s)':>9s} {'Max (s)':>9s} {'GB/s':>8s} {'vs C':>8s}")
    print("-" * 64)
    c_med = statistics.median(samples["ref-c"]) if "ref-c" in samples else None
    summary = {}
    for name, _ in candidates:
        xs = samples[name]
        med = statistics.median(xs)
        mn = min(xs)
        mx = max(xs)
        gbps = (file_bytes / 1e9) / med
        ratio = f"{med / c_med:.2f}x" if c_med else "-"
        print(f"{name:14s} {med:10.3f} {mn:9.3f} {mx:9.3f} {gbps:8.2f} {ratio:>8s}")
        summary[name] = {
            "median_s": round(med, 4),
            "min_s": round(mn, 4),
            "max_s": round(mx, 4),
            "gb_per_s": round(gbps, 2),
            "samples_s": [round(x, 4) for x in xs],
        }

    if opts.out:
        payload = {
            "cpu": cpu_model(),
            "logical_cpus": os.cpu_count(),
            "threads": opts.threads or os.cpu_count(),
            "file_bytes": file_bytes,
            "stdout_sha256": expected_sha,
            "warmup": opts.warmup,
            "rounds": opts.rounds,
            "results": summary,
        }
        opts.out.parent.mkdir(parents=True, exist_ok=True)
        opts.out.write_text(json.dumps(payload, indent=2) + "\n")
        print(f"\nWrote {opts.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

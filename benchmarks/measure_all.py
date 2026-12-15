#!/usr/bin/env python3
"""Measure cold compile times and multi-thread scaling for squid-1brc."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"


def time_cmds(prep, cmds: list[list[str]], runs: int = 3) -> dict:
    totals = []
    stage_samples: list[list[float]] = [[] for _ in cmds]
    env = os.environ.copy()
    tmp = BUILD / "tmp"
    tmp.mkdir(parents=True, exist_ok=True)
    env["TMPDIR"] = str(tmp)
    for _ in range(runs):
        prep()
        t_start = time.perf_counter()
        for idx, cmd in enumerate(cmds):
            s0 = time.perf_counter()
            subprocess.run(cmd, cwd=ROOT, env=env, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            stage_samples[idx].append((time.perf_counter() - s0) * 1000.0)
        totals.append((time.perf_counter() - t_start) * 1000.0)
    return {
        "median_ms": round(statistics.median(totals), 1),
        "samples_ms": [round(x, 1) for x in totals],
        "stages_ms": [round(statistics.median(s), 1) for s in stage_samples],
    }


def measure_compile(squid: str, wtime_aot: str) -> dict:
    out = {}

    def rm(path: Path):
        if path.is_dir():
            shutil.rmtree(path, ignore_errors=True)
        else:
            path.unlink(missing_ok=True)

    out["squid-x64"] = time_cmds(
        lambda: [rm(BUILD / "brc.wasm"), rm(BUILD / "aot-x64"), (BUILD / "aot-x64").mkdir(parents=True, exist_ok=True)],
        [
            [squid, "build", "src/main.sq", "build/brc.wasm", "--stack-mb", "4", "--heap-mb", "16", "--transport-mb", "32"],
            [wtime_aot, "build/brc.wasm", "--backend", "x64", "--cdylib", "--guard-pages", "-o", "build/aot-x64/libbrc_x64.so"],
            ["clang", "-O3", "-march=native", "src/host.c", "-Lbuild/aot-x64", "-lbrc_x64", "-Wl,-rpath,$ORIGIN/aot-x64", "-lm", "-lpthread", "-o", "build/squid-1brc-x64"],
        ],
    )
    out["squid-x64"]["stage_names"] = ["squid build", "wtime-aot x64", "clang host link"]

    out["squid-peak"] = time_cmds(
        lambda: [rm(BUILD / "brc.wasm"), rm(BUILD / "aot-c"), (BUILD / "aot-c").mkdir(parents=True, exist_ok=True)],
        [
            [squid, "build", "src/main.sq", "build/brc.wasm", "--stack-mb", "4", "--heap-mb", "16", "--transport-mb", "32"],
            [wtime_aot, "build/brc.wasm", "--backend", "c", "--cdylib", "--guard-pages", "-o", "build/aot-c"],
            ["sh", "-c", "clang -O3 -march=native -ffp-contract=off -DWT_LINEAR_MEMORY_NO_THP=1 -Ibuild/aot-c src/host.c build/aot-c/*.c -lm -lpthread -o build/squid-1brc"],
        ],
    )
    out["squid-peak"]["stage_names"] = ["squid build", "wtime-aot C", "clang -O3"]

    out["ref-goose"] = time_cmds(
        lambda: [rm(BUILD / "goose"), (BUILD / "goose").mkdir(parents=True, exist_ok=True), rm(BUILD / "ref-goose")],
        [
            ["goosew", "ref/goose/main.goose", "--target", "c", "-O2", "-o", "build/goose/main.c"],
            ["clang", "-O3", "-march=native", "build/goose/main.c", "ref/goose/io_shim.c", "-lm", "-lpthread", "-o", "build/ref-goose"],
        ],
    )
    out["ref-goose"]["stage_names"] = ["goosew -> C", "clang -O3"]

    out["ref-c"] = time_cmds(
        lambda: rm(BUILD / "ref-c"),
        [["clang", "-O3", "-march=native", "ref/c/brc.c", "-lpthread", "-o", "build/ref-c"]],
    )
    out["ref-c"]["stage_names"] = ["clang -O3"]

    out["ref-go"] = time_cmds(
        lambda: rm(BUILD / "ref-go"),
        [["sh", "-c", "cd ref/go && go build -o ../../build/ref-go ."]],
    )
    out["ref-go"]["stage_names"] = ["go build"]

    out["ref-rust"] = time_cmds(
        lambda: [rm(ROOT / "ref/rust/target"), rm(BUILD / "ref-rust")],
        [["sh", "-c", 'cd ref/rust && RUSTUP_TOOLCHAIN=1.99.1 RUSTFLAGS="-C target-cpu=native" cargo build --release && cp target/release/ref-rust-1brc ../../build/ref-rust']],
    )
    out["ref-rust"]["stage_names"] = ["cargo --release"]

    for name, d in out.items():
        stages = ", ".join(f"{sn}={sv:.0f}ms" for sn, sv in zip(d["stage_names"], d["stages_ms"]))
        print(f"compile {name:12s} {d['median_ms']:7.1f} ms  ({stages})")
    return out


def measure_scaling(data_path: Path) -> dict:
    file_bytes = data_path.stat().st_size
    thread_counts = [1, 2, 4, 8, 16]
    targets = [
        ("squid-peak", BUILD / "squid-1brc"),
        ("ref-goose", BUILD / "ref-goose"),
        ("ref-c", BUILD / "ref-c"),
    ]
    results: dict[str, dict[str, dict]] = {name: {} for name, _ in targets}
    expected_sha = None
    for t in thread_counts:
        rounds = 2 if t <= 2 else 3
        for name, exe in targets:
            samples = []
            for _ in range(rounds):
                t0 = time.perf_counter()
                proc = subprocess.run([str(exe), "-j", str(t), str(data_path)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True)
                dt = time.perf_counter() - t0
                sha = hashlib.sha256(proc.stdout).hexdigest()
                if expected_sha is None:
                    expected_sha = sha
                elif sha != expected_sha:
                    raise RuntimeError(f"SHA mismatch on {name} -j {t}")
                samples.append(dt)
            med = statistics.median(samples)
            results[name][str(t)] = {
                "median_s": round(med, 4),
                "gb_per_s": round((file_bytes / 1e9) / med, 2),
                "samples_s": [round(x, 4) for x in samples],
            }
            print(f"scaling {name:12s} j={t:2d}  median={med:6.3f}s  ({(file_bytes / 1e9) / med:5.2f} GB/s)")
    return {
        "file_bytes": file_bytes,
        "threads": thread_counts,
        "stdout_sha256": expected_sha,
        "results": results,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--squid", default="squid")
    parser.add_argument("--wtime-aot", default="wtime-aot")
    parser.add_argument("--data", type=Path, default=BUILD / "measurements.txt")
    parser.add_argument("--compile-out", type=Path, default=ROOT / "benchmarks/compile.json")
    parser.add_argument("--scaling-out", type=Path, default=ROOT / "benchmarks/scaling.json")
    parser.add_argument("--skip-compile", action="store_true")
    parser.add_argument("--skip-scaling", action="store_true")
    opts = parser.parse_args()

    if not opts.skip_compile:
        comp = measure_compile(opts.squid, opts.wtime_aot)
        opts.compile_out.write_text(json.dumps(comp, indent=2) + "\n")
        print(f"Wrote {opts.compile_out}")
    if not opts.skip_scaling:
        sc = measure_scaling(opts.data)
        opts.scaling_out.write_text(json.dumps(sc, indent=2) + "\n")
        print(f"Wrote {opts.scaling_out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Independent 1BRC verifier: checks edge cases, 1M rows, and 10k-station spec."""

from __future__ import annotations

import hashlib
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"


def round_mean_tenths(total: int, count: int) -> int:
    """Exact Java Math.round((double)total / count) = floor((2*total + count) / (2*count))."""
    return (2 * total + count) // (2 * count)


def fmt_tenths(v: int) -> str:
    sign = "-" if v < 0 else ""
    av = -v if v < 0 else v
    return f"{sign}{av // 10}.{av % 10}"


def reference_python(path: Path) -> bytes:
    stats: dict[bytes, list[int]] = {}
    with path.open("rb") as f:
        for raw in f:
            line = raw.rstrip(b"\r\n")
            if not line:
                continue
            name, temp_b = line.split(b";", 1)
            neg = temp_b.startswith(b"-")
            digits = temp_b[1:] if neg else temp_b
            whole, frac = digits.split(b".", 1)
            t = int(whole) * 10 + int(frac)
            if neg:
                t = -t
            cur = stats.get(name)
            if cur is None:
                stats[name] = [t, t, t, 1]
            else:
                if t < cur[0]:
                    cur[0] = t
                if t > cur[1]:
                    cur[1] = t
                cur[2] += t
                cur[3] += 1
    parts = []
    for name in sorted(stats.keys()):
        mn, mx, total, count = stats[name]
        mean = round_mean_tenths(total, count)
        parts.append(
            name
            + b"="
            + f"{fmt_tenths(mn)}/{fmt_tenths(mean)}/{fmt_tenths(mx)}".encode("ascii")
        )
    return b"{" + b", ".join(parts) + b"}\n"


def run_bin(cmd: list[str], path: Path) -> bytes:
    proc = subprocess.run(
        [*cmd, str(path)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
    )
    return proc.stdout


def main() -> int:
    binaries = [
        ("squid-peak", [str(BUILD / "squid-1brc")]),
        ("squid-peak-1t", [str(BUILD / "squid-1brc"), "-j", "1"]),
        ("squid-x64", [str(BUILD / "squid-1brc-x64")]),
        ("ref-c", [str(BUILD / "ref-c")]),
        ("ref-goose", [str(BUILD / "ref-goose")]),
        ("ref-goose-1t", [str(BUILD / "ref-goose"), "-j", "1"]),
        ("ref-rust", [str(BUILD / "ref-rust")]),
        ("ref-go", [str(BUILD / "ref-go")]),
    ]
    binaries = [(name, cmd) for name, cmd in binaries if Path(cmd[0]).exists()]

    cases: list[tuple[str, Path]] = []

    edge = BUILD / "edge_cases.txt"
    edge.write_bytes(
        b"A;-99.9\n"
        b"A;99.9\n"
        b"B;-0.5\n"
        b"B;0.0\n"
        b"C;-0.1\n"
        b"C;0.0\n"
        b"Las Palmas de Gran Canaria;21.2\n"
        b"Las Palmas de Gran Canaria;21.5\n"
        b"15bytes_exactly;12.3\n"
        b"16bytes_exactly!;12.4\n"
        b"17bytes_exactly!!;12.5\n"
        b"31_bytes_station_name_exact_len;1.2\n"
        b"32_bytes_station_name_exact_len!;3.4\n"
        b"100_byte_station_name_" + b"x" * 78 + b";-42.5\n"
        b"100_byte_station_name_" + b"x" * 78 + b";42.5\n"
        b"8bytes!!;0.1\n"
        b"7bytes!;0.2\n"
        b"\xc3\x9cr\xc3\xbcmqi;-0.5\n"
        b"\xc3\x9cr\xc3\xbcmqi;-0.4\n"
        b"CRLF_Station;10.0\r\n"
        b"CRLF_Station;-10.0\r\n"
    )
    cases.append(("edge_cases", edge))

    empty = BUILD / "empty.txt"
    empty.write_bytes(b"")
    cases.append(("empty", empty))

    stations = ROOT / "scripts" / "stations.txt"

    m1 = BUILD / "measurements_1m.txt"
    if not m1.exists():
        subprocess.run([str(BUILD / "generate"), str(stations), "1000000", str(m1)], check=True)
    cases.append(("1m_standard_413", m1))

    m10k = BUILD / "measurements_10k.txt"
    if not m10k.exists():
        subprocess.run(
            [str(BUILD / "generate"), str(stations), "1000000", str(m10k), "--10k"],
            check=True,
        )
    cases.append(("1m_10k_stations", m10k))

    for label, path in cases:
        expected = reference_python(path)
        exp_sha = hashlib.sha256(expected).hexdigest()[:16]
        for name, cmd in binaries:
            got = run_bin(cmd, path)
            if got != expected:
                print(f"FAIL [{label}] {name} != python reference", file=sys.stderr)
                print(f"  expected ({len(expected)} B): {expected[:200]!r}", file=sys.stderr)
                print(f"  got      ({len(got)} B): {got[:200]!r}", file=sys.stderr)
                return 1
        print(f"ok   {label:18s} ({len(binaries)} binaries matched Python, sha256={exp_sha})")

    # Cleanup tiny test files
    edge.unlink(missing_ok=True)
    empty.unlink(missing_ok=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

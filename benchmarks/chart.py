#!/usr/bin/env python3
"""Render a clean SVG benchmark chart from benchmarks/results.json."""

from __future__ import annotations

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "benchmarks" / "results.json"
OUT = ROOT / "benchmarks" / "results.svg"

LABELS = {
    "squid-peak": ("Squid (Peak · Wtime C AOT)", "#0f766e"),
    "ref-c": ("C11 (Clang -O3 -march=native)", "#475569"),
    "squid-x64": ("Squid (Fast · Wtime x64 AOT)", "#14b8a6"),
    "ref-rust": ("Rust 1.99 (--release + FxHasher)", "#b45309"),
    "ref-go": ("Go 1.27 (native map + goroutines)", "#2563eb"),
}


def main() -> int:
    doc = json.loads(DATA.read_text())
    results = doc["results"]
    rows = []
    for key, stats in results.items():
        label, color = LABELS.get(key, (key, "#64748b"))
        rows.append((key, label, color, stats["median_s"], stats["min_s"], stats["max_s"], stats["gb_per_s"]))
    rows.sort(key=lambda r: r[3])

    max_s = max(r[5] for r in rows) * 1.18
    width = 880
    left = 270
    right = 170
    bar_w = width - left - right
    row_h = 44
    top = 74
    bottom = 54
    height = top + len(rows) * row_h + bottom

    gb = doc["file_bytes"] / 1e9
    threads = doc["threads"]
    rounds = doc["rounds"]
    cpu = doc["cpu"]

    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
        "<style>",
        "  .bg { fill: #ffffff; }",
        "  .title { font: 700 18px system-ui, -apple-system, Segoe UI, sans-serif; fill: #0f172a; }",
        "  .sub { font: 400 12px system-ui, -apple-system, Segoe UI, sans-serif; fill: #475569; }",
        "  .lbl { font: 600 13px system-ui, -apple-system, Segoe UI, sans-serif; fill: #1e293b; }",
        "  .val { font: 600 13px ui-monospace, SFMono-Regular, Menlo, monospace; fill: #0f172a; }",
        "  .note { font: 400 11px system-ui, -apple-system, Segoe UI, sans-serif; fill: #64748b; }",
        "  .grid { stroke: #e2e8f0; stroke-width: 1; }",
        "  .range { stroke: #0f172a; stroke-width: 2; stroke-linecap: round; }",
        "</style>",
        f'<rect class="bg" width="{width}" height="{height}" rx="10"/>',
        f'<text class="title" x="24" y="34">One Billion Row Challenge — Idiomatic Squid vs C, Rust, and Go</text>',
        f'<text class="sub" x="24" y="54">1,000,000,000 rows ({gb:.2f} GB) · {cpu} · {threads} threads · median of {rounds} interleaved rounds (lower is faster)</text>',
    ]

    # Grid lines at 0.5s intervals
    tick = 0.0
    while tick <= max_s + 1e-6:
        x = left + (tick / max_s) * bar_w
        parts.append(f'<line class="grid" x1="{x:.1f}" y1="{top - 8}" x2="{x:.1f}" y2="{top + len(rows) * row_h - 6}"/>')
        parts.append(f'<text class="note" x="{x:.1f}" y="{top + len(rows) * row_h + 14}" text-anchor="middle">{tick:.1f}s</text>')
        tick += 0.5

    for i, (_key, label, color, med, mn, mx, gbps) in enumerate(rows):
        y = top + i * row_h
        bw = (med / max_s) * bar_w
        x_min = left + (mn / max_s) * bar_w
        x_max = left + (mx / max_s) * bar_w
        cy = y + 14
        x_text = max(left + bw, x_max) + 12
        parts.append(f'<text class="lbl" x="{left - 14}" y="{cy + 4}" text-anchor="end">{label}</text>')
        parts.append(f'<rect x="{left}" y="{y + 2}" width="{bw:.1f}" height="24" rx="5" fill="{color}" opacity="0.9"/>')
        parts.append(f'<line class="range" x1="{x_min:.1f}" y1="{cy}" x2="{x_max:.1f}" y2="{cy}"/>')
        parts.append(f'<line class="range" x1="{x_min:.1f}" y1="{cy - 4}" x2="{x_min:.1f}" y2="{cy + 4}"/>')
        parts.append(f'<line class="range" x1="{x_max:.1f}" y1="{cy - 4}" x2="{x_max:.1f}" y2="{cy + 4}"/>')
        parts.append(f'<text class="val" x="{x_text:.1f}" y="{cy + 4}">{med:.2f}s ({gbps:.1f} GB/s)</text>')

    parts.append(
        f'<text class="note" x="24" y="{height - 14}">All five implementations verified byte-for-byte identical on 1B rows (SHA-256 {doc["stdout_sha256"][:16]}). Whiskers show min–max across {rounds} rounds.</text>'
    )
    parts.append("</svg>\n")
    OUT.write_text("\n".join(parts))
    print(f"Wrote {OUT}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Render clean SVG benchmark charts for the README from benchmarks/*.json."""

from __future__ import annotations

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BENCH = ROOT / "benchmarks"

META = {
    "fast-1brc-unsafe": ("Unsafe Leader · beowolx/fast_1brc (Rust)", "#dc2626"),
    "squid-peak": ("Squid Peak (Wtime C AOT)", "#0f766e"),
    "squid-x64": ("Squid Fast (Wtime x64 AOT)", "#14b8a6"),
    "ref-c": ("C11 (Clang -O3 -march=native)", "#475569"),
    "ref-goose": ("Goose 2026.4 (C backend -O3)", "#7c3aed"),
    "ref-rust": ("Rust 1.99 (--release + FxHasher)", "#b45309"),
    "ref-go": ("Go 1.27 (native map + goroutines)", "#2563eb"),
}

STAGE_COLORS = {
    "squid build": "#0f766e",
    "wtime-aot x64": "#2dd4bf",
    "wtime-aot C": "#14b8a6",
    "clang host link": "#94a3b8",
    "clang -O3": "#64748b",
    "goosew -> C": "#7c3aed",
    "go build": "#2563eb",
    "cargo --release": "#b45309",
}

BASE_STYLE = """<style>
  .bg { fill: #ffffff; }
  .title { font: 700 18px system-ui, -apple-system, Segoe UI, sans-serif; fill: #0f172a; }
  .sub { font: 400 12px system-ui, -apple-system, Segoe UI, sans-serif; fill: #475569; }
  .lbl { font: 600 13px system-ui, -apple-system, Segoe UI, sans-serif; fill: #1e293b; }
  .val { font: 600 12.5px ui-monospace, SFMono-Regular, Menlo, monospace; fill: #0f172a; }
  .note { font: 400 11px system-ui, -apple-system, Segoe UI, sans-serif; fill: #64748b; }
  .grid { stroke: #e2e8f0; stroke-width: 1; }
  .axis { stroke: #cbd5e1; stroke-width: 1.5; }
  .range { stroke: #0f172a; stroke-width: 2; stroke-linecap: round; }
</style>"""


def render_runtime() -> None:
    doc = json.loads((BENCH / "results.json").read_text())
    results = doc["results"]
    rows = []
    for key, stats in results.items():
        label, color = META.get(key, (key, "#64748b"))
        rows.append((key, label, color, stats["median_s"], stats["min_s"], stats["max_s"], stats["gb_per_s"]))
    rows.sort(key=lambda r: r[3])

    max_s = max(r[5] for r in rows) * 1.15
    width = 920
    left = 310
    right = 175
    bar_w = width - left - right
    row_h = 42
    top = 74
    bottom = 54
    height = top + len(rows) * row_h + bottom

    gb = doc["file_bytes"] / 1e9
    threads = doc["threads"]
    rounds = doc["rounds"]
    cpu = doc["cpu"]

    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
        BASE_STYLE,
        f'<rect class="bg" width="{width}" height="{height}" rx="10"/>',
        '<text class="title" x="24" y="34">One Billion Row Challenge — Runtime &amp; Throughput</text>',
        f'<text class="sub" x="24" y="54">1,000,000,000 rows ({gb:.2f} GB) · {cpu} · {threads} threads · median of {rounds} interleaved rounds (lower is faster)</text>',
    ]

    step = 0.5
    tick = 0.0
    while tick <= max_s + 1e-6:
        x = left + (tick / max_s) * bar_w
        parts.append(f'<line class="grid" x1="{x:.1f}" y1="{top - 8}" x2="{x:.1f}" y2="{top + len(rows) * row_h - 6}"/>')
        parts.append(f'<text class="note" x="{x:.1f}" y="{top + len(rows) * row_h + 14}" text-anchor="middle">{tick:.1f}s</text>')
        tick += step

    for i, (key, label, color, med, mn, mx, gbps) in enumerate(rows):
        y = top + i * row_h
        bw = (med / max_s) * bar_w
        x_min = left + (mn / max_s) * bar_w
        x_max = left + (mx / max_s) * bar_w
        cy = y + 14
        x_text = max(left + bw, x_max) + 12
        parts.append(f'<text class="lbl" x="{left - 14}" y="{cy + 4}" text-anchor="end">{label}</text>')
        if key == "fast-1brc-unsafe":
            parts.append(f'<rect x="{left}" y="{y + 2}" width="{bw:.1f}" height="24" rx="5" fill="{color}" opacity="0.88" stroke="#991b1b" stroke-width="1.5" stroke-dasharray="5,3"/>')
            # Subtle separator line between the unsafe ceiling and idiomatic implementations
            sep_y = y + row_h - 6
            parts.append(f'<line x1="24" y1="{sep_y}" x2="{width - 24}" y2="{sep_y}" stroke="#cbd5e1" stroke-width="1" stroke-dasharray="4,4"/>')
        else:
            parts.append(f'<rect x="{left}" y="{y + 2}" width="{bw:.1f}" height="24" rx="5" fill="{color}" opacity="0.9"/>')
        parts.append(f'<line class="range" x1="{x_min:.1f}" y1="{cy}" x2="{x_max:.1f}" y2="{cy}"/>')
        parts.append(f'<line class="range" x1="{x_min:.1f}" y1="{cy - 4}" x2="{x_min:.1f}" y2="{cy + 4}"/>')
        parts.append(f'<line class="range" x1="{x_max:.1f}" y1="{cy - 4}" x2="{x_max:.1f}" y2="{cy + 4}"/>')
        parts.append(f'<text class="val" x="{x_text:.1f}" y="{cy + 4}">{med:.2f}s ({gbps:.1f} GB/s)</text>')

    parts.append(
        f'<text class="note" x="24" y="{height - 14}">All {len(rows)} binaries matched SHA-256 {doc["stdout_sha256"][:16]} on 1B rows. Dashed top bar = unsafe AVX2/SIMD leader; below = idiomatic builds.</text>'
    )
    parts.append("</svg>\n")
    (BENCH / "results.svg").write_text("\n".join(parts))
    print("Wrote benchmarks/results.svg")


def render_compile() -> None:
    p = BENCH / "compile.json"
    if not p.exists():
        return
    doc = json.loads(p.read_text())
    order = ["ref-go", "ref-c", "squid-x64", "ref-goose", "ref-rust", "squid-peak"]
    rows = [(k, doc[k]) for k in order if k in doc]
    rows.sort(key=lambda r: r[1]["median_ms"])

    max_ms = max(r[1]["median_ms"] for r in rows) * 1.15
    width = 880
    left = 270
    right = 155
    bar_w = width - left - right
    row_h = 46
    top = 92
    bottom = 52
    height = top + len(rows) * row_h + bottom

    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
        BASE_STYLE,
        f'<rect class="bg" width="{width}" height="{height}" rx="10"/>',
        '<text class="title" x="24" y="34">Cold Build Time Breakdown (Stage Split)</text>',
        '<text class="sub" x="24" y="54">Median of 3 clean builds · Squid splits into frontend (Squid → Wasm), Wtime AOT, and host C compile/link (lower is faster)</text>',
    ]

    # Compact legend
    legend = [
        ("Squid → Wasm", "#0f766e"),
        ("Wtime AOT", "#14b8a6"),
        ("Goose → C", "#7c3aed"),
        ("Clang / Host C", "#64748b"),
        ("Rust Cargo", "#b45309"),
        ("Go build", "#2563eb"),
    ]
    lx = 24
    for lname, lcol in legend:
        parts.append(f'<rect x="{lx}" y="66" width="11" height="11" rx="2.5" fill="{lcol}"/>')
        parts.append(f'<text class="note" x="{lx + 15}" y="75.5">{lname}</text>')
        lx += 15 + len(lname) * 6.5 + 16

    # Grid lines at 500ms intervals
    tick = 0.0
    step = 500.0 if max_ms <= 3500 else 1000.0
    while tick <= max_ms + 1e-6:
        x = left + (tick / max_ms) * bar_w
        parts.append(f'<line class="grid" x1="{x:.1f}" y1="{top - 6}" x2="{x:.1f}" y2="{top + len(rows) * row_h - 6}"/>')
        lbl_t = f"{tick / 1000:.1f}s" if tick >= 1000 else f"{int(tick)}ms"
        parts.append(f'<text class="note" x="{x:.1f}" y="{top + len(rows) * row_h + 14}" text-anchor="middle">{lbl_t}</text>')
        tick += step

    for i, (key, d) in enumerate(rows):
        label, _ = META.get(key, (key, "#64748b"))
        y = top + i * row_h
        cy = y + 14
        parts.append(f'<text class="lbl" x="{left - 14}" y="{cy + 4}" text-anchor="end">{label}</text>')

        total_ms = d["median_ms"]
        stage_sum = sum(d["stages_ms"]) or total_ms
        cur_x = float(left)
        for sname, sms in zip(d["stage_names"], d["stages_ms"]):
            seg_ms = total_ms * (sms / stage_sum)
            seg_w = max(2.0, (seg_ms / max_ms) * bar_w)
            col = STAGE_COLORS.get(sname, "#64748b")
            parts.append(f'<rect x="{cur_x:.1f}" y="{y + 2}" width="{seg_w:.1f}" height="22" rx="3" fill="{col}" opacity="0.92"/>')
            cur_x += seg_w

        # Total label + tiny breakdown note underneath
        total_txt = f"{total_ms / 1000:.2f}s" if total_ms >= 1000 else f"{total_ms:.0f} ms"
        parts.append(f'<text class="val" x="{cur_x + 10:.1f}" y="{cy + 4}">{total_txt}</text>')
        if len(d["stages_ms"]) > 1:
            detail = " + ".join(f"{sn} {sv:.0f}ms" for sn, sv in zip(d["stage_names"], d["stages_ms"]))
            parts.append(f'<text class="note" x="{left}" y="{y + 36}">{detail}</text>')

    parts.append(
        f'<text class="note" x="24" y="{height - 12}">Go uses standard cached stdlib build; Rust uses clean cargo --release; Squid &amp; Goose rebuild from source.</text>'
    )
    parts.append("</svg>\n")
    (BENCH / "compile.svg").write_text("\n".join(parts))
    print("Wrote benchmarks/compile.svg")


def render_scaling() -> None:
    p = BENCH / "scaling.json"
    if not p.exists():
        return
    doc = json.loads(p.read_text())
    threads = doc["threads"]
    results = doc["results"]
    series = [
        ("squid-peak", "Squid Peak (Wtime C AOT)", "#0f766e"),
        ("ref-c", "C11 (Clang -O3 -march=native)", "#475569"),
        ("ref-goose", "Goose 2026.4 (C backend -O3)", "#7c3aed"),
    ]
    series = [(k, lbl, col) for k, lbl, col in series if k in results]

    max_gbps = max(
        results[k][str(t)]["gb_per_s"]
        for k, _, _ in series
        for t in threads
    ) * 1.18
    max_y = max(2.0, ((int(max_gbps) // 2) + 1) * 2.0)

    width = 880
    height = 360
    left = 72
    right = 180
    top = 78
    bottom = 60
    plot_w = width - left - right
    plot_h = height - top - bottom

    def x_pos(idx: int) -> float:
        return left + (idx / (len(threads) - 1)) * plot_w

    def y_pos(gbps: float) -> float:
        return top + plot_h - (gbps / max_y) * plot_h

    gb = doc["file_bytes"] / 1e9
    parts = [
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}">',
        BASE_STYLE,
        f'<rect class="bg" width="{width}" height="{height}" rx="10"/>',
        '<text class="title" x="24" y="34">Multi-Thread Throughput Scaling on 1,000,000,000 Rows</text>',
        f'<text class="sub" x="24" y="54">{gb:.2f} GB input · AMD Ryzen 7 7800X3D (8 physical cores / 16 SMT threads) · throughput in GB/s (higher is faster)</text>',
    ]

    # Y grid lines
    y_step = 2.0 if max_y <= 14 else 4.0
    yv = 0.0
    while yv <= max_y + 1e-6:
        yp = y_pos(yv)
        parts.append(f'<line class="grid" x1="{left}" y1="{yp:.1f}" x2="{left + plot_w}" y2="{yp:.1f}"/>')
        parts.append(f'<text class="note" x="{left - 10}" y="{yp + 4:.1f}" text-anchor="end">{yv:.0f} GB/s</text>')
        yv += y_step

    # X grid lines & labels
    for idx, t in enumerate(threads):
        xp = x_pos(idx)
        parts.append(f'<line class="grid" x1="{xp:.1f}" y1="{top}" x2="{xp:.1f}" y2="{top + plot_h}"/>')
        lbl_t = f"{t}t" + (" (SMT)" if t == 16 else "")
        parts.append(f'<text class="lbl" x="{xp:.1f}" y="{top + plot_h + 22}" text-anchor="middle">{lbl_t}</text>')

    parts.append(f'<line class="axis" x1="{left}" y1="{top}" x2="{left}" y2="{top + plot_h}"/>')
    parts.append(f'<line class="axis" x1="{left}" y1="{top + plot_h}" x2="{left + plot_w}" y2="{top + plot_h}"/>')

    # Draw series lines & points
    end_labels = []
    for key, label, color in series:
        pts = [(x_pos(idx), y_pos(results[key][str(t)]["gb_per_s"]), results[key][str(t)]) for idx, t in enumerate(threads)]
        d_path = " ".join(("M" if i == 0 else "L") + f"{x:.1f},{y:.1f}" for i, (x, y, _) in enumerate(pts))
        parts.append(f'<path d="{d_path}" fill="none" stroke="{color}" stroke-width="3" stroke-linejoin="round"/>')
        for idx, (x, y, st) in enumerate(pts):
            parts.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="4.5" fill="{color}" stroke="#ffffff" stroke-width="1.5"/>')
            if idx == len(pts) - 1:
                end_labels.append((y, color, label, st["gb_per_s"], st["median_s"]))

    # Prevent right-side label collisions
    end_labels.sort(key=lambda item: item[0])
    last_y = -999.0
    for y, color, label, gbps, secs in end_labels:
        ly = max(y, last_y + 36.0)
        last_y = ly
        short = label.split(" (")[0]
        parts.append(f'<text class="lbl" style="fill:{color}" x="{left + plot_w + 14}" y="{ly - 1:.1f}">{short}</text>')
        parts.append(f'<text class="note" x="{left + plot_w + 14}" y="{ly + 13:.1f}">{gbps:.1f} GB/s ({secs:.2f}s)</text>')

    parts.append(
        f'<text class="note" x="24" y="{height - 14}">All thread counts verified byte-for-byte identical (SHA-256 {doc["stdout_sha256"][:16]}).</text>'
    )
    parts.append("</svg>\n")
    (BENCH / "scaling.svg").write_text("\n".join(parts))
    print("Wrote benchmarks/scaling.svg")


def main() -> int:
    render_runtime()
    render_compile()
    render_scaling()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

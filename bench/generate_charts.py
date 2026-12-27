#!/usr/bin/env python3
"""Generate publication-grade SVG benchmark charts from results.json.

Pure Python 3 stdlib, zero external dependencies.
Usage: python3 bench/generate_charts.py [results_json] [out_dir]
"""

from __future__ import annotations

import html
import json
import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_RESULTS = ROOT / "bench" / "results" / "2026-12-27" / "results.json"
DEFAULT_OUT = ROOT / "doc" / "bench"

# Palette tuned for dark-card SVGs readable on both GitHub light and dark themes.
BG = "#0f172a"
CARD = "#131c31"
BORDER = "#24324d"
GRID = "#1e293b"
AXIS = "#475569"
TEXT = "#f1f5f9"
TEXT_MUTED = "#94a3b8"
TEXT_DIM = "#64748b"

CLIENTS = [
    ("krunknative", "KrunkNative", "#38bdf8"),
    ("krunker-rust", "Krunker Rust Desktop", "#f97316"),
    ("rays-nova", "rays-nova", "#a855f7"),
]

FONT = "Inter, -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, Helvetica, Arial, sans-serif"


def esc(text: str) -> str:
    return html.escape(text, quote=True)


def nice_max(val: float, pad: float = 1.15) -> float:
    if val <= 0:
        return 1.0
    target = val * pad
    exp = math.floor(math.log10(target))
    frac = target / (10 ** exp)
    if frac <= 1.0:
        nice = 1.0
    elif frac <= 1.2:
        nice = 1.2
    elif frac <= 1.5:
        nice = 1.5
    elif frac <= 2.0:
        nice = 2.0
    elif frac <= 2.5:
        nice = 2.5
    elif frac <= 3.0:
        nice = 3.0
    elif frac <= 4.0:
        nice = 4.0
    elif frac <= 5.0:
        nice = 5.0
    elif frac <= 6.0:
        nice = 6.0
    elif frac <= 8.0:
        nice = 8.0
    else:
        nice = 10.0
    return nice * (10 ** exp)


def fmt_num(val: float) -> str:
    if val >= 1000:
        return f"{val:,.0f}"
    if val >= 100:
        return f"{val:.0f}"
    if val >= 10:
        return f"{val:.1f}"
    return f"{val:.2f}"


class Svg:
    def __init__(self, width: int, height: int, title: str, desc: str = "") -> None:
        self.w = width
        self.h = height
        self.parts: list[str] = [
            f'<?xml version="1.0" encoding="UTF-8"?>',
            f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" '
            f'width="{width}" height="{height}" role="img" aria-label="{esc(title)}" '
            f'font-family="{FONT}">',
            f"<title>{esc(title)}</title>",
        ]
        if desc:
            self.parts.append(f"<desc>{esc(desc)}</desc>")
        self.parts.append(
            f'<rect x="1" y="1" width="{width - 2}" height="{height - 2}" rx="12" '
            f'fill="{BG}" stroke="{BORDER}" stroke-width="1.5"/>'
        )

    def rect(
        self,
        x: float,
        y: float,
        w: float,
        h: float,
        fill: str,
        rx: float = 0,
        stroke: str | None = None,
        stroke_width: float = 1,
        opacity: float | None = None,
    ) -> None:
        attrs = [f'x="{x:.1f}"', f'y="{y:.1f}"', f'width="{max(w, 0):.1f}"', f'height="{max(h, 0):.1f}"', f'fill="{fill}"']
        if rx > 0:
            attrs.append(f'rx="{rx:.1f}"')
        if stroke:
            attrs.append(f'stroke="{stroke}" stroke-width="{stroke_width}"')
        if opacity is not None:
            attrs.append(f'opacity="{opacity:.2f}"')
        self.parts.append(f'<rect {" ".join(attrs)}/>')

    def line(
        self,
        x1: float,
        y1: float,
        x2: float,
        y2: float,
        stroke: str = GRID,
        stroke_width: float = 1,
        dash: str | None = None,
    ) -> None:
        dash_attr = f' stroke-dasharray="{dash}"' if dash else ""
        self.parts.append(
            f'<line x1="{x1:.1f}" y1="{y1:.1f}" x2="{x2:.1f}" y2="{y2:.1f}" '
            f'stroke="{stroke}" stroke-width="{stroke_width}"{dash_attr}/>'
        )

    def text(
        self,
        x: float,
        y: float,
        content: str,
        size: float = 12,
        fill: str = TEXT,
        weight: str = "400",
        anchor: str = "start",
        rotate: float | None = None,
    ) -> None:
        rot = f' transform="rotate({rotate:.1f} {x:.1f} {y:.1f})"' if rotate is not None else ""
        self.parts.append(
            f'<text x="{x:.1f}" y="{y:.1f}" font-size="{size}" fill="{fill}" '
            f'font-weight="{weight}" text-anchor="{anchor}"{rot}>{esc(content)}</text>'
        )

    def legend_row(self, x: float, y: float, items: list[tuple[str, str]], gap: float = 18) -> None:
        cx = x
        for label, color in items:
            self.rect(cx, y - 9, 11, 11, color, rx=3)
            self.text(cx + 16, y, label, size=12, fill=TEXT_MUTED, weight="500")
            cx += 16 + len(label) * 6.8 + gap

    def footer(self, text: str) -> None:
        self.text(32, self.h - 18, text, size=10.5, fill=TEXT_DIM)

    def save(self, path: Path) -> None:
        self.parts.append("</svg>")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("\n".join(self.parts) + "\n", encoding="utf-8")


def index_medians(data: dict) -> dict[tuple[str, str], dict]:
    return {(m["scenario"], m["client"]): m for m in data["medians"]}


def chart_fps_resolutions(data: dict, out_path: Path) -> None:
    med = index_medians(data)
    groups = [
        ("rtx_1280x720", "720p", "RTX 2070 SUPER"),
        ("rtx_1920x1080", "1080p", "RTX 2070 SUPER"),
        ("rtx_2560x1440", "1440p", "RTX 2070 SUPER"),
        ("chromebook_1366x768_2c", "1366x768 (2c)", "llvmpipe / SwiftShader"),
        ("budget_1280x720_4c", "1280x720 (4c)", "llvmpipe / SwiftShader"),
    ]

    w, h = 980, 490
    svg = Svg(
        w,
        h,
        "Average FPS across resolutions and software CPU profiles",
        "Grouped bar chart of median average FPS for KrunkNative, Krunker Rust Desktop, and rays-nova on RTX 2070 SUPER and software llvmpipe/SwiftShader profiles.",
    )

    svg.text(32, 38, "Average FPS: RTX 2070 SUPER and Software CPU Profiles", size=20, weight="700")
    svg.text(
        32,
        60,
        "Median of 3 rotated 6 s rounds (2026-12-27, Ryzen 9 7950X, Fedora 44). Higher is better.",
        size=12,
        fill=TEXT_MUTED,
    )
    svg.text(
        32,
        78,
        "Workloads differ by client: KrunkNative = offline_map:00_burg | Krunker Rust = live_menu_scene | rays-nova = live_krunker_io_menu",
        size=11,
        fill=TEXT_DIM,
    )
    svg.legend_row(32, 104, [(label, color) for _, label, color in CLIENTS], gap=24)

    plot_x, plot_y, plot_w, plot_h = 68, 128, 880, 290
    svg.rect(plot_x, plot_y, plot_w, plot_h, CARD, rx=8, stroke=BORDER, stroke_width=1)

    max_fps = max(
        med[(scen, ck)]["avg_fps"]
        for scen, _, _ in groups
        for ck, _, _ in CLIENTS
    )
    ymax = nice_max(max_fps, 1.12)
    ticks = 6
    for i in range(ticks + 1):
        val = ymax * i / ticks
        yy = plot_y + plot_h - (i / ticks) * plot_h
        if 0 < i < ticks:
            svg.line(plot_x, yy, plot_x + plot_w, yy, stroke=GRID)
        svg.text(plot_x - 10, yy + 4, f"{val:.0f}", size=11, fill=TEXT_DIM, anchor="end")

    # Separator between GPU and software CPU groups.
    sep_x = plot_x + plot_w * (3 / 5)
    svg.line(sep_x, plot_y + 6, sep_x, plot_y + plot_h - 6, stroke=AXIS, stroke_width=1, dash="4,4")
    svg.text(plot_x + plot_w * 0.30, plot_y + 20, "RTX 2070 SUPER (Hardware GPU)", size=11, fill=TEXT_DIM, weight="600", anchor="middle")
    svg.text(plot_x + plot_w * 0.80, plot_y + 20, "CPU Software Rasterizers (Pinned)", size=11, fill=TEXT_DIM, weight="600", anchor="middle")

    group_w = plot_w / len(groups)
    bar_w = 34
    bar_gap = 8
    total_bars_w = len(CLIENTS) * bar_w + (len(CLIENTS) - 1) * bar_gap

    for gi, (scen, label, sub) in enumerate(groups):
        gx = plot_x + gi * group_w + (group_w - total_bars_w) / 2
        for ci, (ck, _, color) in enumerate(CLIENTS):
            val = med[(scen, ck)]["avg_fps"]
            bh = max((val / ymax) * (plot_h - 32), 2.5)
            bx = gx + ci * (bar_w + bar_gap)
            by = plot_y + plot_h - bh
            svg.rect(bx, by, bar_w, bh, color, rx=3)
            label_y = by - 6
            svg.text(bx + bar_w / 2, label_y, fmt_num(val), size=10.5, fill=TEXT, weight="600", anchor="middle")

        cx = plot_x + gi * group_w + group_w / 2
        svg.text(cx, plot_y + plot_h + 20, label, size=12, fill=TEXT, weight="600", anchor="middle")
        svg.text(cx, plot_y + plot_h + 36, sub, size=10, fill=TEXT_DIM, anchor="middle")

    svg.text(22, plot_y + plot_h / 2, "Avg FPS", size=11, fill=TEXT_MUTED, anchor="middle", rotate=-90)
    svg.footer("Source: bench/results/2026-12-27/results.json | Capture: glFenceSync (KrunkNative), vkQueuePresentKHR (Krunker Rust), CDP rAF (rays-nova)")
    svg.save(out_path)


def chart_frametime_percentiles(data: dict, out_path: Path) -> None:
    med = index_medians(data)
    w, h = 980, 560
    svg = Svg(
        w,
        h,
        "Frame time percentiles and 1% low FPS",
        "Comparison of p50, p95, p99 frame times (ms) and 1% low FPS at 1080p RTX 2070 SUPER and Chromebook 2-core software profiles.",
    )

    svg.text(32, 38, "Frame Time Percentiles and 1% Low FPS", size=20, weight="700")
    svg.text(
        32,
        60,
        "p50 / p95 / p99 frame times (ms, lower is better) and 1% low FPS (higher is better) on 1080p RTX and Chromebook 2-core profiles.",
        size=12,
        fill=TEXT_MUTED,
    )
    svg.legend_row(32, 86, [(label, color) for _, label, color in CLIENTS], gap=24)

    def draw_ft_panel(x: float, y: float, pw: float, ph: float, scen: str, title: str, subtitle: str) -> None:
        svg.rect(x, y, pw, ph, CARD, rx=8, stroke=BORDER, stroke_width=1)
        svg.text(x + 16, y + 24, title, size=13, weight="700")
        svg.text(x + 16, y + 40, subtitle, size=10.5, fill=TEXT_DIM)

        metrics = [
            ("frametime_p50_ms", "p50"),
            ("frametime_p95_ms", "p95"),
            ("frametime_p99_ms", "p99"),
        ]
        max_v = max(med[(scen, ck)][mk] for mk, _ in metrics for ck, _, _ in CLIENTS)
        xmax = nice_max(max_v, 1.18)

        lx = x + 52
        rx = x + pw - 68
        bar_area_w = rx - lx
        top_y = y + 58
        group_h = (ph - 78) / len(metrics)
        bh = 11
        bgap = 3

        for i in range(5):
            gv = xmax * i / 4
            gx = lx + (i / 4) * bar_area_w
            if i > 0:
                svg.line(gx, top_y - 4, gx, y + ph - 22, stroke=GRID)
            svg.text(gx, y + ph - 8, fmt_num(gv), size=9.5, fill=TEXT_DIM, anchor="middle")

        for mi, (mk, mlabel) in enumerate(metrics):
            gy = top_y + mi * group_h + 6
            svg.text(lx - 10, gy + 22, mlabel, size=11.5, fill=TEXT_MUTED, weight="600", anchor="end")
            for ci, (ck, _, color) in enumerate(CLIENTS):
                val = med[(scen, ck)][mk]
                bw = max((val / xmax) * bar_area_w, 2.0)
                by = gy + ci * (bh + bgap)
                svg.rect(lx, by, bw, bh, color, rx=2.5)
                svg.text(lx + bw + 6, by + 9.5, f"{fmt_num(val)} ms", size=10, fill=TEXT, weight="500")

    def draw_low_panel(x: float, y: float, pw: float, ph: float, scen: str, title: str, subtitle: str) -> None:
        svg.rect(x, y, pw, ph, CARD, rx=8, stroke=BORDER, stroke_width=1)
        svg.text(x + 16, y + 24, title, size=13, weight="700")
        svg.text(x + 16, y + 40, subtitle, size=10.5, fill=TEXT_DIM)

        max_v = max(med[(scen, ck)]["low_1pct_fps"] for ck, _, _ in CLIENTS)
        xmax = nice_max(max_v, 1.22)

        lx = x + 132
        rx = x + pw - 66
        bar_area_w = rx - lx
        top_y = y + 66
        row_h = (ph - 92) / len(CLIENTS)
        bh = 20

        for i in range(5):
            gv = xmax * i / 4
            gx = lx + (i / 4) * bar_area_w
            if i > 0:
                svg.line(gx, top_y - 8, gx, y + ph - 22, stroke=GRID)
            svg.text(gx, y + ph - 8, fmt_num(gv), size=9.5, fill=TEXT_DIM, anchor="middle")

        for ci, (ck, clabel, color) in enumerate(CLIENTS):
            val = med[(scen, ck)]["low_1pct_fps"]
            short = "Krunker Rust" if ck == "krunker-rust" else clabel
            by = top_y + ci * row_h + (row_h - bh) / 2 - 4
            bw = max((val / xmax) * bar_area_w, 2.5)
            svg.text(lx - 10, by + 14, short, size=11, fill=TEXT_MUTED, weight="500", anchor="end")
            svg.rect(lx, by, bw, bh, color, rx=3)
            svg.text(lx + bw + 6, by + 14, f"{fmt_num(val)} FPS", size=10.5, fill=TEXT, weight="600")

    # Top row: 1080p RTX 2070 SUPER
    draw_ft_panel(32, 108, 520, 200, "rtx_1920x1080", "1080p RTX 2070 SUPER - Frame Time (ms)", "Lower is better")
    draw_low_panel(572, 108, 376, 200, "rtx_1920x1080", "1080p RTX 2070 SUPER - 1% Low FPS", "Higher is better")

    # Bottom row: Chromebook 2-core software
    draw_ft_panel(32, 326, 520, 200, "chromebook_1366x768_2c", "Chromebook 2-core (1366x768) - Frame Time (ms)", "CPU software rasterizer, lower is better")
    draw_low_panel(572, 326, 376, 200, "chromebook_1366x768_2c", "Chromebook 2-core (1366x768) - 1% Low FPS", "Higher is better")

    svg.footer("Source: bench/results/2026-12-27/results.json | Medians of 3 rotated 6 s rounds on host-bench (2026-12-27)")
    svg.save(out_path)


def chart_multimap(data: dict, out_path: Path) -> None:
    rows = [m for m in data["medians"] if m["category"] == "cat4_multimap"]
    rows.sort(key=lambda r: r["map_name"] if "map_name" in r else r["scenario"])

    w, h = 980, 440
    svg = Svg(
        w,
        h,
        "KrunkNative 1080p RTX 2070 SUPER multi-map scaling",
        "Avg FPS, 1% low FPS, and p50 frame time across 5 official maps rendered offline by KrunkNative.",
    )

    svg.text(32, 38, "KrunkNative Multi-Map Scaling (1080p, RTX 2070 SUPER)", size=20, weight="700")
    svg.text(
        32,
        60,
        "Headless EGL/NVIDIA offline rendering across 5 official maps, median of 3 rounds (2026-12-27).",
        size=12,
        fill=TEXT_MUTED,
    )
    svg.legend_row(32, 86, [("Avg FPS", "#38bdf8"), ("1% Low FPS", "#0284c7"), ("p50 Frame Time (ms)", "#22d3ee")], gap=22)

    # Left panel: Avg FPS & 1% Low FPS
    lx, ly, lw, lh = 32, 108, 540, 294
    svg.rect(lx, ly, lw, lh, CARD, rx=8, stroke=BORDER, stroke_width=1)
    svg.text(lx + 16, ly + 24, "Avg FPS and 1% Low FPS (Higher is better)", size=13, weight="700")

    plot_x, plot_y, plot_w, plot_h = lx + 46, ly + 46, lw - 62, lh - 92
    ymax_fps = nice_max(max(r["avg_fps"] for r in rows), 1.15)
    for i in range(5):
        val = ymax_fps * i / 4
        yy = plot_y + plot_h - (i / 4) * plot_h
        if i > 0:
            svg.line(plot_x, yy, plot_x + plot_w, yy, stroke=GRID)
        svg.text(plot_x - 8, yy + 4, f"{val:.0f}", size=10.5, fill=TEXT_DIM, anchor="end")

    gw = plot_w / len(rows)
    bw = 26
    bgap = 6
    for i, r in enumerate(rows):
        map_id = r["scenario"].replace("kn_1080p_", "")
        gx = plot_x + i * gw + (gw - (2 * bw + bgap)) / 2
        for j, (val, col) in enumerate([(r["avg_fps"], "#38bdf8"), (r["low_1pct_fps"], "#0284c7")]):
            bh = max((val / ymax_fps) * plot_h, 2.5)
            bx = gx + j * (bw + bgap)
            by = plot_y + plot_h - bh
            svg.rect(bx, by, bw, bh, col, rx=3)
            svg.text(bx + bw / 2, by - 5, fmt_num(val), size=10, fill=TEXT, weight="600", anchor="middle")
        svg.text(plot_x + i * gw + gw / 2, plot_y + plot_h + 18, map_id, size=10.5, fill=TEXT_MUTED, weight="500", anchor="middle")
        svg.text(plot_x + i * gw + gw / 2, plot_y + plot_h + 33, f"{r['rss_peak_mib']:.0f} MiB", size=9.5, fill=TEXT_DIM, anchor="middle")

    # Right panel: p50 frame time (ms)
    rx, ry, rw, rh = 592, 108, 356, 294
    svg.rect(rx, ry, rw, rh, CARD, rx=8, stroke=BORDER, stroke_width=1)
    svg.text(rx + 16, ry + 24, "p50 Frame Time (ms, lower is better)", size=13, weight="700")

    xmax_ms = nice_max(max(r["frametime_p50_ms"] for r in rows), 1.25)
    bx0 = rx + 102
    bw_max = rw - 170
    top_y = ry + 54
    row_h = (rh - 82) / len(rows)
    bar_h = 22

    for i in range(5):
        val = xmax_ms * i / 4
        xx = bx0 + (i / 4) * bw_max
        if i > 0:
            svg.line(xx, top_y - 6, xx, ry + rh - 24, stroke=GRID)
        svg.text(xx, ry + rh - 10, f"{val:.0f}", size=10, fill=TEXT_DIM, anchor="middle")

    for i, r in enumerate(rows):
        map_id = r["scenario"].replace("kn_1080p_", "")
        val = r["frametime_p50_ms"]
        by = top_y + i * row_h + (row_h - bar_h) / 2 - 4
        width = max((val / xmax_ms) * bw_max, 3.0)
        svg.text(bx0 - 10, by + 15, map_id, size=10.5, fill=TEXT_MUTED, weight="500", anchor="end")
        svg.rect(bx0, by, width, bar_h, "#22d3ee", rx=3)
        svg.text(bx0 + width + 7, by + 15, f"{val:.2f} ms", size=10.5, fill=TEXT, weight="600")

    svg.footer("Source: bench/results/2026-12-27/results.json (cat4_multimap) | KrunkNative uses 6 threads, 1 process, ~6.19 CPU core-s per 6 s run")
    svg.save(out_path)


def chart_footprint(data: dict, out_path: Path) -> None:
    med = index_medians(data)
    bins = data["host_start"]["binaries"]

    w, h = 980, 390
    svg = Svg(
        w,
        h,
        "Memory, cold startup, and binary/install footprint",
        "Three-panel comparison of peak RSS (MiB), cold startup to first frame (ms), and binary/install size (MiB) for KrunkNative, Krunker Rust Desktop, and rays-nova.",
    )

    svg.text(32, 38, "Memory, Startup, and Install Footprint (1080p RTX 2070 SUPER)", size=20, weight="700")
    svg.text(
        32,
        60,
        "Lower is better in all three panels. Peak RSS and cold startup are medians of 3 rounds (2026-12-27).",
        size=12,
        fill=TEXT_MUTED,
    )
    svg.legend_row(32, 86, [(label, color) for _, label, color in CLIENTS], gap=24)

    panel_w = 292
    gap = 20
    py = 108
    ph = 244

    def single_metric_panel(x: float, title: str, subtitle: str, unit: str, values: list[tuple[str, str, float, str]]) -> None:
        svg.rect(x, py, panel_w, ph, CARD, rx=8, stroke=BORDER, stroke_width=1)
        svg.text(x + 16, py + 24, title, size=13, weight="700")
        svg.text(x + 16, py + 40, subtitle, size=10.5, fill=TEXT_DIM)

        ymax = nice_max(max(v[2] for v in values), 1.18)
        bx_area = x + 22
        bw_area = panel_w - 44
        base_y = py + ph - 40
        plot_h = base_y - (py + 62)

        for i in range(4):
            yy = base_y - (i / 3) * plot_h
            if i > 0:
                svg.line(bx_area, yy, bx_area + bw_area, yy, stroke=GRID)

        slot_w = bw_area / len(values)
        bar_w = 50
        for i, (_, label, val, color) in enumerate(values):
            bh = max((val / ymax) * plot_h, 3.0)
            bx = bx_area + i * slot_w + (slot_w - bar_w) / 2
            by = base_y - bh
            svg.rect(bx, by, bar_w, bh, color, rx=3)
            svg.text(bx + bar_w / 2, by - 6, f"{fmt_num(val)}", size=11, fill=TEXT, weight="700", anchor="middle")
            short = "Krunker Rust" if "Rust" in label else label
            svg.text(bx + bar_w / 2, base_y + 16, short, size=10.5, fill=TEXT_MUTED, weight="500", anchor="middle")

        svg.text(x + panel_w / 2, py + ph - 8, unit, size=10, fill=TEXT_DIM, anchor="middle")

    rss_vals = [(ck, lbl, med[("rtx_1920x1080", ck)]["rss_peak_mib"], col) for ck, lbl, col in CLIENTS]
    single_metric_panel(32, "Peak RSS (MiB)", "Whole process tree", "MiB (lower is better)", rss_vals)

    startup_vals = [(ck, lbl, med[("rtx_1920x1080", ck)]["startup_ms"], col) for ck, lbl, col in CLIENTS]
    single_metric_panel(32 + panel_w + gap, "Cold Startup (ms)", "Launch to first frame", "ms (lower is better)", startup_vals)

    # Panel 3: Main binary size vs total install directory size
    px3 = 32 + 2 * (panel_w + gap)
    svg.rect(px3, py, panel_w, ph, CARD, rx=8, stroke=BORDER, stroke_width=1)
    svg.text(px3 + 16, py + 24, "Binary / Install Size (MiB)", size=13, weight="700")
    svg.text(px3 + 16, py + 40, "Solid = binary | Muted = install dir", size=10.5, fill=TEXT_DIM)

    install_vals = [(ck, lbl, float(bins[ck]["install_mib"]), bins[ck]["size_bytes"] / (1024 * 1024), col) for ck, lbl, col in CLIENTS]
    ymax_sz = nice_max(max(v[2] for v in install_vals), 1.18)
    bx_area = px3 + 22
    bw_area = panel_w - 44
    base_y = py + ph - 40
    plot_h = base_y - (py + 62)

    for i in range(4):
        yy = base_y - (i / 3) * plot_h
        if i > 0:
            svg.line(bx_area, yy, bx_area + bw_area, yy, stroke=GRID)

    slot_w = bw_area / len(install_vals)
    bar_w = 50
    for i, (_, label, inst_mib, bin_mib, color) in enumerate(install_vals):
        inst_h = max((inst_mib / ymax_sz) * plot_h, 3.0)
        bin_h = max((bin_mib / ymax_sz) * plot_h, 3.0)
        bx = bx_area + i * slot_w + (slot_w - bar_w) / 2
        svg.rect(bx, base_y - inst_h, bar_w, inst_h, color, rx=3, opacity=0.38)
        svg.rect(bx, base_y - bin_h, bar_w, bin_h, color, rx=3)
        svg.text(bx + bar_w / 2, base_y - inst_h - 6, f"{fmt_num(bin_mib)}/{inst_mib:.0f}", size=10.5, fill=TEXT, weight="700", anchor="middle")
        short = "Krunker Rust" if "Rust" in label else label
        svg.text(bx + bar_w / 2, base_y + 16, short, size=10.5, fill=TEXT_MUTED, weight="500", anchor="middle")

    svg.text(px3 + panel_w / 2, py + ph - 8, "binary / install MiB (lower is better)", size=10, fill=TEXT_DIM, anchor="middle")

    svg.footer("Source: bench/results/2026-12-27/results.json | Install dir sizes measured pre-run on host-bench (KrunkNative grows to 52 MiB after shader/asset cache)")
    svg.save(out_path)


def main() -> int:
    results_path = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_RESULTS
    out_dir = Path(sys.argv[2]) if len(sys.argv) > 2 else DEFAULT_OUT
    data = json.loads(results_path.read_text(encoding="utf-8"))

    outputs = [
        (chart_fps_resolutions, out_dir / "fps_resolutions_and_chromebook.svg"),
        (chart_frametime_percentiles, out_dir / "frametime_percentiles.svg"),
        (chart_multimap, out_dir / "multimap_scaling_krunknative.svg"),
        (chart_footprint, out_dir / "memory_startup_footprint.svg"),
    ]
    for fn, path in outputs:
        fn(data, path)
        print(f"wrote {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

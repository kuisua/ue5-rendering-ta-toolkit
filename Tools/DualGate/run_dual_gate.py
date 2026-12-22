#!/usr/bin/env python3
"""
Zero-coupling UE 5.9 "Visual Quality + GPU Performance" Dual-Gate Automation Script (Work 3).
Dependencies: Pillow, numpy (stdlib for everything else). Zero coupling to project internals.

Usage:
  python Scripts/run_dual_gate.py                # Analyze existing Docs/Work3 + Saved/Logs/Work3DualGate.log
  python Scripts/run_dual_gate.py --capture      # Run UE 5.9 -Work3DualGate first, then analyze
"""

from __future__ import annotations

import argparse
import json
import math
import os
import re
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent
WORK3_DIR = ROOT / "Docs" / "Work3"
CAPTURES_DIR = WORK3_DIR / "Captures"
SPECIAL_DIR = WORK3_DIR / "Special"
TELEMETRY_PATH = WORK3_DIR / "work3_raw_telemetry.json"
LOG_PATH = ROOT / "Saved" / "Logs" / "Work3DualGate.log"


def configure_paths(work_dir: str | None = None, log_path: str | None = None) -> None:
    global WORK3_DIR, CAPTURES_DIR, SPECIAL_DIR, TELEMETRY_PATH, LOG_PATH
    if work_dir:
        WORK3_DIR = Path(work_dir).resolve()
        CAPTURES_DIR = WORK3_DIR / "Captures"
        SPECIAL_DIR = WORK3_DIR / "Special"
        TELEMETRY_PATH = WORK3_DIR / "work3_raw_telemetry.json"
    if log_path:
        LOG_PATH = Path(log_path).resolve()

TIERS = ["Baseline_Unoptimized", "High", "Mid", "Low"]
TIER_LABELS = {
    "Baseline_Unoptimized": "未优化基线 (100%)",
    "High": "High 主展示档 (TSR 75%)",
    "Mid": "Mid 流畅档 (TSR 67%)",
    "Low": "Low 低配档 (TSR 58%)",
}

# Deep-teal engineering theme aligned with Work 1 & Work 2
BG = (9, 17, 21)
PANEL = (14, 26, 32)
GRID = (32, 62, 68)
BORDER = (38, 92, 98)
ACCENT = (46, 212, 191)
GREEN = (52, 211, 153)
AMBER = (245, 173, 36)
RED = (248, 113, 113)
BLUE = (96, 165, 250)
PURPLE = (167, 139, 250)
CYAN = (34, 211, 238)
SLATE = (148, 163, 184)
TEXT = (236, 246, 248)
TEXT_DIM = (154, 182, 188)


def font(size: int, bold: bool = False) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    for p in (
        r"C:\Windows\Fonts\msyhbd.ttc" if bold else r"C:\Windows\Fonts\msyh.ttc",
        r"C:\Windows\Fonts\simhei.ttf",
        r"C:\Windows\Fonts\arialbd.ttf" if bold else r"C:\Windows\Fonts\arial.ttf",
    ):
        if os.path.exists(p):
            try:
                return ImageFont.truetype(p, size)
            except OSError:
                pass
    return ImageFont.load_default()


def extract_ms(cell: str) -> float | None:
    m = re.search(r"([0-9]+\.[0-9]+)\s*ms", cell)
    return float(m.group(1)) if m else None


def parse_profilegpu_log(log_path: Path) -> dict[str, dict]:
    if not log_path.exists():
        return {}
    lines = log_path.read_text(encoding="utf-8", errors="ignore").splitlines()
    markers: list[tuple[int, str]] = []
    for i, line in enumerate(lines):
        m = re.search(r"=== WORK3_PROFILEGPU:([^\s=]+) ===", line)
        if m:
            markers.append((i, m.group(1)))

    results: dict[str, dict] = {}
    for idx, (start, key) in enumerate(markers):
        end = markers[idx + 1][0] if idx + 1 < len(markers) else len(lines)
        window = lines[start : min(end, start + 3000)]

        rec = {
            "total_gpu_ms": None,
            "basepass_ms": 0.0,
            "shadow_vsm_ms": 0.0,
            "lumen_ms": 0.0,
            "direct_lighting_ms": 0.0,
            "nanite_vis_ms": 0.0,
            "volumetric_fog_ms": 0.0,
            "post_processing_ms": 0.0,
            "tsr_ms": 0.0,
            "tactical_scan_ms": 0.0,
            "megalights_ms": 0.0,
            "megalights_events": [],
            "shadow_events": [],
        }

        # Split ProfileGPU output into individual queue tables (AsyncCompute vs Graphics);
        # pick the Graphics queue table (largest <root> inclusive ms) for accurate breakdown!
        tables: list[list[tuple[float, str]]] = []
        cur_table: list[tuple[float, str]] = []
        for line in window:
            if "┃" not in line:
                continue
            parts = line.split("┃")
            if len(parts) < 5:
                continue
            incl = extract_ms(parts[2])
            event = parts[3].strip()
            if incl is None:
                continue
            if event == "<root>" and cur_table:
                tables.append(cur_table)
                cur_table = []
            cur_table.append((incl, event))
        if cur_table:
            tables.append(cur_table)

        def table_root_ms(tbl: list[tuple[float, str]]) -> float:
            for val, ev in tbl:
                if ev == "<root>":
                    return val
            return max((val for val, _ in tbl), default=0.0)

        primary = max(tables, key=table_root_ms) if tables else []

        seen_shadow_root = False
        seen_lumen_scene = False
        seen_lumen_probe = False
        seen_lumen_refl = False
        seen_vfog = False
        seen_pp = False
        seen_dl = False
        seen_nanite_vis = False

        for incl, event in primary:
            if event == "<root>" and (rec["total_gpu_ms"] is None or incl > rec["total_gpu_ms"]):
                rec["total_gpu_ms"] = incl
            elif event == "BasePass" and rec["basepass_ms"] == 0.0:
                rec["basepass_ms"] = incl
            elif event == "Nanite::VisBuffer" and not seen_nanite_vis:
                rec["nanite_vis_ms"] = incl
                seen_nanite_vis = True
            elif event == "ShadowDepths" and not seen_shadow_root:
                rec["shadow_vsm_ms"] += incl
                rec["shadow_events"].append(f"{event}={incl:.3f}ms")
                seen_shadow_root = True
            elif event == "DirectLighting" and not seen_dl:
                rec["direct_lighting_ms"] = incl
                seen_dl = True
            elif event == "LumenSceneLighting" and not seen_lumen_scene:
                rec["lumen_ms"] += incl
                seen_lumen_scene = True
            elif event == "LumenScreenProbeGather" and not seen_lumen_probe:
                rec["lumen_ms"] += incl
                seen_lumen_probe = True
            elif event == "LumenReflections" and not seen_lumen_refl:
                rec["lumen_ms"] += incl
                seen_lumen_refl = True
            elif event == "VolumetricFog" and not seen_vfog:
                rec["volumetric_fog_ms"] = incl
                seen_vfog = True
            elif event == "PostProcessing" and not seen_pp:
                rec["post_processing_ms"] = incl
                seen_pp = True
            elif ("TemporalSuperResolution" in event or event.startswith("TSR ")) and rec["tsr_ms"] == 0.0:
                rec["tsr_ms"] = incl
            elif "TacticalScanPass.Composite" in event:
                rec["tactical_scan_ms"] = incl
            elif event == "TacticalScanPass" and rec["tactical_scan_ms"] == 0.0:
                rec["tactical_scan_ms"] = incl
            elif "MegaLights" in event:
                if event == "MegaLights":
                    rec["megalights_ms"] = max(rec["megalights_ms"], incl)
                rec["megalights_events"].append(f"{event}={incl:.3f}ms")

        # Also check secondary tables (e.g. AsyncCompute) for MegaLights if missing in primary
        for tbl in tables:
            for incl, event in tbl:
                if event == "MegaLights" and incl > rec["megalights_ms"]:
                    rec["megalights_ms"] = incl
                if "TacticalScanPass.Composite" in event and rec["tactical_scan_ms"] == 0.0:
                    rec["tactical_scan_ms"] = incl

        for k in ("basepass_ms", "shadow_vsm_ms", "lumen_ms", "direct_lighting_ms", "nanite_vis_ms", "volumetric_fog_ms", "post_processing_ms", "tsr_ms", "tactical_scan_ms", "megalights_ms"):
            rec[k] = round(rec[k], 3)
        if rec["total_gpu_ms"] is not None:
            rec["total_gpu_ms"] = round(rec["total_gpu_ms"], 3)
        results[key] = rec

    return results


def image_histogram_stats(img: Image.Image) -> dict:
    arr = np.asarray(img.convert("RGB"), dtype=np.float32)
    luma = 0.2126 * arr[..., 0] + 0.7152 * arr[..., 1] + 0.0722 * arr[..., 2]
    r_m, g_m, b_m = float(arr[..., 0].mean()), float(arr[..., 1].mean()), float(arr[..., 2].mean())
    avg_rgb = (r_m + g_m + b_m) / 3.0
    color_cast = max(abs(r_m - avg_rgb), abs(g_m - avg_rgb), abs(b_m - avg_rgb))
    p01, p99 = float(np.percentile(luma, 1)), float(np.percentile(luma, 99))
    return {
        "mean_luma": round(float(luma.mean()), 2),
        "overexposed_pct": round(float((luma > 245.0).mean() * 100.0), 3),
        "crushed_black_pct": round(float((luma < 10.0).mean() * 100.0), 3),
        "dynamic_range": round(p99 - p01, 2),
        "color_cast": round(color_cast, 2),
    }


def image_fidelity(img_ref: Image.Image, img_test: Image.Image) -> dict:
    a = np.asarray(img_ref.convert("RGB"), dtype=np.float64)
    b = np.asarray(img_test.convert("RGB"), dtype=np.float64)
    if a.shape != b.shape:
        b = np.asarray(img_test.convert("RGB").resize(img_ref.size, Image.Resampling.BILINEAR), dtype=np.float64)
    mae = float(np.mean(np.abs(a - b)))
    mse = float(np.mean((a - b) ** 2))
    psnr = 99.0 if mse < 1e-10 else float(10.0 * math.log10((255.0 ** 2) / mse))

    la = 0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2]
    lb = 0.2126 * b[..., 0] + 0.7152 * b[..., 1] + 0.0722 * b[..., 2]
    h, w = la.shape
    bh, bw = (h // 8) * 8, (w // 8) * 8
    la_b = la[:bh, :bw].reshape(bh // 8, 8, bw // 8, 8).transpose(0, 2, 1, 3).reshape(-1, 64)
    lb_b = lb[:bh, :bw].reshape(bh // 8, 8, bw // 8, 8).transpose(0, 2, 1, 3).reshape(-1, 64)
    mu_a, mu_b = la_b.mean(axis=1), lb_b.mean(axis=1)
    va, vb = la_b.var(axis=1), lb_b.var(axis=1)
    cov = ((la_b - mu_a[:, None]) * (lb_b - mu_b[:, None])).mean(axis=1)
    c1, c2 = (0.01 * 255.0) ** 2, (0.03 * 255.0) ** 2
    ssim = float(np.mean(((2 * mu_a * mu_b + c1) * (2 * cov + c2)) / ((mu_a ** 2 + mu_b ** 2 + c1) * (va + vb + c2))))
    return {"ssim": round(ssim, 4), "psnr_db": round(psnr, 2), "mae_rgb": round(mae, 2)}


def draw_badge(draw: ImageDraw.ImageDraw, x: int, y: int, text: str, f, bg=(12, 22, 27), fg=TEXT, border=BORDER):
    tw = draw.textlength(text, font=f)
    draw.rectangle([x, y, x + int(tw) + 18, y + 28], fill=bg, outline=border, width=1)
    draw.text((x + 9, y + 4), text, font=f, fill=fg)


def build_tier_visual_matrix(entries: dict, summaries: dict):
    cams = [1, 6]
    tw, th = 450, 253
    pad = 18
    header = 86
    row_lbl = 34
    canvas = Image.new("RGB", (tw * 4 + pad * 5, header + len(cams) * (th + row_lbl + pad) + pad + 40), BG)
    draw = ImageDraw.Draw(canvas)
    draw.text((pad, 18), "作品 3 · 四档画质与性能实机对照矩阵（RTX 4060 Laptop · 1920×1080 输出）", font=font(26, True), fill=ACCENT)
    draw.text((pad, 52), "ShowcaseCam_01 (雨夜主视角) & ShowcaseCam_06 (多灯笼叠光区) · 相对 High 主展示档 SSIM / VRAM 实测", font=font(15), fill=TEXT_DIM)

    f_lbl = font(14, True)
    f_tag = font(13, True)

    for r_idx, cam in enumerate(cams):
        y0 = header + pad + r_idx * (th + row_lbl + pad)
        draw.text((pad, y0), f"ShowcaseCam_0{cam} — {'雨夜古巷全景主视觉' if cam == 1 else '多灯笼 + 火炉叠光重负载区'}", font=font(16, True), fill=TEXT)
        for c_idx, tier in enumerate(TIERS):
            x0 = pad + c_idx * (tw + pad)
            iy = y0 + row_lbl
            img_path = CAPTURES_DIR / tier / f"ShowcaseCam_{cam:02d}.png"
            if img_path.exists():
                im = Image.open(img_path).convert("RGB").resize((tw, th), Image.Resampling.LANCZOS)
                canvas.paste(im, (x0, iy))
            draw.rectangle([x0, iy, x0 + tw, iy + th], outline=ACCENT if tier == "High" else BORDER, width=2)
            key = f"{tier}:ShowcaseCam_{cam:02d}"
            e = entries.get(key, {})
            gpu_ms = e.get("smoothed_gpu_ms", 0.0)
            vram = e.get("streaming_vram_mb", 0.0)
            ssim = e.get("fidelity_vs_high", {}).get("ssim", 1.0)
            draw_badge(draw, x0 + 8, iy + 8, f"{TIER_LABELS[tier]}", f_lbl, fg=ACCENT if tier == "High" else TEXT)
            col_ms = GREEN if (tier == "High" and gpu_ms <= 16.67) or (tier == "Mid" and gpu_ms <= 11.11) or (tier == "Low" and gpu_ms <= 8.33) else (RED if tier == "Baseline_Unoptimized" else AMBER)
            draw_badge(draw, x0 + 8, iy + th - 36, f"{gpu_ms:.2f} ms | SSIM {ssim:.3f} | VRAM {vram:.0f} MB", f_tag, fg=col_ms)

    out = WORK3_DIR / "work3_tier_visual_matrix.png"
    canvas.save(out)
    print(f"Saved {out}")


def build_gpu_pass_breakdown(summaries: dict):
    w, h = 1480, 760
    canvas = Image.new("RGB", (w, h), BG)
    draw = ImageDraw.Draw(canvas)
    draw.text((40, 22), "作品 3 · 四档 GPU Pass 耗时拆解（6 机位均值 · UE 5.9 ProfileGPU 实测）", font=font(27, True), fill=ACCENT)
    draw.text((40, 58), "RTX 4060 Laptop 1080p · 对比基线与 High (≤16.67 ms / 60 FPS) · Mid (≤11.11 ms / 90 FPS) · Low (≤8.33 ms / 120 FPS)", font=font(15), fill=TEXT_DIM)

    chart_l, chart_t, chart_r, chart_b = 100, 120, 1020, 640
    draw.rectangle([chart_l, chart_t, chart_r, chart_b], fill=PANEL, outline=BORDER, width=2)

    totals = [summaries.get(t, {}).get("mean_smoothed_gpu_ms", 0.0) for t in TIERS]
    pg_totals = [summaries.get(t, {}).get("mean_profile_total_ms", 0.0) for t in TIERS]
    max_y = max(max(totals + pg_totals, default=20.0) * 1.18, 22.0)

    def y_of(val: float) -> int:
        return int(chart_b - (val / max_y) * (chart_b - chart_t))

    # Horizontal grid + budget lines (labels placed outside chart_r to prevent ANY bar overlap!)
    f_ax = font(14)
    step = 5.0
    v = 0.0
    while v <= max_y:
        yy = y_of(v)
        draw.line([chart_l, yy, chart_r, yy], fill=GRID, width=1)
        draw.text((chart_l - 62, yy - 9), f"{v:.0f} ms", font=f_ax, fill=TEXT_DIM)
        v += step

    for b_val, b_lbl, b_col in [
        (16.67, "60 FPS (16.67)", GREEN),
        (11.11, "90 FPS (11.11)", CYAN),
        (8.33, "120 FPS (8.33)", AMBER),
    ]:
        yy = y_of(b_val)
        for xx in range(chart_l, chart_r, 14):
            draw.line([xx, yy, min(xx + 8, chart_r), yy], fill=b_col, width=2)
        draw.text((chart_r + 10, yy - 10), b_lbl, font=font(12, True), fill=b_col)

    segs = [
        ("mean_basepass_ms", "BasePass", BLUE),
        ("mean_nanite_vis_ms", "Nanite::VisBuffer", (56, 189, 248)),
        ("mean_shadow_vsm_ms", "Shadow / VSM", RED),
        ("mean_direct_lighting_ms", "DirectLighting", (251, 146, 60)),
        ("mean_lumen_ms", "Lumen GI/Refl", PURPLE),
        ("mean_volumetric_fog_ms", "VolumetricFog", AMBER),
        ("mean_post_processing_ms", "PostProcess / TSR", CYAN),
        ("other_gpu_ms", "其他 (Trans/Sky/AO)", SLATE),
    ]

    bar_w = 132
    slot_w = (chart_r - chart_l) // len(TIERS)
    for i, tier in enumerate(TIERS):
        s = summaries.get(tier, {})
        bx = chart_l + i * slot_w + (slot_w - bar_w) // 2
        total_ms = s.get("mean_smoothed_gpu_ms", 0.0)
        known_sum = sum(s.get(k, 0.0) for k, _, _ in segs[:-1])
        other = max(total_ms - known_sum, 0.0)
        cur_y = chart_b
        for k, _, col in segs:
            val = other if k == "other_gpu_ms" else s.get(k, 0.0)
            if val <= 0.01:
                continue
            seg_h = max(int((val / max_y) * (chart_b - chart_t)), 2)
            draw.rectangle([bx, cur_y - seg_h, bx + bar_w, cur_y], fill=col, outline=BG, width=1)
            cur_y -= seg_h

        # Top label with dark pill backdrop so it never collides with dashed grid lines
        lbl_txt = f"{total_ms:.2f} ms ({1000.0/max(total_ms,0.1):.0f} FPS)"
        ltw = draw.textlength(lbl_txt, font=font(13, True))
        lx_p = bx + (bar_w - int(ltw)) // 2 - 6
        ly_p = max(cur_y - 32, chart_t + 6)
        draw.rectangle([lx_p, ly_p, lx_p + int(ltw) + 12, ly_p + 24], fill=(8, 16, 20), outline=BORDER, width=1)
        draw.text((lx_p + 6, ly_p + 3), lbl_txt, font=font(13, True), fill=TEXT)
        short_lbl = ["未优化基线", "High 档", "Mid 档", "Low 档"][i]
        draw.text((bx + 26, chart_b + 14), short_lbl, font=font(16, True), fill=ACCENT if tier == "High" else TEXT)
        vram = s.get("mean_streaming_vram_mb", 0.0)
        draw.text((bx + 12, chart_b + 38), f"VRAM {vram:.0f} MB", font=font(13), fill=TEXT_DIM)

    # Legend
    lx, ly = 1175, 120
    draw.rectangle([lx, ly, w - 35, ly + 350], fill=PANEL, outline=BORDER, width=2)
    draw.text((lx + 18, ly + 14), "GPU Pass 图例", font=font(17, True), fill=ACCENT)
    for idx, (_, name, col) in enumerate(segs):
        yy = ly + 50 + idx * 36
        draw.rectangle([lx + 18, yy, lx + 42, yy + 20], fill=col)
        draw.text((lx + 52, yy + 1), name, font=font(14), fill=TEXT)

    # Reduction summary box
    b_ms = summaries.get("Baseline_Unoptimized", {}).get("mean_smoothed_gpu_ms", 1.0)
    h_ms = summaries.get("High", {}).get("mean_smoothed_gpu_ms", 0.0)
    m_ms = summaries.get("Mid", {}).get("mean_smoothed_gpu_ms", 0.0)
    l_ms = summaries.get("Low", {}).get("mean_smoothed_gpu_ms", 0.0)
    draw.rectangle([lx, ly + 368, w - 35, chart_b], fill=PANEL, outline=BORDER, width=2)
    draw.text((lx + 18, ly + 382), "优化降幅 (vs 基线)", font=font(16, True), fill=ACCENT)
    draw.text((lx + 18, ly + 416), f"High: -{(1-h_ms/max(b_ms,0.01))*100:.1f}%", font=font(17, True), fill=GREEN)
    draw.text((lx + 18, ly + 448), f"Mid:  -{(1-m_ms/max(b_ms,0.01))*100:.1f}%", font=font(17, True), fill=CYAN)
    draw.text((lx + 18, ly + 480), f"Low:  -{(1-l_ms/max(b_ms,0.01))*100:.1f}%", font=font(17, True), fill=AMBER)

    out = WORK3_DIR / "work3_gpu_pass_breakdown.png"
    canvas.save(out)
    print(f"Saved {out}")


def build_megalights_vs_vsm(entries: dict):
    p_vsm = SPECIAL_DIR / "01_Cam06_Stress15_VSM.png"
    p_ml = SPECIAL_DIR / "02_Cam06_Stress15_MegaLights.png"
    if not (p_vsm.exists() and p_ml.exists()):
        return

    im_vsm = Image.open(p_vsm).convert("RGB")
    im_ml = Image.open(p_ml).convert("RGB")
    w, h = im_vsm.size
    crop = (int(w * 0.34), int(h * 0.28), int(w * 0.66), int(h * 0.66))

    tw, th = 620, 348
    pad = 22
    header = 88
    footer = 128
    canvas = Image.new("RGB", (tw * 3 + pad * 4, header + pad + th + pad + footer), BG)
    draw = ImageDraw.Draw(canvas)

    draw.text((pad, 18), "作品 3 · UE 5.9 前沿特性实测：15 盏动态阴影暖光源 — 传统 VSM vs MegaLights", font=font(26, True), fill=ACCENT)
    draw.text((pad, 52), "ShowcaseCam_06 · RTX 4060 Laptop · 1920×1080 (100% 原生分辨率) · 4 samples/px half-res MegaLights", font=font(15), fill=TEXT_DIM)

    f_lbl = font(16, True)
    canvas.paste(im_vsm.resize((tw, th), Image.Resampling.LANCZOS), (pad, header + pad))
    draw.rectangle([pad, header + pad, pad + tw, header + pad + th], outline=BORDER, width=2)
    draw_badge(draw, pad + 10, header + pad + 10, "A · 传统 VSM (15 盏点光投阴影)", f_lbl, fg=AMBER)

    x2 = pad * 2 + tw
    canvas.paste(im_ml.resize((tw, th), Image.Resampling.LANCZOS), (x2, header + pad))
    draw.rectangle([x2, header + pad, x2 + tw, header + pad + th], outline=ACCENT, width=2)
    draw_badge(draw, x2 + 10, header + pad + 10, "B · UE 5.9 MegaLights (HWRT 随机采样)", f_lbl, fg=ACCENT)

    # 2.5x noise comparison split crop
    x3 = pad * 3 + tw * 2
    c_vsm = im_vsm.crop(crop).resize((tw // 2, th), Image.Resampling.LANCZOS)
    c_ml = im_ml.crop(crop).resize((tw // 2, th), Image.Resampling.LANCZOS)
    canvas.paste(c_vsm, (x3, header + pad))
    canvas.paste(c_ml, (x3 + tw // 2, header + pad))
    draw.line([x3 + tw // 2, header + pad, x3 + tw // 2, header + pad + th], fill=ACCENT, width=2)
    draw.rectangle([x3, header + pad, x3 + tw, header + pad + th], outline=BORDER, width=2)
    draw_badge(draw, x3 + 8, header + pad + 10, "2.5x 左侧 VSM | 右侧 MegaLights", font(13, True))

    ev = entries.get("Special:Stress15_VSM", {})
    em = entries.get("Special:Stress15_MegaLights", {})
    v_gpu, m_gpu = ev.get("smoothed_gpu_ms", 0.0), em.get("smoothed_gpu_ms", 0.0)
    v_sh = ev.get("profilegpu", {}).get("shadow_vsm_ms", 0.0)
    m_ml = em.get("profilegpu", {}).get("megalights_ms", 0.0)
    fid = image_fidelity(im_vsm, im_ml)

    fy = header + pad + th + pad
    draw.rectangle([pad, fy, canvas.width - pad, fy + footer - 18], fill=PANEL, outline=BORDER, width=2)
    drop_pct = (1.0 - m_gpu / max(v_gpu, 0.01)) * 100.0
    ml_status = "已激活实测 Pass" if m_ml > 0.0 else "未检出 MegaLights Pass (请核查 HWRT/PPV)"
    draw.text((pad + 20, fy + 16),
        f"整帧 GPU 耗时 (1080p) :   传统 VSM {v_gpu:.2f} ms   |   MegaLights {m_gpu:.2f} ms   |   耗时降低 {drop_pct:.1f}% (-{v_gpu-m_gpu:.2f} ms)   |   SSIM = {fid['ssim']:.4f} / PSNR = {fid['psnr_db']:.2f} dB",
        font=font(17, True), fill=TEXT)
    draw.text((pad + 20, fy + 56),
        f"专项 Pass 耗时 (ProfileGPU) :   VSM Shadow/Proj = {v_sh:.3f} ms   |   MegaLights Pass = {m_ml:.3f} ms ({ml_status})   |   VRAM VSM={ev.get('streaming_vram_mb',0):.0f} MB vs ML={em.get('streaming_vram_mb',0):.0f} MB",
        font=font(15), fill=TEXT_DIM)

    out = WORK3_DIR / "work3_megalights_vs_vsm.png"
    canvas.save(out)
    print(f"Saved {out}")


def build_vsm_cache_optimization(entries: dict):
    p_u = SPECIAL_DIR / "03_VSM_Uncached_Baseline.png"
    p_c = SPECIAL_DIR / "04_VSM_Cached_Optimized.png"
    if not (p_u.exists() and p_c.exists()):
        return

    im_u = Image.open(p_u).convert("RGB")
    im_c = Image.open(p_c).convert("RGB")
    tw, th = 900, 506
    pad = 22
    header = 88
    footer = 96
    canvas = Image.new("RGB", (tw * 2 + pad * 3, header + pad + th + pad + footer), BG)
    draw = ImageDraw.Draw(canvas)

    draw.text((pad, 18), "作品 3 · VSM 阴影缓存页失效验证（植被 WPO 距离剔除前后实测）", font=font(26, True), fill=ACCENT)
    draw.text((pad, 52), "ShowcaseCam_04 植被密集区 · VisualizeVirtualShadowMap + ShowCachedPagesOnly", font=font(15), fill=TEXT_DIM)

    canvas.paste(im_u.resize((tw, th), Image.Resampling.LANCZOS), (pad, header + pad))
    draw.rectangle([pad, header + pad, pad + tw, header + pad + th], outline=RED, width=2)
    draw_badge(draw, pad + 12, header + pad + 12, "优化前 · WPO Disable=0 + 蕨类全投阴影", font(16, True), fg=RED)

    x2 = pad * 2 + tw
    canvas.paste(im_c.resize((tw, th), Image.Resampling.LANCZOS), (x2, header + pad))
    draw.rectangle([x2, header + pad, x2 + tw, header + pad + th], outline=GREEN, width=2)
    draw_badge(draw, x2 + 12, header + pad + 12, "优化后 · WPO Disable=1800 cm + 小型蕨类关阴影", font(16, True), fg=GREEN)

    eu = entries.get("Special:VSM_Uncached_Baseline", {})
    ec = entries.get("Special:VSM_Cached_Optimized", {})
    u_sh = eu.get("profilegpu", {}).get("shadow_vsm_ms", 0.0)
    c_sh = ec.get("profilegpu", {}).get("shadow_vsm_ms", 0.0)
    fy = header + pad + th + pad
    draw.rectangle([pad, fy, canvas.width - pad, fy + footer - 18], fill=PANEL, outline=BORDER, width=2)
    sh_drop = (1.0 - c_sh / max(u_sh, 0.001)) * 100.0 if u_sh > 0 else 0.0
    draw.text((pad + 20, fy + 24),
        f"ShadowDepths/VSM Pass :   优化前 {u_sh:.3f} ms  →  优化后 {c_sh:.3f} ms (耗时降低 {sh_drop:.1f}%)   |   整帧 GPU : {eu.get('smoothed_gpu_ms',0):.2f} ms → {ec.get('smoothed_gpu_ms',0):.2f} ms",
        font=font(17, True), fill=TEXT)

    out = WORK3_DIR / "work3_vsm_cache_optimization.png"
    canvas.save(out)
    print(f"Saved {out}")


def build_dual_gate_dashboard(entries: dict, summaries: dict, gates: list[dict]):
    w, h = 1600, 920
    canvas = Image.new("RGB", (w, h), BG)
    draw = ImageDraw.Draw(canvas)

    passed = sum(1 for g in gates if g["status"] == "PASS")
    draw.text((38, 20), "作品 3 · UE 5.9 零耦合“画质 + 性能”自动化双门禁总览仪表盘", font=font(28, True), fill=ACCENT)
    draw.text((38, 56), f"RTX 4060 Laptop (8 GB VRAM) · 6 机位 × 4 档 (24 组实测) · 门禁通过率：{passed} / {len(gates)}", font=font(16), fill=TEXT_DIM)

    # Top: 8 gate badges
    gx, gy = 38, 98
    bw, bh = 370, 74
    gap = 14
    for i, g in enumerate(gates):
        col = i % 4
        row = i // 4
        x0 = gx + col * (bw + gap)
        y0 = gy + row * (bh + gap)
        scol = GREEN if g["status"] == "PASS" else (AMBER if g["status"] == "WARN" else RED)
        draw.rectangle([x0, y0, x0 + bw, y0 + bh], fill=PANEL, outline=scol, width=2)
        draw.text((x0 + 14, y0 + 12), g["name"], font=font(15, True), fill=TEXT)
        draw.text((x0 + 14, y0 + 40), f"{g['actual']}  (阈值 {g['target']})", font=font(13), fill=TEXT_DIM)
        draw.rectangle([x0 + bw - 68, y0 + 10, x0 + bw - 12, y0 + 34], fill=scol)
        draw.text((x0 + bw - 59, y0 + 13), g["status"], font=font(12, True), fill=(8, 16, 20))

    # Bottom table: 6 cams x 4 tiers summary
    ty = 282
    draw.rectangle([38, ty, w - 38, h - 32], fill=PANEL, outline=BORDER, width=2)
    draw.text((58, ty + 14), "四档 6 机位全量量化报表（GPU ms / 过曝% / 死黑% / SSIM vs High / VRAM MB）", font=font(18, True), fill=ACCENT)

    headers = ["档位 / 机位", "Cam 01", "Cam 02", "Cam 03", "Cam 04", "Cam 05 (含扫描)", "Cam 06 (叠光)", "6 机位均值"]
    xs = [58, 280, 445, 610, 775, 940, 1135, 1320]
    hy = ty + 54
    draw.line([54, hy + 28, w - 54, hy + 28], fill=BORDER, width=1)
    for x, h_txt in zip(xs, headers):
        draw.text((x, hy), h_txt, font=font(14, True), fill=ACCENT)

    row_y = hy + 42
    for tier in TIERS:
        draw.text((xs[0], row_y + 10), TIER_LABELS[tier], font=font(14, True), fill=ACCENT if tier == "High" else TEXT)
        for ci in range(1, 7):
            e = entries.get(f"{tier}:ShowcaseCam_{ci:02d}", {})
            gms = e.get("smoothed_gpu_ms", 0.0)
            ssim = e.get("fidelity_vs_high", {}).get("ssim", 1.0)
            ov = e.get("histogram", {}).get("overexposed_pct", 0.0)
            draw.text((xs[ci], row_y), f"{gms:.2f} ms", font=font(15, True), fill=TEXT)
            draw.text((xs[ci], row_y + 22), f"SSIM {ssim:.3f} | 曝{ov:.1f}%", font=font(12), fill=TEXT_DIM)

        s = summaries.get(tier, {})
        mg = s.get("mean_smoothed_gpu_ms", 0.0)
        ms_ssim = s.get("mean_ssim_vs_high", 1.0)
        mv = s.get("mean_streaming_vram_mb", 0.0)
        draw.text((xs[7], row_y), f"{mg:.2f} ms ({1000/max(mg,0.1):.0f} FPS)", font=font(15, True), fill=GREEN if tier != "Baseline_Unoptimized" else RED)
        draw.text((xs[7], row_y + 22), f"SSIM {ms_ssim:.3f} | {mv:.0f} MB", font=font(12), fill=TEXT_DIM)
        row_y += 66
        draw.line([54, row_y - 10, w - 54, row_y - 10], fill=GRID, width=1)

    # Bottom note: shader metrics before/after if present
    sb_path = WORK3_DIR / "shader_metrics_before.json"
    sa_path = WORK3_DIR / "shader_metrics_after.json"
    if sb_path.exists() and sa_path.exists():
        sb = json.loads(sb_path.read_text(encoding="utf-8")).get("materials", {})
        sa = json.loads(sa_path.read_text(encoding="utf-8")).get("materials", {})
        g_b = sb.get("MI_Ground_RainAlley_HeightBlend", {}).get("Medium", {}).get("ps_instructions", "?")
        g_a = sa.get("MI_Ground_RainAlley_HeightBlend", {}).get("Medium", {}).get("ps_instructions", "?")
        w_h = sa.get("MI_Wall_AncientStone_Triplanar", {}).get("High", {})
        w_m = sa.get("MI_Wall_AncientStone_Triplanar", {}).get("Medium", {})
        draw.text(
            (58, h - 78),
            f"BasePass 着色器分级实测 (EMaterialQualityLevel 修复后)：地面 {g_b} → {g_a} PS  |  三平面石墙 High {w_h.get('ps_instructions','?')} → Medium {w_m.get('ps_instructions','?')} PS，纹理采样 {w_h.get('ps_texture_samples','?')} → {w_m.get('ps_texture_samples','?')} 次",
            font=font(16, True),
            fill=ACCENT,
        )

    out = WORK3_DIR / "work3_dual_gate_dashboard.png"
    canvas.save(out)
    print(f"Saved {out}")


def run_ue_capture(ue_exe: str, project_path: str, map_path: str):
    if not project_path:
        raise ValueError("Please pass --project path/to/YourProject.uproject when using --capture")
    cmd = [
        ue_exe, str(Path(project_path).resolve()),
        map_path,
        "-game", "-ResX=1920", "-ResY=1080", "-windowed",
        "-Work3DualGate", "-unattended", "-nop4", "-nosplash",
        f"-abslog={LOG_PATH}",
    ]
    print("Launching UE 5.9 -Work3DualGate:", " ".join(cmd))
    subprocess.run(cmd, check=True)


def main():
    default_ue = os.environ.get(
        "UE_EDITOR_EXE",
        r"C:\Program Files\Epic Games\UE_5.9\Engine\Binaries\Win64\UnrealEditor.exe",
    )
    parser = argparse.ArgumentParser(
        description="Zero-coupling UE 5.9 Visual Quality + GPU Performance Dual-Gate Analyzer"
    )
    parser.add_argument("--capture", action="store_true", help="Run UE 5.9 -Work3DualGate before analysis")
    parser.add_argument("--ue-editor", default=default_ue, help="Path to UnrealEditor.exe (or set UE_EDITOR_EXE)")
    parser.add_argument("--project", default="", help="Path to target .uproject (required with --capture)")
    parser.add_argument("--map", default="/Game/MyRenderTech/Maps/L_RainAlley_Showcase", help="UE map path for --capture")
    parser.add_argument("--work-dir", default="", help="Directory containing Captures/, Special/, and work3_raw_telemetry.json")
    parser.add_argument("--log", default="", help="Path to UE ProfileGPU log file")
    args = parser.parse_args()

    configure_paths(args.work_dir or None, args.log or None)
    WORK3_DIR.mkdir(parents=True, exist_ok=True)
    if args.capture:
        run_ue_capture(args.ue_editor, args.project, args.map)

    if not TELEMETRY_PATH.exists():
        raise FileNotFoundError(f"Missing {TELEMETRY_PATH}. Run with --capture first.")

    telemetry = json.loads(TELEMETRY_PATH.read_text(encoding="utf-8"))
    profilegpu = parse_profilegpu_log(LOG_PATH)

    # Index samples by key
    entries: dict[str, dict] = {}
    for s in telemetry.get("samples", []):
        key = s["key"]
        rec = dict(s)
        rec["profilegpu"] = profilegpu.get(key, {})
        entries[key] = rec

    # Load High reference images for SSIM/PSNR
    high_refs: dict[int, Image.Image] = {}
    for ci in range(1, 7):
        p = CAPTURES_DIR / "High" / f"ShowcaseCam_{ci:02d}.png"
        if p.exists():
            high_refs[ci] = Image.open(p).convert("RGB")

    # Compute histogram + fidelity vs High
    for key, rec in entries.items():
        tier = rec["tier"]
        ci = rec["cam_index"]
        if tier in TIERS:
            img_path = CAPTURES_DIR / tier / f"ShowcaseCam_{ci:02d}.png"
            if img_path.exists():
                im = Image.open(img_path).convert("RGB")
                rec["histogram"] = image_histogram_stats(im)
                if ci in high_refs:
                    rec["fidelity_vs_high"] = (
                        {"ssim": 1.0, "psnr_db": 99.0, "mae_rgb": 0.0}
                        if tier == "High"
                        else image_fidelity(high_refs[ci], im)
                    )

    # Aggregate tier summaries
    summaries: dict[str, dict] = {}
    for tier in TIERS:
        rows = [entries[f"{tier}:ShowcaseCam_{ci:02d}"] for ci in range(1, 7) if f"{tier}:ShowcaseCam_{ci:02d}" in entries]
        if not rows:
            continue
        gpu_vals = [r["smoothed_gpu_ms"] for r in rows]
        pg_vals = [r["profilegpu"].get("total_gpu_ms") or r["smoothed_gpu_ms"] for r in rows]
        summaries[tier] = {
            "count": len(rows),
            "mean_smoothed_gpu_ms": round(float(np.mean(gpu_vals)), 3),
            "p95_smoothed_gpu_ms": round(float(np.percentile(gpu_vals, 95)), 3),
            "max_smoothed_gpu_ms": round(float(np.max(gpu_vals)), 3),
            "mean_profile_total_ms": round(float(np.mean(pg_vals)), 3),
            "mean_basepass_ms": round(float(np.mean([r["profilegpu"].get("basepass_ms", 0.0) for r in rows])), 3),
            "mean_nanite_vis_ms": round(float(np.mean([r["profilegpu"].get("nanite_vis_ms", 0.0) for r in rows])), 3),
            "mean_shadow_vsm_ms": round(float(np.mean([r["profilegpu"].get("shadow_vsm_ms", 0.0) for r in rows])), 3),
            "mean_direct_lighting_ms": round(float(np.mean([r["profilegpu"].get("direct_lighting_ms", 0.0) for r in rows])), 3),
            "mean_lumen_ms": round(float(np.mean([r["profilegpu"].get("lumen_ms", 0.0) for r in rows])), 3),
            "mean_volumetric_fog_ms": round(float(np.mean([r["profilegpu"].get("volumetric_fog_ms", 0.0) for r in rows])), 3),
            "mean_post_processing_ms": round(float(np.mean([r["profilegpu"].get("post_processing_ms", 0.0) for r in rows])), 3),
            "mean_tsr_ms": round(float(np.mean([r["profilegpu"].get("tsr_ms", 0.0) for r in rows])), 3),
            "mean_streaming_vram_mb": round(float(np.mean([r["streaming_vram_mb"] for r in rows])), 1),
            "mean_ssim_vs_high": round(float(np.mean([r.get("fidelity_vs_high", {}).get("ssim", 1.0) for r in rows])), 4),
            "mean_overexposed_pct": round(float(np.mean([r.get("histogram", {}).get("overexposed_pct", 0.0) for r in rows])), 3),
            "mean_crushed_black_pct": round(float(np.mean([r.get("histogram", {}).get("crushed_black_pct", 0.0) for r in rows])), 3),
        }

    # Evaluate 8 automated dual-gate checks
    b_ms = summaries.get("Baseline_Unoptimized", {}).get("mean_smoothed_gpu_ms", 99.0)
    h_ms = summaries.get("High", {}).get("mean_smoothed_gpu_ms", 99.0)
    m_ms = summaries.get("Mid", {}).get("mean_smoothed_gpu_ms", 99.0)
    l_ms = summaries.get("Low", {}).get("mean_smoothed_gpu_ms", 99.0)
    drop_pct = (1.0 - h_ms / max(b_ms, 0.01)) * 100.0
    m_ssim = summaries.get("Mid", {}).get("mean_ssim_vs_high", 0.0)
    m_over = summaries.get("Mid", {}).get("mean_overexposed_pct", 99.0)
    l_ssim = summaries.get("Low", {}).get("mean_ssim_vs_high", 0.0)
    max_vram = max(summaries.get(t, {}).get("mean_streaming_vram_mb", 0.0) for t in ("High", "Mid", "Low"))
    scan_ms = entries.get("High:ShowcaseCam_05", {}).get("profilegpu", {}).get("tactical_scan_ms", 0.0)

    gates = [
        {"name": "G1 · High 帧耗预算", "target": "≤ 16.67 ms", "actual": f"{h_ms:.2f} ms", "status": "PASS" if h_ms <= 16.67 else "FAIL"},
        {"name": "G2 · Mid 帧耗预算", "target": "≤ 11.11 ms", "actual": f"{m_ms:.2f} ms", "status": "PASS" if m_ms <= 11.11 else "FAIL"},
        {"name": "G3 · Low 帧耗预算", "target": "≤ 8.33 ms", "actual": f"{l_ms:.2f} ms", "status": "PASS" if l_ms <= 8.33 else "FAIL"},
        {"name": "G4 · 基线优化降幅", "target": "≥ 30.0%", "actual": f"{drop_pct:.1f}%", "status": "PASS" if drop_pct >= 30.0 else "FAIL"},
        {"name": "G5 · Mid 画质保真度", "target": "SSIM ≥ 0.80 & 曝≤5%", "actual": f"SSIM {m_ssim:.3f} / 曝{m_over:.1f}%", "status": "PASS" if (m_ssim >= 0.80 and m_over <= 5.0) else "WARN"},
        {"name": "G6 · Low 画质可读性", "target": "SSIM ≥ 0.62", "actual": f"SSIM {l_ssim:.3f}", "status": "PASS" if l_ssim >= 0.62 else "WARN"},
        {"name": "G7 · 8 GB 显存安全线", "target": "≤ 2500 MB", "actual": f"{max_vram:.0f} MB", "status": "PASS" if max_vram <= 2500.0 else "FAIL"},
        {"name": "G8 · TacticalScanPass", "target": "≤ 0.25 ms", "actual": f"{scan_ms:.3f} ms", "status": "PASS" if (0.0 < scan_ms <= 0.25) else "WARN"},
    ]

    report = {
        "engine_version": telemetry.get("engine_version", "5.9.0"),
        "gpu_adapter": telemetry.get("gpu_adapter", "Unknown"),
        "output_resolution": telemetry.get("output_resolution", "1920x1080"),
        "gates": gates,
        "tier_summaries": summaries,
        "entries": entries,
    }
    out_json = WORK3_DIR / "dual_gate_report.json"
    out_json.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"Saved {out_json}")

    build_tier_visual_matrix(entries, summaries)
    build_gpu_pass_breakdown(summaries)
    build_megalights_vs_vsm(entries)
    build_vsm_cache_optimization(entries)
    build_dual_gate_dashboard(entries, summaries, gates)

    print("\n=== DUAL GATE SUMMARY ===")
    for g in gates:
        print(f"  [{g['status']}] {g['name']}: {g['actual']} (target {g['target']})")


if __name__ == "__main__":
    main()

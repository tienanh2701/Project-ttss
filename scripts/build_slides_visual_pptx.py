#!/usr/bin/env python3
"""Trình tạo bộ slide thuyết trình trực quan (16 slide, tỷ lệ 16:9, không trích code)
cho dự án Song song hóa Thuật toán Nén & Giải mã Huffman trên CPU đa nhân (OpenMP).

Trọng tâm:
  - Phân tích 4 pha tuần tự của Huffman và quyết định chọn pha nào để song song hóa.
  - Áp dụng chi tiết quy trình thiết kế song song PCAM (Partitioning, Communication,
    Agglomeration, Mapping) kèm sơ đồ khối trực quan cho từng bước.
  - Minh họa trực quan 3 cạm bẫy hiệu năng OpenMP (False Sharing, Load Imbalance,
    Branch Misprediction) mà không cần trích mã nguồn.
  - Kết quả thực nghiệm cốt lõi (Exp 1, Exp 3, Exp 4) và lộ trình phân công Git của nhóm.

Chạy với `python -B`:
  python -B scripts/build_slides_visual_pptx.py --out "C:/Users/Admin/Downloads/Slide_Song_Song_Hoa_Huffman_PCAM_Visual.pptx"
"""

from __future__ import annotations

import argparse
import re
import tempfile
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

import numpy as np
from PIL import Image
from pptx import Presentation
from pptx.dml.color import RGBColor
from pptx.enum.shapes import MSO_SHAPE
from pptx.enum.text import MSO_ANCHOR, PP_ALIGN
from pptx.oxml.ns import qn
from pptx.oxml.xmlchemy import OxmlElement
from pptx.util import Inches, Pt


# ==============================================================================
# Bảng màu & hằng số bố cục 16:9 (13.333 x 7.5 in)
# ==============================================================================
SLIDE_W = Inches(13.333)
SLIDE_H = Inches(7.5)

NAVY = RGBColor(0x1B, 0x36, 0x5D)
BLUE = RGBColor(0x2B, 0x6C, 0xB0)
SKY_BG = RGBColor(0xEB, 0xF4, 0xFF)
TEAL = RGBColor(0x0D, 0x94, 0x88)
TEAL_BG = RGBColor(0xEC, 0xFD, 0xFB)
AMBER = RGBColor(0xB4, 0x53, 0x09)
AMBER_BG = RGBColor(0xFF, 0xFB, 0xEB)
CRIMSON = RGBColor(0xC5, 0x30, 0x30)
RED_BG = RGBColor(0xFE, 0xF2, 0xF2)
PURPLE = RGBColor(0x6B, 0x46, 0xC1)
PURPLE_BG = RGBColor(0xF5, 0xF3, 0xFF)
SLATE = RGBColor(0x4A, 0x55, 0x68)
DARK = RGBColor(0x1A, 0x20, 0x2C)
WHITE = RGBColor(0xFF, 0xFF, 0xFF)
CARD_BG = RGBColor(0xF4, 0xF7, 0xFA)
BORDER = RGBColor(0xCB, 0xD5, 0xE0)
ZEBRA = RGBColor(0xF8, 0xFA, 0xFC)

FONT_MAIN = "Segoe UI"
TOTAL_SLIDES = 16


# ==============================================================================
# Tách biểu đồ đa khung 300 DPI thành ảnh đơn lớn
# ==============================================================================
def _trim_white(im: Image.Image, pad: int = 22) -> Image.Image:
    rgb = im.convert("RGB")
    arr = np.asarray(rgb)
    mask = (arr < 246).any(axis=2)
    ys, xs = np.where(mask)
    if len(xs) == 0 or len(ys) == 0:
        return rgb
    y0, y1 = int(ys.min()), int(ys.max()) + 1
    x0, x1 = int(xs.min()), int(xs.max()) + 1
    cropped = rgb.crop((x0, y0, x1, y1))
    canvas = Image.new("RGB", (cropped.width + 2 * pad, cropped.height + 2 * pad), (255, 255, 255))
    canvas.paste(cropped, (pad, pad))
    return canvas


def prepare_figures(fig_dir: Path, tmp_dir: Path) -> Dict[str, Path]:
    out: Dict[str, Path] = {
        "exp1": fig_dir / "fig2_exp1_tree_breakeven.png",
    }
    split_specs: List[Tuple[str, int, int, str, str]] = [
        ("fig4_exp3_strong_scaling.png", 120, 2040, "exp3_a", "exp3_b"),
        ("fig5_exp4_global_vs_block.png", 160, 2025, "exp4_d2", "exp4_d3"),
    ]
    for fname, top_y, split_x, lkey, rkey in split_specs:
        src = fig_dir / fname
        if not src.exists():
            raise FileNotFoundError(f"Thiếu tệp hình ảnh: {src}")
        with Image.open(src) as im:
            w, h = im.size
            left_im = _trim_white(im.crop((0, top_y, split_x, h)), pad=22)
            right_im = _trim_white(im.crop((split_x, top_y, w, h)), pad=22)
            lp = tmp_dir / f"{lkey}.png"
            rp = tmp_dir / f"{rkey}.png"
            left_im.save(lp, format="PNG")
            right_im.save(rp, format="PNG")
            out[lkey] = lp
            out[rkey] = rp
    return out


# ==============================================================================
# Hàm trợ giúp dựng slide và vẽ sơ đồ khối vector
# ==============================================================================
def set_cell_border(cell, color_hex: str = "CBD5E0", sz: str = "6350") -> None:
    tcPr = cell._tc.get_or_add_tcPr()
    for edge in ("lnL", "lnR", "lnT", "lnB"):
        existing = tcPr.find(qn(f"a:{edge}"))
        if existing is not None:
            tcPr.remove(existing)
        ln = OxmlElement(f"a:{edge}")
        ln.set("w", sz)
        if edge in ("lnL", "lnR"):
            ln.append(OxmlElement("a:noFill"))
        else:
            solidFill = OxmlElement("a:solidFill")
            srgb = OxmlElement("a:srgbClr")
            srgb.set("val", color_hex)
            solidFill.append(srgb)
            ln.append(solidFill)
        tcPr.append(ln)


def add_rich_paragraph(
    tf,
    text: str,
    font_size: float = 12.0,
    color: RGBColor = DARK,
    bold: bool = False,
    italic: bool = False,
    align: PP_ALIGN = PP_ALIGN.LEFT,
    space_after: float = 4.0,
    first_para: bool = False,
    bullet_prefix: Optional[str] = None,
    line_spacing: float = 1.18,
) -> None:
    p = tf.paragraphs[0] if first_para else tf.add_paragraph()
    p.alignment = align
    p.space_after = Pt(space_after)
    p.space_before = Pt(0)
    p.line_spacing = line_spacing

    if bullet_prefix:
        r_b = p.add_run()
        r_b.text = bullet_prefix
        r_b.font.name = FONT_MAIN
        r_b.font.size = Pt(font_size)
        r_b.font.bold = True
        r_b.font.color.rgb = BLUE

    def _emit(seg: str, is_bold: bool, is_italic: bool) -> None:
        if not seg:
            return
        run = p.add_run()
        run.text = seg
        run.font.name = FONT_MAIN
        run.font.size = Pt(font_size)
        run.font.bold = bold or is_bold
        run.font.italic = italic or is_italic
        run.font.color.rgb = color

    token_re = re.compile(r"(\*\*.*?\*\*|\*[^*]+\*)")
    pos = 0
    for m in token_re.finditer(text):
        if m.start() > pos:
            _emit(text[pos:m.start()], False, False)
        tok = m.group(0)
        if tok.startswith("**") and tok.endswith("**"):
            _emit(tok[2:-2], True, False)
        elif tok.startswith("*") and tok.endswith("*"):
            _emit(tok[1:-1], False, True)
        pos = m.end()
    if pos < len(text):
        _emit(text[pos:], False, False)


def add_header_footer(slide, section: str, title: str, slide_num: int) -> None:
    bar = slide.shapes.add_shape(MSO_SHAPE.RECTANGLE, Inches(0), Inches(0), SLIDE_W, Inches(0.88))
    bar.fill.solid()
    bar.fill.fore_color.rgb = NAVY
    bar.line.fill.background()

    accent = slide.shapes.add_shape(MSO_SHAPE.RECTANGLE, Inches(0), Inches(0.88), SLIDE_W, Inches(0.055))
    accent.fill.solid()
    accent.fill.fore_color.rgb = TEAL
    accent.line.fill.background()

    tb_sec = slide.shapes.add_textbox(Inches(0.5), Inches(0.08), Inches(10.8), Inches(0.24))
    tf_s = tb_sec.text_frame
    tf_s.margin_left = tf_s.margin_right = tf_s.margin_top = tf_s.margin_bottom = 0
    add_rich_paragraph(tf_s, section.upper(), font_size=9.5, color=RGBColor(0x90, 0xCD, 0xF4), bold=True, first_para=True, space_after=0)

    tb_t = slide.shapes.add_textbox(Inches(0.5), Inches(0.32), Inches(12.2), Inches(0.48))
    tf_t = tb_t.text_frame
    tf_t.margin_left = tf_t.margin_right = tf_t.margin_top = tf_t.margin_bottom = 0
    add_rich_paragraph(tf_t, title, font_size=20.0, color=WHITE, bold=True, first_para=True, space_after=0)

    fline = slide.shapes.add_shape(MSO_SHAPE.RECTANGLE, Inches(0.5), Inches(7.08), Inches(12.333), Inches(0.015))
    fline.fill.solid()
    fline.fill.fore_color.rgb = BORDER
    fline.line.fill.background()

    tb_fl = slide.shapes.add_textbox(Inches(0.5), Inches(7.13), Inches(9.5), Inches(0.26))
    tf_fl = tb_fl.text_frame
    tf_fl.margin_left = tf_fl.margin_right = tf_fl.margin_top = tf_fl.margin_bottom = 0
    add_rich_paragraph(
        tf_fl,
        "MI4364 — Tính toán song song (HUST)  |  Song song hóa Huffman theo quy trình PCAM (OpenMP)",
        font_size=9.0,
        color=SLATE,
        first_para=True,
        space_after=0,
    )

    tb_fr = slide.shapes.add_textbox(Inches(11.3), Inches(7.13), Inches(1.533), Inches(0.26))
    tf_fr = tb_fr.text_frame
    tf_fr.margin_left = tf_fr.margin_right = tf_fr.margin_top = tf_fr.margin_bottom = 0
    add_rich_paragraph(
        tf_fr,
        f"{slide_num} / {TOTAL_SLIDES}",
        font_size=9.5,
        color=NAVY,
        bold=True,
        align=PP_ALIGN.RIGHT,
        first_para=True,
        space_after=0,
    )


def add_box(
    slide,
    x: float,
    y: float,
    w: float,
    h: float,
    text: str = "",
    fill: RGBColor = CARD_BG,
    border: RGBColor = BORDER,
    text_color: RGBColor = DARK,
    font_size: float = 11.5,
    bold: bool = False,
    align: PP_ALIGN = PP_ALIGN.CENTER,
    rounded: bool = True,
    border_pt: float = 1.0,
) -> object:
    shape_type = MSO_SHAPE.ROUNDED_RECTANGLE if rounded else MSO_SHAPE.RECTANGLE
    shp = slide.shapes.add_shape(shape_type, Inches(x), Inches(y), Inches(w), Inches(h))
    if rounded:
        shp.adjustments[0] = 0.08
    shp.fill.solid()
    shp.fill.fore_color.rgb = fill
    if border is not None:
        shp.line.color.rgb = border
        shp.line.width = Pt(border_pt)
    else:
        shp.line.fill.background()
    if text:
        tf = shp.text_frame
        tf.word_wrap = True
        tf.vertical_anchor = MSO_ANCHOR.MIDDLE
        tf.margin_left = Inches(0.08)
        tf.margin_right = Inches(0.08)
        tf.margin_top = Inches(0.05)
        tf.margin_bottom = Inches(0.05)
        lines = text.split("\n")
        for idx, ln in enumerate(lines):
            add_rich_paragraph(
                tf,
                ln,
                font_size=font_size,
                color=text_color,
                bold=bold if idx == 0 else False,
                align=align,
                space_after=2.0 if idx < len(lines) - 1 else 0.0,
                first_para=(idx == 0),
                line_spacing=1.12,
            )
    return shp


def add_card(
    slide,
    x: float,
    y: float,
    w: float,
    h: float,
    title: str,
    bullets: Sequence[str],
    accent_color: RGBColor = BLUE,
    bg_color: RGBColor = CARD_BG,
    title_size: float = 12.5,
    body_size: float = 11.2,
    bullet_char: str = "• ",
) -> None:
    box = slide.shapes.add_shape(MSO_SHAPE.ROUNDED_RECTANGLE, Inches(x), Inches(y), Inches(w), Inches(h))
    box.adjustments[0] = 0.04
    box.fill.solid()
    box.fill.fore_color.rgb = bg_color
    box.line.color.rgb = BORDER
    box.line.width = Pt(0.85)

    strip = slide.shapes.add_shape(MSO_SHAPE.RECTANGLE, Inches(x), Inches(y + 0.05), Inches(0.075), Inches(h - 0.10))
    strip.fill.solid()
    strip.fill.fore_color.rgb = accent_color
    strip.line.fill.background()

    tb = slide.shapes.add_textbox(Inches(x + 0.18), Inches(y + 0.10), Inches(w - 0.28), Inches(h - 0.16))
    tf = tb.text_frame
    tf.word_wrap = True
    tf.margin_left = tf.margin_right = tf.margin_top = tf.margin_bottom = 0

    add_rich_paragraph(tf, title, font_size=title_size, color=accent_color, bold=True, space_after=5.0, first_para=True)
    for b in bullets:
        add_rich_paragraph(tf, b, font_size=body_size, color=DARK, space_after=3.5, bullet_prefix=bullet_char, line_spacing=1.15)


def add_arrow_right(slide, x: float, y: float, w: float, h: float, color: RGBColor = BLUE) -> None:
    arr = slide.shapes.add_shape(MSO_SHAPE.RIGHT_ARROW, Inches(x), Inches(y), Inches(w), Inches(h))
    arr.fill.solid()
    arr.fill.fore_color.rgb = color
    arr.line.fill.background()


def add_arrow_down(slide, x: float, y: float, w: float, h: float, color: RGBColor = BLUE) -> None:
    arr = slide.shapes.add_shape(MSO_SHAPE.DOWN_ARROW, Inches(x), Inches(y), Inches(w), Inches(h))
    arr.fill.solid()
    arr.fill.fore_color.rgb = color
    arr.line.fill.background()


def add_badge(slide, x: float, y: float, w: float, h: float, text: str, fill: RGBColor, text_color: RGBColor = WHITE, font_size: float = 10.0) -> None:
    shp = slide.shapes.add_shape(MSO_SHAPE.ROUNDED_RECTANGLE, Inches(x), Inches(y), Inches(w), Inches(h))
    shp.adjustments[0] = 0.45
    shp.fill.solid()
    shp.fill.fore_color.rgb = fill
    shp.line.fill.background()
    tf = shp.text_frame
    tf.word_wrap = False
    tf.vertical_anchor = MSO_ANCHOR.MIDDLE
    tf.margin_left = tf.margin_right = tf.margin_top = tf.margin_bottom = 0
    add_rich_paragraph(tf, text, font_size=font_size, color=text_color, bold=True, align=PP_ALIGN.CENTER, first_para=True, space_after=0)


def add_picture_fit(slide, img_path: Path, x: float, y: float, max_w: float, max_h: float, frame: bool = True) -> None:
    with Image.open(img_path) as im:
        iw, ih = im.size
    ratio = min(max_w / iw, max_h / ih)
    pw, ph = iw * ratio, ih * ratio
    px = x + (max_w - pw) / 2.0
    py = y + (max_h - ph) / 2.0
    if frame:
        bg = slide.shapes.add_shape(
            MSO_SHAPE.ROUNDED_RECTANGLE, Inches(px - 0.06), Inches(py - 0.06), Inches(pw + 0.12), Inches(ph + 0.12)
        )
        bg.adjustments[0] = 0.02
        bg.fill.solid()
        bg.fill.fore_color.rgb = WHITE
        bg.line.color.rgb = BORDER
        bg.line.width = Pt(0.8)
    slide.shapes.add_picture(str(img_path), Inches(px), Inches(py), width=Inches(pw), height=Inches(ph))


def add_table(
    slide,
    x: float,
    y: float,
    w: float,
    h: float,
    headers: Sequence[str],
    rows: Sequence[Sequence[str]],
    col_widths: Sequence[float],
    font_size: float = 10.8,
    alignments: Optional[Sequence[PP_ALIGN]] = None,
    highlight_rows: Optional[Sequence[int]] = None,
) -> None:
    tbl_shape = slide.shapes.add_table(len(rows) + 1, len(headers), Inches(x), Inches(y), Inches(w), Inches(h))
    tbl = tbl_shape.table
    for ci, cw in enumerate(col_widths):
        tbl.columns[ci].width = Inches(cw)

    for ci, htxt in enumerate(headers):
        cell = tbl.cell(0, ci)
        cell.fill.solid()
        cell.fill.fore_color.rgb = NAVY
        cell.vertical_anchor = MSO_ANCHOR.MIDDLE
        cell.margin_left = Inches(0.08)
        cell.margin_right = Inches(0.08)
        cell.margin_top = Inches(0.04)
        cell.margin_bottom = Inches(0.04)
        set_cell_border(cell, "1B365D", "9525")
        align = alignments[ci] if alignments else PP_ALIGN.LEFT
        add_rich_paragraph(cell.text_frame, htxt, font_size=font_size, color=WHITE, bold=True, align=align, first_para=True, space_after=0)

    hi_set = set(highlight_rows or [])
    for ri, row in enumerate(rows):
        is_hi = ri in hi_set
        bg = TEAL_BG if is_hi else (ZEBRA if ri % 2 == 1 else WHITE)
        for ci, val in enumerate(row):
            cell = tbl.cell(ri + 1, ci)
            cell.fill.solid()
            cell.fill.fore_color.rgb = bg
            cell.vertical_anchor = MSO_ANCHOR.MIDDLE
            cell.margin_left = Inches(0.08)
            cell.margin_right = Inches(0.08)
            cell.margin_top = Inches(0.04)
            cell.margin_bottom = Inches(0.04)
            set_cell_border(cell, "CBD5E0", "6350")
            align = alignments[ci] if alignments else PP_ALIGN.LEFT
            add_rich_paragraph(
                cell.text_frame,
                val,
                font_size=font_size,
                color=NAVY if is_hi else DARK,
                bold=is_hi,
                align=align,
                first_para=True,
                space_after=0,
            )


def add_section_label(slide, x: float, y: float, w: float, text: str, color: RGBColor = NAVY, size: float = 12.5) -> None:
    tb = slide.shapes.add_textbox(Inches(x), Inches(y), Inches(w), Inches(0.32))
    tf = tb.text_frame
    tf.margin_left = tf.margin_right = tf.margin_top = tf.margin_bottom = 0
    add_rich_paragraph(tf, text, font_size=size, color=color, bold=True, first_para=True, space_after=0)


# ==============================================================================
# Xây dựng 16 slide trực quan không trích code
# ==============================================================================
def build_deck(project_root: Path, out_path: Path) -> None:
    fig_dir = project_root / "report" / "figures"
    with tempfile.TemporaryDirectory(prefix="phuff_vis_") as tmp:
        figs = prepare_figures(fig_dir, Path(tmp))

        prs = Presentation()
        prs.slide_width = SLIDE_W
        prs.slide_height = SLIDE_H
        blank = prs.slide_layouts[6]

        # ------------------------------------------------------------------
        # SLIDE 1: TRANG BÌA
        # ------------------------------------------------------------------
        s1 = prs.slides.add_slide(blank)
        bg = s1.shapes.add_shape(MSO_SHAPE.RECTANGLE, Inches(0), Inches(0), SLIDE_W, SLIDE_H)
        bg.fill.solid()
        bg.fill.fore_color.rgb = NAVY
        bg.line.fill.background()

        stripe = s1.shapes.add_shape(MSO_SHAPE.RECTANGLE, Inches(0), Inches(0), Inches(0.28), SLIDE_H)
        stripe.fill.solid()
        stripe.fill.fore_color.rgb = TEAL
        stripe.line.fill.background()

        # Hình minh họa 4 khối PCAM trang trí bên phải bìa
        for idx, (letter, lbl, col) in enumerate([
            ("P", "Phân hoạch", BLUE),
            ("C", "Giao tiếp", TEAL),
            ("A", "Gom nhóm", AMBER),
            ("M", "Ánh xạ", PURPLE),
        ]):
            bx = 9.75
            by = 1.45 + idx * 1.18
            add_box(s1, bx, by, 0.92, 0.88, letter, fill=col, border=None, text_color=WHITE, font_size=24, bold=True)
            add_box(s1, bx + 1.02, by, 2.05, 0.88, lbl, fill=RGBColor(0x23, 0x45, 0x73), border=col, text_color=WHITE, font_size=14, bold=True, align=PP_ALIGN.LEFT)

        tb_top = s1.shapes.add_textbox(Inches(0.85), Inches(0.95), Inches(8.5), Inches(0.45))
        add_rich_paragraph(
            tb_top.text_frame,
            "ĐẠI HỌC BÁCH KHOA HÀ NỘI  •  HỌC PHẦN MI4364 — TÍNH TOÁN SONG SONG",
            font_size=12.0, color=RGBColor(0x90, 0xCD, 0xF4), bold=True, first_para=True, space_after=0,
        )

        tb_title = s1.shapes.add_textbox(Inches(0.85), Inches(1.75), Inches(8.6), Inches(2.2))
        tf_t = tb_title.text_frame
        tf_t.word_wrap = True
        add_rich_paragraph(
            tf_t,
            "Song song hóa Thuật toán\nNén & Giải mã Huffman\ntrên CPU đa nhân (OpenMP)",
            font_size=34.0, color=WHITE, bold=True, first_para=True, space_after=10.0, line_spacing=1.12,
        )

        tb_sub = s1.shapes.add_textbox(Inches(0.85), Inches(4.25), Inches(8.5), Inches(0.95))
        tf_sub = tb_sub.text_frame
        tf_sub.word_wrap = True
        add_rich_paragraph(
            tf_sub,
            "Phân tích 4 pha tuần tự, thiết kế song song chi tiết theo quy trình PCAM,\nkhắc phục cạm bẫy hiệu năng đa luồng và đánh giá thực nghiệm",
            font_size=15.0, color=RGBColor(0xCB, 0xD5, 0xE0), first_para=True, space_after=0, line_spacing=1.25,
        )

        div = s1.shapes.add_shape(MSO_SHAPE.RECTANGLE, Inches(0.85), Inches(5.45), Inches(8.2), Inches(0.03))
        div.fill.solid()
        div.fill.fore_color.rgb = TEAL
        div.line.fill.background()

        tb_meta = s1.shapes.add_textbox(Inches(0.85), Inches(5.72), Inches(8.5), Inches(1.1))
        tf_m = tb_meta.text_frame
        tf_m.word_wrap = True
        add_rich_paragraph(tf_m, "**Nhóm thực hiện:** Trưởng nhóm (Thành viên 1)  •  Thành viên 2  •  Thành viên 3", font_size=13.0, color=WHITE, first_para=True, space_after=6.0)
        add_rich_paragraph(tf_m, "**Nền tảng thực nghiệm:** C++17 + OpenMP trên Intel Core i5-11400H (6 nhân vật lý / 12 luồng)", font_size=11.5, color=RGBColor(0xA0, 0xAE, 0xC0), space_after=0)

        # ------------------------------------------------------------------
        # SLIDE 2: BÀI TOÁN & 4 PHA TUẦN TỰ CỦA HUFFMAN
        # ------------------------------------------------------------------
        s2 = prs.slides.add_slide(blank)
        add_header_footer(s2, "1. Đặt vấn đề & Thuật toán gốc", "Thuật toán Huffman tuần tự gồm 4 pha xử lý nối tiếp", 2)

        add_section_label(s2, 0.5, 1.08, 12.3, "Chuỗi xử lý tuần tự từ tệp đầu vào (N byte) đến tệp nén và khôi phục lại dữ liệu gốc:")

        # Sơ đồ 4 pha tuần tự lớn ở giữa trên
        phases = [
            ("PHA 1", "Đếm tần suất", "Đọc toàn bộ N byte\nđếm số lần xuất hiện\ncủa 256 giá trị byte", "Độ phức tạp: O(N)", BLUE, SKY_BG),
            ("PHA 2", "Dựng cây & Sinh mã", "Trộn dần 2 nút nhẹ nhất\nthành cây nhị phân\nvà gán chuỗi bit mã", "Độ phức tạp: O(|Σ| log |Σ|)", AMBER, AMBER_BG),
            ("PHA 3", "Nén & Ghép bit", "Thay từng byte bằng\nchuỗi bit tương ứng\nvà ghép khít vào tệp", "Độ phức tạp: O(N)", TEAL, TEAL_BG),
            ("PHA 4", "Giải mã luồng bit", "Đọc lần lượt từng bit\ntừ đầu đến cuối tệp\nđể khôi phục N byte", "Độ phức tạp: O(N)", PURPLE, PURPLE_BG),
        ]
        px = 0.50
        for i, (tag, title_p, desc_p, comp, col, bg_c) in enumerate(phases):
            add_box(s2, px, 1.55, 2.75, 2.45, "", fill=bg_c, border=col, border_pt=1.5)
            add_badge(s2, px + 0.16, 1.70, 0.95, 0.32, tag, fill=col, font_size=10.5)
            tb_p = s2.shapes.add_textbox(Inches(px + 0.16), Inches(2.08), Inches(2.43), Inches(1.42))
            tf_p = tb_p.text_frame
            tf_p.word_wrap = True
            tf_p.margin_left = tf_p.margin_right = tf_p.margin_top = tf_p.margin_bottom = 0
            add_rich_paragraph(tf_p, title_p, font_size=13.5, color=col, bold=True, first_para=True, space_after=5.0)
            add_rich_paragraph(tf_p, desc_p, font_size=11.0, color=DARK, space_after=0, line_spacing=1.18)
            add_box(s2, px + 0.16, 3.55, 2.43, 0.34, comp, fill=WHITE, border=col, text_color=col, font_size=10.0, bold=True)
            if i < 3:
                add_arrow_right(s2, px + 2.83, 2.58, 0.30, 0.36, color=SLATE)
            px += 3.19

        # 3 thẻ giải thích nguyên lý và động lực song song hóa ở dưới
        add_card(
            s2, 0.50, 4.30, 3.92, 2.55,
            "Nguyên lý nén không mất mát",
            [
                "Ký tự xuất hiện **nhiều lần** nhận mã bit **ngắn** (ví dụ 1–3 bit).",
                "Ký tự xuất hiện **hiếm** nhận mã bit **dài** (có thể tới 15–20 bit).",
                "Mã **tiền tố (prefix-free)**: không mã nào là phần đầu của mã khác nên giải mã luôn duy nhất.",
            ],
            accent_color=NAVY, bg_color=CARD_BG, body_size=11.2,
        )
        add_card(
            s2, 4.70, 4.30, 3.92, 2.55,
            "Điểm nghẽn của bản tuần tự",
            [
                "Khi tệp dữ liệu đạt hàng trăm MiB, chỉ dùng 1 nhân CPU gây lãng phí phần cứng đa nhân.",
                "Pha 3 ghép chuỗi bit độ dài thay đổi liên tục nên khó chia trực tiếp theo từng byte.",
                "Pha 4 giải mã phụ thuộc **tuần tự theo từng bit** từ đầu tệp đến cuối tệp.",
            ],
            accent_color=CRIMSON, bg_color=RED_BG, body_size=11.2,
        )
        add_card(
            s2, 8.90, 4.30, 3.93, 2.55,
            "Mục tiêu của bài toán nhóm",
            [
                "Phân tích đúng **pha nào nên song song hóa** và **pha nào nên giữ tuần tự**.",
                "Áp dụng bài bản quy trình **PCAM** trên kiến trúc bộ nhớ chia sẻ (OpenMP).",
                "Đạt tốc độ cao, toàn vẹn nhị phân **100%** và giải thích rõ bằng thực nghiệm.",
            ],
            accent_color=TEAL, bg_color=TEAL_BG, body_size=11.2,
        )

        # ------------------------------------------------------------------
        # SLIDE 3: CHỌN PHA NÀO ĐỂ SONG SONG HÓA?
        # ------------------------------------------------------------------
        s3 = prs.slides.add_slide(blank)
        add_header_footer(s3, "1. Đặt vấn đề & Chọn pha", "Phân tích quyết định: Chọn pha nào trong 4 pha để song song hóa?", 3)

        # Bảng quyết định trực quan 4 dòng dạng thẻ ngang
        decisions = [
            (
                "PHA 1: Đếm tần suất",
                "SONG SONG HÓA",
                TEAL,
                TEAL_BG,
                "Chiếm toàn bộ lượt đọc N byte (O(N)). Dữ liệu hoàn toàn độc lập giữa các đoạn; mỗi luồng đếm bảng 256 phần tử riêng rồi cộng gộp cuối cùng.",
                "Cần tránh False Sharing giữa các luồng.",
            ),
            (
                "PHA 2: Dựng cây mã",
                "GIỮ TUẦN TỰ",
                CRIMSON,
                RED_BG,
                "Bảng mã byte chỉ có tối đa |Σ| = 256 ký hiệu → bản tuần tự chạy chỉ ~2,3 µs. Song song hóa tốn chi phí đồng bộ luồng gấp hàng trăm lần.",
                "Chứng minh định lượng tại Thực nghiệm 1.",
            ),
            (
                "PHA 3: Nén & Ghép bit",
                "SONG SONG HÓA",
                TEAL,
                TEAL_BG,
                "Tác vụ nặng nhất (O(N)). Tách dữ liệu thành các khối độc lập để các luồng nén song song, sau đó tính vị trí ghép bằng Exclusive Prefix Sum.",
                "Chú ý nút thắt cấp phát bộ nhớ & ghép khối.",
            ),
            (
                "PHA 4: Giải mã luồng bit",
                "SONG SONG HÓA",
                TEAL,
                TEAL_BG,
                "Nhờ lưu bảng chỉ mục vị trí bắt đầu từng khối ngay trong tiêu đề tệp .phuff, mọi luồng nhảy thẳng vào khối riêng để giải mã đồng thời.",
                "Hiệu quả mở rộng cao nhất (đạt 7,86×).",
            ),
        ]
        ry = 1.15
        for pname, verdict, col, bg_c, reason, note in decisions:
            add_box(s3, 0.50, ry, 12.33, 1.15, "", fill=bg_c, border=col, border_pt=1.2)
            add_box(s3, 0.66, ry + 0.16, 2.55, 0.82, pname, fill=WHITE, border=col, text_color=NAVY, font_size=12.0, bold=True)
            add_badge(s3, 3.36, ry + 0.34, 1.85, 0.44, verdict, fill=col, font_size=10.8)
            tb_r = s3.shapes.add_textbox(Inches(5.38), Inches(ry + 0.12), Inches(7.28), Inches(0.92))
            tf_r = tb_r.text_frame
            tf_r.word_wrap = True
            tf_r.margin_left = tf_r.margin_right = tf_r.margin_top = tf_r.margin_bottom = 0
            add_rich_paragraph(tf_r, reason, font_size=11.3, color=DARK, first_para=True, space_after=3.0, line_spacing=1.15)
            add_rich_paragraph(tf_r, f"**Lưu ý kỹ thuật:** {note}", font_size=10.5, color=col, space_after=0)
            ry += 1.27

        add_box(
            s3, 0.50, 6.28, 12.33, 0.65,
            "**Nguyên tắc cốt lõi:** Không song song hóa mù quáng cả 4 pha — tập trung song song hóa **3 pha O(N)** và giữ **Pha 2 tuần tự** vì độ hạt quá nhỏ.",
            fill=NAVY, border=None, text_color=WHITE, font_size=12.2, align=PP_ALIGN.CENTER,
        )

        # ------------------------------------------------------------------
        # SLIDE 4: TỔNG QUAN QUY TRÌNH PCAM (IAN FOSTER)
        # ------------------------------------------------------------------
        s4 = prs.slides.add_slide(blank)
        add_header_footer(s4, "2. Thiết kế song song theo PCAM", "Áp dụng quy trình PCAM (Ian Foster) cho bài toán Huffman", 4)

        add_section_label(s4, 0.5, 1.08, 12.3, "Bốn giai đoạn thiết kế song song từ trừu tượng (bài toán) đến thực thi (phần cứng CPU đa nhân):")

        pcam_steps = [
            ("P", "Partitioning", "Phân hoạch", "Chia tệp N byte thành\ncác khối dữ liệu độc lập\ncho Pha 1, Pha 3 và Pha 4.", BLUE, SKY_BG),
            ("C", "Communication", "Giao tiếp", "Cộng gộp bảng tần suất\n256 byte; dùng Prefix Sum\nvà bảng chỉ mục .phuff.", TEAL, TEAL_BG),
            ("A", "Agglomeration", "Gom nhóm", "Gộp dữ liệu thành khối\n256 KiB vừa Cache L2,\ngiảm chi phí điều phối.", AMBER, AMBER_BG),
            ("M", "Mapping", "Ánh xạ", "Gán khối lên 6–12 luồng\nOpenMP với lịch động và\nđệm 64 byte chống xung đột.", PURPLE, PURPLE_BG),
        ]
        cx = 0.50
        for idx, (ltr, en, vi, desc, col, bg_c) in enumerate(pcam_steps):
            add_box(s4, cx, 1.55, 2.76, 3.00, "", fill=bg_c, border=col, border_pt=1.6)
            add_box(s4, cx + 0.93, 1.72, 0.90, 0.72, ltr, fill=col, border=None, text_color=WHITE, font_size=24, bold=True)
            tb_c = s4.shapes.add_textbox(Inches(cx + 0.16), Inches(2.54), Inches(2.44), Inches(1.88))
            tf_c = tb_c.text_frame
            tf_c.word_wrap = True
            tf_c.margin_left = tf_c.margin_right = tf_c.margin_top = tf_c.margin_bottom = 0
            add_rich_paragraph(tf_c, f"{vi}\n({en})", font_size=13.0, color=col, bold=True, align=PP_ALIGN.CENTER, first_para=True, space_after=6.0)
            add_rich_paragraph(tf_c, desc, font_size=11.0, color=DARK, align=PP_ALIGN.CENTER, space_after=0, line_spacing=1.18)
            if idx < 3:
                add_arrow_right(s4, cx + 2.84, 2.84, 0.28, 0.36, color=NAVY)
            cx += 3.19

        # Hai phương án triển khai song song cụ thể từ khung PCAM
        add_card(
            s4, 0.50, 4.80, 6.02, 2.08,
            "Hướng 1A — Chia khối + 1 Cây chung (Case 3 — 2 lượt đọc)",
            [
                "**Lượt 1:** Các luồng đọc song song toàn tệp để đếm 1 bảng tần suất chung và dựng 1 cây Huffman duy nhất.",
                "**Lượt 2:** Chia tệp thành các khối 256 KiB để nén và giải mã song song bằng chung 1 bảng mã.",
                "**Ưu điểm:** Không cần lặp lại bảng mã trong từng khối; phù hợp dữ liệu đồng nhất.",
            ],
            accent_color=BLUE, bg_color=CARD_BG, body_size=11.0,
        )
        add_card(
            s4, 6.80, 4.80, 6.03, 2.08,
            "Hướng 1B — Chia khối độc lập (Case 4 — 1 lượt đọc)",
            [
                "**Trọn gói 1 lượt:** Mỗi khối 256 KiB tự đếm tần suất, tự dựng cây riêng (2,3 µs) và tự nén ngay trong Cache L2.",
                "**Tách biệt hoàn toàn:** Không có rào cản đồng bộ giữa Pha 1 và Pha 3; mỗi khối tự thích nghi phân bố dữ liệu.",
                "**Ưu điểm:** Nén tốt hơn vượt trội trên dữ liệu hỗn hợp đa định dạng.",
            ],
            accent_color=TEAL, bg_color=TEAL_BG, body_size=11.0,
        )

        # ------------------------------------------------------------------
        # SLIDE 5: BƯỚC 1 (P) — PHÂN HOẠCH (PARTITIONING)
        # ------------------------------------------------------------------
        s5 = prs.slides.add_slide(blank)
        add_header_footer(s5, "2. Thiết kế PCAM — Bước P", "Phân hoạch (Partitioning): Tách miền dữ liệu cho 2 hướng thiết kế", 5)

        # Thanh dữ liệu gốc ở trên cùng
        add_box(s5, 0.50, 1.10, 12.33, 0.62, "**Tệp dữ liệu đầu vào (N byte — ví dụ 128 MiB)**  →  Chia thành B = 512 khối bằng nhau (mỗi khối 256 KiB)", fill=NAVY, border=None, text_color=WHITE, font_size=12.5)
        add_arrow_down(s5, 3.25, 1.78, 0.42, 0.34, color=BLUE)
        add_arrow_down(s5, 9.65, 1.78, 0.42, 0.34, color=TEAL)

        # Nửa trái: Hướng 1A (Case 3)
        add_box(s5, 0.50, 2.18, 5.95, 4.68, "", fill=SKY_BG, border=BLUE, border_pt=1.5)
        add_badge(s5, 0.70, 2.32, 5.55, 0.38, "Hướng 1A: Chia khối + 1 Cây chung (Case 3 — 2 lượt)", fill=BLUE, font_size=11.5)

        # Hàng 1: 3 khối Pha 1
        for i in range(3):
            add_box(s5, 0.72 + i * 1.90, 2.86, 1.72, 0.62, f"Khối {i}\nĐếm tần suất", fill=WHITE, border=BLUE, text_color=DARK, font_size=10.2, bold=True)
        add_arrow_down(s5, 3.28, 3.54, 0.36, 0.28, color=AMBER)
        # Hàng 2: Nút gộp & Dựng 1 cây chung
        add_box(s5, 1.15, 3.88, 4.65, 0.62, "Cộng gộp 256 số đếm  →  **Dựng 1 Cây chung (Tuần tự)**", fill=AMBER_BG, border=AMBER, text_color=AMBER, font_size=11.0, bold=True)
        add_arrow_down(s5, 3.28, 4.56, 0.36, 0.28, color=BLUE)
        # Hàng 3: 3 khối Pha 3
        for i in range(3):
            add_box(s5, 0.72 + i * 1.90, 4.90, 1.72, 0.62, f"Khối {i}\nNén (Cây chung)", fill=WHITE, border=BLUE, text_color=DARK, font_size=10.2, bold=True)
        add_box(s5, 0.72, 5.72, 5.52, 0.96, "• Phải quét dữ liệu **2 lượt** (Pha 1 rồi mới đến Pha 3).\n• Có **điểm đồng bộ (barrier)** ở giữa để chờ dựng xong cây chung.\n• Đạt tỷ lệ nén rất tốt nếu toàn tệp cùng một loại dữ liệu.", fill=WHITE, border=BORDER, text_color=DARK, font_size=10.4, align=PP_ALIGN.LEFT)

        # Nửa phải: Hướng 1B (Case 4)
        add_box(s5, 6.88, 2.18, 5.95, 4.68, "", fill=TEAL_BG, border=TEAL, border_pt=1.5)
        add_badge(s5, 7.08, 2.32, 5.55, 0.38, "Hướng 1B: Chia khối độc lập (Case 4 — 1 lượt)", fill=TEAL, font_size=11.5)

        for i in range(3):
            bx = 7.10 + i * 1.90
            add_box(s5, bx, 2.86, 1.72, 2.66, "", fill=WHITE, border=TEAL, border_pt=1.2)
            add_badge(s5, bx + 0.14, 2.98, 1.44, 0.30, f"Khối {i} (256 KiB)", fill=TEAL, font_size=9.8)
            add_box(s5, bx + 0.12, 3.40, 1.48, 0.52, "1. Đếm tần suất", fill=SKY_BG, border=BLUE, text_color=NAVY, font_size=9.5, bold=True)
            add_box(s5, bx + 0.12, 4.02, 1.48, 0.52, "2. Cây riêng", fill=AMBER_BG, border=AMBER, text_color=AMBER, font_size=9.5, bold=True)
            add_box(s5, bx + 0.12, 4.64, 1.48, 0.72, "3. Nén bit\n(tại chỗ)", fill=TEAL_BG, border=TEAL, text_color=TEAL, font_size=9.5, bold=True)

        add_box(s5, 7.10, 5.72, 5.52, 0.96, "• Chỉ đọc dữ liệu **1 lượt duy nhất** — dữ liệu giữ ấm trong Cache L2.\n• **Không có barrier** giữa Pha 1 và Pha 3; các khối hoàn toàn độc lập.\n• Thích nghi cực tốt khi tệp chứa nhiều vùng dữ liệu khác nhau.", fill=WHITE, border=BORDER, text_color=DARK, font_size=10.4, align=PP_ALIGN.LEFT)

        # ------------------------------------------------------------------
        # SLIDE 6: BƯỚC 2 (C) — GIAO TIẾP, PREFIX SUM & KHUNG .PHUFF
        # ------------------------------------------------------------------
        s6 = prs.slides.add_slide(blank)
        add_header_footer(s6, "2. Thiết kế PCAM — Bước C", "Giao tiếp (Communication): Loại bỏ phụ thuộc bit bằng Prefix Sum & khung .phuff", 6)

        # Phần trên: Bài toán ghép bit & Exclusive Prefix Sum
        add_section_label(s6, 0.50, 1.06, 12.3, "1. Giải quyết bài toán ghép các khối nén có độ dài khác nhau (Exclusive Prefix Sum):")

        # 3 khối nén kích thước khác nhau
        add_box(s6, 0.50, 1.45, 2.30, 0.80, "**Khối nén 0**\nKích thước: 140 KB", fill=SKY_BG, border=BLUE, text_color=NAVY, font_size=11.0)
        add_box(s6, 2.95, 1.45, 2.90, 0.80, "**Khối nén 1**\nKích thước: 195 KB", fill=TEAL_BG, border=TEAL, text_color=NAVY, font_size=11.0)
        add_box(s6, 6.00, 1.45, 1.95, 0.80, "**Khối nén 2**\nKích thước: 110 KB", fill=PURPLE_BG, border=PURPLE, text_color=NAVY, font_size=11.0)

        add_arrow_right(s6, 8.08, 1.68, 0.42, 0.34, color=AMBER)

        add_box(
            s6, 8.62, 1.40, 4.21, 0.90,
            "**Tổng tiền tố độc quyền (Prefix Sum)**\nVị trí ghi:  Khối 0 → **0**  |  Khối 1 → **140**  |  Khối 2 → **335**",
            fill=AMBER_BG, border=AMBER, text_color=DARK, font_size=10.8,
        )

        # Phần giữa: Cấu trúc tệp nhị phân .phuff (Visual block diagram)
        add_section_label(s6, 0.50, 2.50, 12.3, "2. Cấu trúc tệp nén .phuff cho phép giải mã song song không cần giao tiếp:")

        # Thanh cấu trúc tệp .phuff
        add_box(s6, 0.50, 2.92, 2.15, 1.20, "**Header tệp (28 B)**\nChữ ký PHUF\nKích thước gốc\nCRC32 toàn tệp", fill=NAVY, border=None, text_color=WHITE, font_size=10.2)
        add_box(s6, 2.72, 2.92, 2.65, 1.20, "**Bảng chỉ mục khối**\n(5 byte / mỗi khối)\nLưu vị trí & cờ RAW/RLE\ncủa B khối nén", fill=AMBER, border=None, text_color=WHITE, font_size=10.2)
        add_box(s6, 5.44, 2.92, 2.35, 1.20, "**Dữ liệu Khối 0**\n(Vị trí bắt đầu: 0)\n[Bảng mã*] + Luồng bit", fill=SKY_BG, border=BLUE, text_color=NAVY, font_size=10.2, border_pt=1.5)
        add_box(s6, 7.86, 2.92, 2.55, 1.20, "**Dữ liệu Khối 1**\n(Vị trí bắt đầu: 140 KB)\n[Bảng mã*] + Luồng bit", fill=TEAL_BG, border=TEAL, text_color=NAVY, font_size=10.2, border_pt=1.5)
        add_box(s6, 10.48, 2.92, 2.35, 1.20, "**Dữ liệu Khối 2**\n(Vị trí bắt đầu: 335 KB)\n[Bảng mã*] + Luồng bit", fill=PURPLE_BG, border=PURPLE, text_color=NAVY, font_size=10.2, border_pt=1.5)

        # Mũi tên từ Bảng chỉ mục xuống 3 luồng giải mã song song
        add_arrow_down(s6, 6.45, 4.18, 0.34, 0.34, color=BLUE)
        add_arrow_down(s6, 8.95, 4.18, 0.34, 0.34, color=TEAL)
        add_arrow_down(s6, 11.48, 4.18, 0.34, 0.34, color=PURPLE)

        add_box(s6, 5.44, 4.58, 2.35, 0.72, "**Luồng giải mã 0**\nĐọc thẳng từ vị trí 0", fill=WHITE, border=BLUE, text_color=BLUE, font_size=10.5, bold=True)
        add_box(s6, 7.86, 4.58, 2.55, 0.72, "**Luồng giải mã 1**\nNhảy thẳng tới 140 KB", fill=WHITE, border=TEAL, text_color=TEAL, font_size=10.5, bold=True)
        add_box(s6, 10.48, 4.58, 2.35, 0.72, "**Luồng giải mã 2**\nNhảy thẳng tới 335 KB", fill=WHITE, border=PURPLE, text_color=PURPLE, font_size=10.5, bold=True)

        # Tóm tắt giao tiếp ở dưới trái và dưới phải
        add_card(
            s6, 0.50, 4.58, 4.75, 2.30,
            "Tổng kết chi phí giao tiếp",
            [
                "**Pha 1:** Chỉ cộng gộp **256** số nguyên mỗi luồng ở cuối pha — gần như bằng 0.",
                "**Pha 3:** Chỉ đồng bộ 1 lần để tính Prefix Sum vị trí ghi các khối.",
                "**Pha 4:** **Giao tiếp bằng 0** — mỗi luồng tự tra bảng chỉ mục và ghi vào vùng nhớ đích riêng.",
            ],
            accent_color=NAVY, bg_color=CARD_BG, body_size=10.8,
        )
        add_card(
            s6, 5.44, 5.48, 7.39, 1.40,
            "Xử lý ca biên an toàn ngay trong khung .phuff",
            [
                "**Cờ RAW:** Nếu dữ liệu khối ngẫu nhiên không nén được, lưu nguyên gốc để không bao giờ phình dung lượng.",
                "**Cờ RLE:** Nếu cả khối chỉ chứa 1 ký tự duy nhất, lưu đúng 1 byte thay vì nén bit.",
            ],
            accent_color=TEAL, bg_color=TEAL_BG, body_size=10.8,
        )

        # ------------------------------------------------------------------
        # SLIDE 7: BƯỚC 3 (A) — GOM NHÓM (AGGLOMERATION)
        # ------------------------------------------------------------------
        s7 = prs.slides.add_slide(blank)
        add_header_footer(s7, "2. Thiết kế PCAM — Bước A", "Gom nhóm (Agglomeration): Chọn kích thước khối tối ưu 256 KiB", 7)

        add_section_label(s7, 0.50, 1.08, 12.3, "Đánh đổi giữa độ hạt tác vụ (Granularity), bộ nhớ đệm L2 và phụ phí bảng chỉ mục:")

        # 3 cột trực quan so sánh 3 kích thước khối
        add_box(s7, 0.50, 1.55, 3.85, 3.55, "", fill=RED_BG, border=CRIMSON, border_pt=1.4)
        add_badge(s7, 0.75, 1.72, 3.35, 0.40, "Khối quá nhỏ (4 – 16 KiB)", fill=CRIMSON, font_size=11.5)
        # Vẽ nhiều ô nhỏ li ti minh họa
        for r in range(2):
            for c in range(6):
                add_box(s7, 0.74 + c * 0.57, 2.28 + r * 0.34, 0.48, 0.26, "", fill=WHITE, border=CRIMSON, rounded=False, border_pt=0.8)
        tb_a1 = s7.shapes.add_textbox(Inches(0.72), Inches(3.05), Inches(3.40), Inches(1.90))
        tf_a1 = tb_a1.text_frame
        tf_a1.word_wrap = True
        add_rich_paragraph(tf_a1, "• Quá nhiều khối (8.192 – 32.768 khối trên 128 MiB).", font_size=10.8, color=DARK, first_para=True, space_after=4.0)
        add_rich_paragraph(tf_a1, "• Chi phí tạo tác vụ OpenMP và lưu bảng mã lặp lại lớn.", font_size=10.8, color=DARK, space_after=4.0)
        add_rich_paragraph(tf_a1, "• Thống kê tần suất mỗi khối ít mẫu → **tỷ lệ nén kém**.", font_size=10.8, color=CRIMSON, space_after=0)

        # Cột giữa: 256 KiB (Chọn)
        add_box(s7, 4.74, 1.45, 3.85, 3.75, "", fill=TEAL_BG, border=TEAL, border_pt=2.2)
        add_badge(s7, 4.99, 1.62, 3.35, 0.42, "ĐIỂM VÀNG: 256 KiB (Lựa chọn)", fill=TEAL, font_size=11.5)
        for c in range(3):
            add_box(s7, 4.98 + c * 1.15, 2.22, 1.05, 0.68, f"256 KiB\n(L2 Cache)", fill=WHITE, border=TEAL, text_color=TEAL, font_size=9.5, bold=True)
        tb_a2 = s7.shapes.add_textbox(Inches(4.96), Inches(3.05), Inches(3.40), Inches(2.05))
        tf_a2 = tb_a2.text_frame
        tf_a2.word_wrap = True
        add_rich_paragraph(tf_a2, "• **Vừa khít bộ nhớ đệm L2** (512 KiB/nhân) → đọc & nén ngay trong cache.", font_size=10.8, color=DARK, first_para=True, space_after=4.5)
        add_rich_paragraph(tf_a2, "• **512 khối** cho tệp 128 MiB → chia rất đều cho 12 luồng CPU.", font_size=10.8, color=DARK, space_after=4.5)
        add_rich_paragraph(tf_a2, "• Phụ phí chỉ mục chỉ **0,0023%** (3 KB trên 128 MiB).", font_size=10.8, color=TEAL, bold=True, space_after=0)

        # Cột phải: Quá lớn
        add_box(s7, 8.98, 1.55, 3.85, 3.55, "", fill=AMBER_BG, border=AMBER, border_pt=1.4)
        add_badge(s7, 9.23, 1.72, 3.35, 0.40, "Khối quá lớn (16 – 32 MiB)", fill=AMBER, font_size=11.5)
        add_box(s7, 9.23, 2.24, 3.35, 0.68, "Khối khổng lồ (vượt L2/L3 Cache)", fill=WHITE, border=AMBER, text_color=AMBER, font_size=10.0, bold=True)
        tb_a3 = s7.shapes.add_textbox(Inches(9.20), Inches(3.05), Inches(3.40), Inches(1.90))
        tf_a3 = tb_a3.text_frame
        tf_a3.word_wrap = True
        add_rich_paragraph(tf_a3, "• Chỉ có **4 – 8 khối** trên 128 MiB → nhiều lõi CPU bị bỏ không.", font_size=10.8, color=DARK, first_para=True, space_after=4.0)
        add_rich_paragraph(tf_a3, "• Vượt dung lượng Cache L2 → phải đọc ghi RAM chậm liên tục.", font_size=10.8, color=DARK, space_after=4.0)
        add_rich_paragraph(tf_a3, "• Mất cân bằng tải nghiêm trọng ở khối cuối cùng.", font_size=10.8, color=AMBER, space_after=0)

        # Bảng số liệu phụ phí khung .phuff gọn ở đáy
        add_table(
            s7, 0.50, 5.38, 12.33, 1.48,
            headers=["Kích thước khối", "Số khối (tệp 128 MiB)", "Phụ phí bảng chỉ mục", "Khớp Cache L2 (512 KiB)", "Đánh giá gom nhóm"],
            rows=[
                ["64 KiB", "2.048 khối", "10,2 KB (0,0080%)", "Có", "Hơi nhiều tác vụ và bảng mã khối"],
                ["256 KiB (Chọn)", "512 khối", "3,0 KB (0,0023%)", "Tối ưu (cả đầu vào & đầu ra)", "Cân bằng tốt nhất giữa tốc độ & tỷ lệ nén"],
                ["4 MiB", "32 khối", "0,19 KB (0,0001%)", "Không (tràn Cache L2)", "Ít khối, dễ lệch tải trên CPU nhiều nhân"],
            ],
            col_widths=[2.1, 2.1, 2.4, 2.6, 3.13],
            font_size=10.5,
            alignments=[PP_ALIGN.CENTER, PP_ALIGN.CENTER, PP_ALIGN.CENTER, PP_ALIGN.CENTER, PP_ALIGN.LEFT],
            highlight_rows=[1],
        )

        # ------------------------------------------------------------------
        # SLIDE 8: BƯỚC 4 (M) — ÁNH XẠ & 3 CẠM BẪY HIỆU NĂNG (VISUAL)
        # ------------------------------------------------------------------
        s8 = prs.slides.add_slide(blank)
        add_header_footer(s8, "2. Thiết kế PCAM — Bước M", "Ánh xạ (Mapping) & Xử lý trực quan 3 cạm bẫy hiệu năng OpenMP", 8)

        # 3 cột trực quan cho 3 cạm bẫy (không trích code!)
        # Cột 1: False Sharing
        add_box(s8, 0.50, 1.12, 3.92, 5.76, "", fill=CARD_BG, border=BLUE, border_pt=1.4)
        add_badge(s8, 0.68, 1.26, 3.56, 0.38, "1. Tránh False Sharing (Pha 1)", fill=BLUE, font_size=11.2)
        add_section_label(s8, 0.68, 1.74, 3.56, "Vấn đề: Chung dòng Cache 64 byte", color=CRIMSON, size=10.5)
        add_box(s8, 0.68, 2.06, 3.56, 0.72, "", fill=RED_BG, border=CRIMSON, border_pt=1.2)
        add_box(s8, 0.80, 2.18, 1.56, 0.48, "Lõi 0 → Hist[0]", fill=WHITE, border=CRIMSON, text_color=CRIMSON, font_size=9.5, bold=True)
        add_box(s8, 2.52, 2.18, 1.60, 0.48, "Lõi 1 → Hist[1]", fill=WHITE, border=CRIMSON, text_color=CRIMSON, font_size=9.5, bold=True)
        add_box(s8, 0.68, 2.86, 3.56, 0.46, "Hai lõi liên tục làm mất hiệu lực Cache của nhau!", fill=RED_BG, border=None, text_color=CRIMSON, font_size=9.5, bold=True)

        add_arrow_down(s8, 2.28, 3.40, 0.34, 0.30, color=TEAL)
        add_section_label(s8, 0.68, 3.74, 3.56, "Giải pháp: Căn lề đệm 64 byte", color=TEAL, size=10.5)
        add_box(s8, 0.68, 4.08, 1.68, 0.66, "Cache Line A\nLõi 0 → Hist[0]", fill=TEAL_BG, border=TEAL, text_color=TEAL, font_size=9.5, bold=True)
        add_box(s8, 2.56, 4.08, 1.68, 0.66, "Cache Line B\nLõi 1 → Hist[1]", fill=TEAL_BG, border=TEAL, text_color=TEAL, font_size=9.5, bold=True)
        add_box(s8, 0.68, 4.92, 3.56, 1.78, "• Mỗi luồng sở hữu vùng nhớ tách biệt trọn vẹn trên từng dòng Cache 64 byte.\n• Loại bỏ hoàn toàn xung đột ghi ngầm giữa các lõi CPU khi đếm tần suất.\n• Chỉ cộng gộp 1 lần duy nhất ở cuối pha.", fill=WHITE, border=BORDER, text_color=DARK, font_size=10.2, align=PP_ALIGN.LEFT)

        # Cột 2: Load Imbalance
        add_box(s8, 4.70, 1.12, 3.92, 5.76, "", fill=CARD_BG, border=TEAL, border_pt=1.4)
        add_badge(s8, 4.88, 1.26, 3.56, 0.38, "2. Cân bằng tải (Pha 3 & Pha 4)", fill=TEAL, font_size=11.2)
        add_section_label(s8, 4.88, 1.74, 3.56, "Vấn đề: Chia tĩnh (Static) bị lệch tải", color=CRIMSON, size=10.5)
        # Vẽ 3 thanh tiến trình lệch nhau
        add_box(s8, 4.88, 2.08, 1.55, 0.30, "Lõi 0 (khối dễ)", fill=BLUE, border=None, text_color=WHITE, font_size=8.8, bold=True)
        add_box(s8, 6.46, 2.08, 1.98, 0.30, "Ngồi chờ (nhàn rỗi)", fill=RED_BG, border=CRIMSON, text_color=CRIMSON, font_size=8.8)
        add_box(s8, 4.88, 2.44, 3.56, 0.30, "Lõi 1 (khối nén phức tạp — chạy lâu nhất)", fill=CRIMSON, border=None, text_color=WHITE, font_size=8.8, bold=True)
        add_box(s8, 4.88, 2.80, 2.15, 0.30, "Lõi 2 (khối vừa)", fill=BLUE, border=None, text_color=WHITE, font_size=8.8, bold=True)
        add_box(s8, 7.06, 2.80, 1.38, 0.30, "Ngồi chờ", fill=RED_BG, border=CRIMSON, text_color=CRIMSON, font_size=8.8)

        add_arrow_down(s8, 6.48, 3.24, 0.34, 0.30, color=TEAL)
        add_section_label(s8, 4.88, 3.60, 3.56, "Giải pháp: Lập lịch động (Dynamic)", color=TEAL, size=10.5)
        add_box(s8, 4.88, 3.94, 3.56, 0.32, "Lõi 0:  [K0]  [K3]  [K5]  [K7]  (đều tải)", fill=TEAL_BG, border=TEAL, text_color=TEAL, font_size=9.2, bold=True)
        add_box(s8, 4.88, 4.32, 3.56, 0.32, "Lõi 1:  [Khối 1 nặng]   [K6]   (đều tải)", fill=TEAL_BG, border=TEAL, text_color=TEAL, font_size=9.2, bold=True)
        add_box(s8, 4.88, 4.92, 3.56, 1.78, "• Các khối 256 KiB có độ dài sau nén khác nhau rất lớn (từ vài KB đến 256 KB).\n• Dùng hàng đợi động: lõi nào xử lý xong tự lấy ngay khối tiếp theo.\n• Giảm tối đa thời gian chờ đuôi giữa các lõi.", fill=WHITE, border=BORDER, text_color=DARK, font_size=10.2, align=PP_ALIGN.LEFT)

        # Cột 3: Branch Misprediction
        add_box(s8, 8.90, 1.12, 3.93, 5.76, "", fill=CARD_BG, border=PURPLE, border_pt=1.4)
        add_badge(s8, 9.08, 1.26, 3.57, 0.38, "3. Giải mã không rẽ nhánh (Pha 4)", fill=PURPLE, font_size=11.2)
        add_section_label(s8, 9.08, 1.74, 3.57, "Vấn đề: Duyệt cây nhị phân từng bit", color=CRIMSON, size=10.5)
        add_box(s8, 9.08, 2.08, 3.57, 1.10, "Đọc bit 0 → rẽ trái  |  Đọc bit 1 → rẽ phải\nLặp hàng trăm triệu lần theo từng bit ngẫu nhiên\n→ **CPU đoán nhánh sai liên tục, xả pipeline!**", fill=RED_BG, border=CRIMSON, text_color=CRIMSON, font_size=9.6, bold=True)

        add_arrow_down(s8, 10.68, 3.28, 0.34, 0.30, color=PURPLE)
        add_section_label(s8, 9.08, 3.64, 3.57, "Giải pháp: Bảng tra cứu Canonical", color=PURPLE, size=10.5)
        add_box(s8, 9.08, 3.98, 1.55, 0.72, "Đọc nhanh\n10 bit cùng lúc", fill=PURPLE_BG, border=PURPLE, text_color=PURPLE, font_size=9.6, bold=True)
        add_arrow_right(s8, 10.70, 4.20, 0.30, 0.28, color=PURPLE)
        add_box(s8, 11.06, 3.98, 1.59, 0.72, "Tra thẳng bảng\n→ ra ngay ký tự", fill=TEAL_BG, border=TEAL, text_color=TEAL, font_size=9.6, bold=True)
        add_box(s8, 9.08, 4.92, 3.57, 1.78, "• Chuẩn hóa cây sang dạng **Canonical** (chỉ cần lưu độ dài mã 256 byte).\n• Tra trực tiếp nhiều bit bằng bảng tra cứu nằm gọn trong Cache L1.\n• Tăng tốc giải mã đơn luồng hơn **5 lần** trước khi nhân lên đa luồng.", fill=WHITE, border=BORDER, text_color=DARK, font_size=10.2, align=PP_ALIGN.LEFT)

        # ------------------------------------------------------------------
        # SLIDE 9: KIẾN TRÚC TỔNG THỂ — 5 PHIÊN BẢN TIẾN HÓA
        # ------------------------------------------------------------------
        s9 = prs.slides.add_slide(blank)
        add_header_footer(s9, "3. Kiến trúc hệ thống", "Lộ trình tiến hóa từ bản tuần tự gốc đến 2 kiến trúc song song hoàn chỉnh", 9)

        add_section_label(s9, 0.50, 1.08, 12.3, "Thiết kế 5 phiên bản kiểm chứng từng bước để tách bạch lợi ích của thuật toán và lợi ích của song song hóa:")

        cases_data = [
            ("Case 1", "Tuần tự cơ bản", "Dựng cây Min-Heap con trỏ,\ngiải mã duyệt từng bit", "Mốc tham chiếu gốc", SLATE, CARD_BG),
            ("Case 2A", "Thử song song Pha 2", "Dựng cây bằng OpenMP\ntrên bảng mã 256 byte", "Phản ví dụ độ hạt nhỏ", CRIMSON, RED_BG),
            ("Case 2B", "Tuần tự chuẩn hóa", "Dựng cây tuần tự tối ưu +\ngiải mã bảng tra cứu LUT", "Đường cơ sở công bằng T1*", AMBER, AMBER_BG),
            ("Case 3", "Song song Cây chung", "Hướng 1A: Chia khối 256 KiB\n+ 1 cây chung (2 lượt đọc)", "Tối ưu dữ liệu đồng nhất", BLUE, SKY_BG),
            ("Case 4", "Song song Khối độc lập", "Hướng 1B: Chia khối 256 KiB\n+ cây riêng (1 lượt đọc)", "Tối ưu toàn diện (Đề xuất)", TEAL, TEAL_BG),
        ]
        cx = 0.50
        for idx, (cid, ctitle, cdesc, crole, col, bg_c) in enumerate(cases_data):
            add_box(s9, cx, 1.56, 2.22, 3.25, "", fill=bg_c, border=col, border_pt=1.8 if idx >= 3 else 1.2)
            add_badge(s9, cx + 0.36, 1.72, 1.50, 0.36, cid, fill=col, font_size=11.5)
            tb_cs = s9.shapes.add_textbox(Inches(cx + 0.12), Inches(2.18), Inches(1.98), Inches(1.75))
            tf_cs = tb_cs.text_frame
            tf_cs.word_wrap = True
            tf_cs.margin_left = tf_cs.margin_right = tf_cs.margin_top = tf_cs.margin_bottom = 0
            add_rich_paragraph(tf_cs, ctitle, font_size=12.0, color=col, bold=True, align=PP_ALIGN.CENTER, first_para=True, space_after=6.0)
            add_rich_paragraph(tf_cs, cdesc, font_size=10.3, color=DARK, align=PP_ALIGN.CENTER, space_after=0, line_spacing=1.18)
            add_box(s9, cx + 0.12, 4.18, 1.98, 0.48, crole, fill=WHITE, border=col, text_color=col, font_size=9.5, bold=True)
            if idx < 4:
                add_arrow_right(s9, cx + 2.27, 2.95, 0.22, 0.30, color=NAVY)
            cx += 2.53

        add_card(
            s9, 0.50, 5.10, 12.33, 1.75,
            "Vì sao phải xây dựng đường cơ sở Case 2B trước khi đo tăng tốc (Speedup)?",
            [
                "Trong Tính toán song song, lấy bản song song so với bản tuần tự chậm (Case 1) sẽ tạo ra **tăng tốc giả (inflated speedup)**.",
                "Nhóm lấy **Case 2B (bản tuần tự đã tối ưu)** làm chuẩn T1 để mọi con số tăng tốc của **Case 3** và **Case 4** phản ánh trung thực hiệu quả của đa luồng OpenMP.",
                "Mọi phiên bản đều chạy qua **cùng bộ kiểm thử toàn vẹn 19 nhóm ca biên (CRC32)** để bảo đảm không sai lệch một bit nào.",
            ],
            accent_color=NAVY, bg_color=CARD_BG, body_size=11.3,
        )

        # ------------------------------------------------------------------
        # SLIDE 10: KẾT QUẢ 1 — VÌ SAO KHÔNG SONG SONG HÓA PHA 2? (EXP 1)
        # ------------------------------------------------------------------
        s10 = prs.slides.add_slide(blank)
        add_header_footer(s10, "4. Kết quả thực nghiệm", "Thực nghiệm 1: Kiểm chứng bài học độ hạt — Vì sao giữ Pha 2 tuần tự?", 10)

        add_picture_fit(s10, figs["exp1"], 0.48, 1.12, 7.55, 5.75)

        add_card(
            s10, 8.22, 1.12, 4.60, 1.92,
            "Kết quả tại bảng mã byte (|Σ| = 256)",
            [
                "Dựng cây tuần tự tối ưu: chỉ **2,30 µs**.",
                "Dựng cây song song OpenMP: **1.704,40 µs** (**chậm hơn 741 lần**).",
                "Nguyên nhân: chi phí đánh thức và đồng bộ nhóm luồng lớn gấp hàng trăm lần công việc dựng 256 nút.",
            ],
            accent_color=CRIMSON, bg_color=RED_BG, body_size=11.0,
        )
        add_card(
            s10, 8.22, 3.22, 4.60, 1.72,
            "Ngưỡng hòa vốn song song (Breakeven)",
            [
                "OpenMP chỉ bắt đầu thắng thuật toán Min-Heap khi bảng mã vượt quá **17.655 ký hiệu**.",
                "Chỉ vượt bản tuần tự tối ưu khi bảng mã lớn hơn **256.000 ký hiệu**.",
            ],
            accent_color=BLUE, bg_color=SKY_BG, body_size=11.0,
        )
        add_card(
            s10, 8.22, 5.12, 4.60, 1.74,
            "Ý nghĩa thiết kế theo PCAM",
            [
                "Khẳng định quyết định giữ **Pha 2 tuần tự** là hoàn toàn đúng đắn về mặt khoa học.",
                "Nhờ Pha 2 chỉ tốn 2,3 µs, mô hình **Case 4** dựng 512 cây riêng cho 512 khối cũng chỉ mất hơn **1 mili-giây**.",
            ],
            accent_color=TEAL, bg_color=TEAL_BG, body_size=11.0,
        )

        # ------------------------------------------------------------------
        # SLIDE 11: KẾT QUẢ 2 — STRONG SCALING & ĐỊNH LUẬT AMDAHL (EXP 3)
        # ------------------------------------------------------------------
        s11 = prs.slides.add_slide(blank)
        add_header_footer(s11, "4. Kết quả thực nghiệm", "Thực nghiệm 2: Khả năng mở rộng theo số luồng (Strong Scaling & Amdahl)", 11)

        add_picture_fit(s11, figs["exp3_a"], 0.48, 1.12, 7.55, 5.75)

        add_card(
            s11, 8.22, 1.12, 4.60, 2.05,
            "Giải mã song song mở rộng xuất sắc",
            [
                "Tăng tốc từ **275,9 MiB/s** (1 luồng) lên **2.169,5 MiB/s** (12 luồng) → đạt **7,86×**.",
                "Trên 6 nhân vật lý: đạt **4,89×** (hiệu suất song song **81,4%**).",
                "Lý do: mỗi luồng tra bảng chỉ mục, giải mã độc lập và ghi thẳng vào vùng nhớ riêng — **không khóa, không giao tiếp**.",
            ],
            accent_color=TEAL, bg_color=TEAL_BG, body_size=10.9,
        )
        add_card(
            s11, 8.22, 3.34, 4.60, 2.15,
            "Nén song song & Định luật Amdahl",
            [
                "Tốc độ nén bão hòa quanh **468,9 MiB/s** (tăng tốc **~1,9×**) từ mốc 4–6 luồng trở đi.",
                "**Hai phần tuần tự chặn trần:** (1) tranh chấp cấp phát bộ nhớ động cho 512 bộ đệm khối; (2) bước sao chép ghép 79,8 MiB vào bộ nhớ đầu ra cuối cùng.",
                "Minh họa thực tế cho **Định luật Amdahl** trên bài toán nặng băng thông bộ nhớ.",
            ],
            accent_color=AMBER, bg_color=AMBER_BG, body_size=10.9,
        )
        add_box(
            s11, 8.22, 5.66, 4.60, 1.20,
            "**Môi trường đo chuẩn:** Tệp D2 128 MiB, khối 256 KiB,\nCPU Intel Core i5-11400H (6 nhân / 12 luồng), g++ -O3 -fopenmp.",
            fill=NAVY, border=None, text_color=WHITE, font_size=10.5, align=PP_ALIGN.LEFT,
        )

        # ------------------------------------------------------------------
        # SLIDE 12: KẾT QUẢ 3 — CASE 3 VS CASE 4 (EXP 4)
        # ------------------------------------------------------------------
        s12 = prs.slides.add_slide(blank)
        add_header_footer(s12, "4. Kết quả thực nghiệm", "Thực nghiệm 3: So sánh Cây chung (Case 3) vs Khối độc lập (Case 4)", 12)

        add_picture_fit(s12, figs["exp4_d3"], 0.48, 1.12, 7.45, 5.75)

        add_section_label(s12, 8.12, 1.12, 4.70, "Đối chiếu định lượng ở kích thước khối 256 KiB:")

        add_table(
            s12, 8.12, 1.50, 4.70, 2.15,
            headers=["Tập dữ liệu (128 MiB)", "Case 3\n(Cây chung)", "Case 4\n(Khối độc lập)", "Chênh lệch"],
            rows=[
                ["D2 Đồng nhất\n(Tỷ lệ dung lượng)", "59,47%", "59,56%", "+0,10%"],
                ["D2 Đồng nhất\n(Tốc độ nén)", "429,5 MiB/s", "458,8 MiB/s", "+6,8% nhanh hơn"],
                ["D3 Hỗn hợp\n(Tỷ lệ dung lượng)", "76,94%", "62,55%", "-14,39% (tiết kiệm 18,4 MiB)"],
                ["D3 Hỗn hợp\n(Tốc độ nén)", "393,9 MiB/s", "483,0 MiB/s", "+22,6% nhanh hơn"],
            ],
            col_widths=[1.45, 1.00, 1.10, 1.15],
            font_size=9.5,
            alignments=[PP_ALIGN.LEFT, PP_ALIGN.CENTER, PP_ALIGN.CENTER, PP_ALIGN.CENTER],
            highlight_rows=[2, 3],
        )

        add_card(
            s12, 8.12, 3.85, 4.70, 3.00,
            "Nhận xét & Lựa chọn kiến trúc đề xuất",
            [
                "**Trên dữ liệu đồng nhất (D2):** Hai hướng cho tỷ lệ nén gần như bằng nhau (lệch chỉ 0,1%), nhưng **Case 4** nhanh hơn nhờ chỉ đọc dữ liệu 1 lượt duy nhất.",
                "**Trên dữ liệu hỗn hợp (D3):** **Case 4** thắng tuyệt đối ở cả tốc độ (**+22,6%**) lẫn dung lượng (giảm **14,39 điểm phần trăm**) vì mỗi khối tự xây cây phù hợp riêng.",
                "**Kết luận:** **Case 4 (Hướng 1B)** là kiến trúc tối ưu toàn diện nhất cho CPU đa nhân.",
            ],
            accent_color=TEAL, bg_color=TEAL_BG, body_size=10.8,
        )

        # ------------------------------------------------------------------
        # SLIDE 13: TỔNG HỢP KẾT QUẢ & KIỂM CHỨNG TOÀN VẸN
        # ------------------------------------------------------------------
        s13 = prs.slides.add_slide(blank)
        add_header_footer(s13, "4. Kết quả thực nghiệm", "Tổng hợp hiệu năng đạt được và kiểm chứng toàn vẹn dữ liệu 100%", 13)

        # 4 thẻ KPI lớn
        kpis = [
            ("7,86×", "Tăng tốc Giải mã\n(12 luồng vs 1 luồng)", TEAL, TEAL_BG),
            ("2.169 MiB/s", "Thông lượng Giải mã\nđỉnh trên tệp 128 MiB", BLUE, SKY_BG),
            ("0,0023%", "Phụ phí bảng chỉ mục\nkhung .phuff (khối 256 KiB)", AMBER, AMBER_BG),
            ("82 / 82 PASS", "Kiểm thử toàn vẹn CRC32\ntrên 19 nhóm ca biên", PURPLE, PURPLE_BG),
        ]
        kx = 0.50
        for val, lbl, col, bg_c in kpis:
            add_box(s13, kx, 1.15, 2.92, 1.55, "", fill=bg_c, border=col, border_pt=1.5)
            tb_k = s13.shapes.add_textbox(Inches(kx + 0.12), Inches(1.26), Inches(2.68), Inches(1.32))
            tf_k = tb_k.text_frame
            tf_k.word_wrap = True
            add_rich_paragraph(tf_k, val, font_size=24.0, color=col, bold=True, align=PP_ALIGN.CENTER, first_para=True, space_after=4.0)
            add_rich_paragraph(tf_k, lbl, font_size=10.8, color=DARK, align=PP_ALIGN.CENTER, space_after=0, line_spacing=1.15)
            kx += 3.14

        add_section_label(s13, 0.50, 2.92, 12.3, "Bảng tổng hợp tiến hóa 5 cấu hình trên tập D2 (64–128 MiB, 12 luồng OpenMP):")

        add_table(
            s13, 0.50, 3.30, 12.33, 2.45,
            headers=["Phiên bản", "Chiến lược thực thi", "Nén (MiB/s)", "Giải mã (MiB/s)", "Đánh giá chính"],
            rows=[
                ["Case 1", "Tuần tự cơ bản (cây con trỏ, giải mã từng bit)", "~226", "~53", "Tốc độ giải mã rất chậm do rẽ nhánh từng bit"],
                ["Case 2A", "Song song hóa Pha 2 dựng cây (OpenMP)", "Chậm 741× Pha 2", "~263", "Chứng minh sai lầm khi song song hóa tác vụ quá nhỏ"],
                ["Case 2B", "Tuần tự chuẩn hóa + Bảng tra cứu LUT (T1*)", "~245", "~263", "Đường cơ sở tuần tự sạch để đo Speedup công bằng"],
                ["Case 3", "Song song Chia khối + 1 Cây chung (Hướng 1A)", "429,5", "2.169,5", "Giải mã tăng tốc 8,25× so với Case 2B"],
                ["Case 4", "Song song Chia khối độc lập 1 lượt (Hướng 1B)", "458,8 – 483,0", "2.169,5", "Tốt nhất toàn diện cả tốc độ lẫn tỷ lệ nén trên D3"],
            ],
            col_widths=[1.25, 4.15, 1.65, 1.75, 3.53],
            font_size=10.5,
            alignments=[PP_ALIGN.CENTER, PP_ALIGN.LEFT, PP_ALIGN.CENTER, PP_ALIGN.CENTER, PP_ALIGN.LEFT],
            highlight_rows=[4],
        )

        add_box(
            s13, 0.50, 5.98, 12.33, 0.88,
            "**Kiểm chứng toàn vẹn nhị phân:** Bao phủ đủ **19 nhóm ca biên khó** (tệp rỗng 0 B, tệp 1 B, tệp lặp 1 ký tự RLE, tệp ngẫu nhiên RAW, cây mã sâu, tên tệp tiếng Việt Unicode, phát hiện lật 1 bit bằng CRC32) — **đạt 100% không lỗi**.",
            fill=TEAL_BG, border=TEAL, text_color=NAVY, font_size=11.2, align=PP_ALIGN.LEFT,
        )

        # ------------------------------------------------------------------
        # SLIDE 14: PHÂN CÔNG NHÓM (VAI TRÒ TRƯỞNG NHÓM)
        # ------------------------------------------------------------------
        s14 = prs.slides.add_slide(blank)
        add_header_footer(s14, "5. Tổ chức nhóm & Quy trình Git", "Phân công công việc 3 thành viên theo kiến trúc không xung đột tệp", 14)

        # Sơ đồ kiến trúc phân tầng trên cùng
        add_box(s14, 1.95, 1.08, 9.43, 0.68, "**Tầng 0 — Hợp đồng giao diện chung (Trưởng nhóm khởi tạo trên nhánh main)**\nĐịnh dạng khung .phuff, cấu trúc Header/BlockIndex, CRC32, hàm Prefix Sum và .gitignore", fill=NAVY, border=None, text_color=WHITE, font_size=10.8)
        add_arrow_down(s14, 2.40, 1.80, 0.34, 0.30, color=BLUE)
        add_arrow_down(s14, 6.50, 1.80, 0.34, 0.30, color=TEAL)
        add_arrow_down(s14, 10.60, 1.80, 0.34, 0.30, color=PURPLE)

        # 3 thẻ thành viên
        add_card(
            s14, 0.50, 2.16, 3.92, 4.70,
            "Thành viên 1 (Trưởng nhóm)",
            [
                "**Nhánh Git:** feature/core-encoder-test",
                "**Phụ trách thuật toán:** Pha 1 (Đếm tần suất chống False Sharing) & Pha 3 (Nén song song Case 3, Case 4 + Prefix Sum).",
                "**Kiểm thử & Đo đạc:** Bộ test 19 nhóm ca biên CRC32; Thực nghiệm Strong Scaling (Exp 3) & Case 3 vs 4 (Exp 4).",
                "**Điều phối nhóm:** Chốt hợp đồng giao diện ở Mốc 1, duyệt (review & merge) mọi Pull Request về nhánh main.",
            ],
            accent_color=BLUE, bg_color=SKY_BG, title_size=13.0, body_size=11.0,
        )
        add_card(
            s14, 4.70, 2.16, 3.92, 4.70,
            "Thành viên 2 (Tree, Decoder & Slides)",
            [
                "**Nhánh Git:** feature/tree-decoder-slides",
                "**Phụ trách thuật toán:** Pha 2 (Dựng cây tuần tự tối ưu vs OpenMP + Exp 1) & Pha 4 (Giải mã song song Canonical + LUT).",
                "**Phiên bản nền:** Xây dựng đường cơ sở Case 1, Case 2A và Case 2B.",
                "**Trình bày:** Thiết kế bộ slide trực quan không trích code và biên soạn tài liệu mô tả chi tiết từng slide.",
            ],
            accent_color=TEAL, bg_color=TEAL_BG, title_size=12.6, body_size=11.0,
        )
        add_card(
            s14, 8.90, 2.16, 3.93, 4.70,
            "Thành viên 3 (Data, Charts & Báo cáo)",
            [
                "**Nhánh Git:** feature/datasets-charts-report",
                "**Phụ trách dữ liệu:** Bộ sinh 4 nhóm dữ liệu chuẩn hóa D1–D4 tái lập hoàn toàn bằng hạt giống cố định.",
                "**Trực quan hóa:** Tổng hợp bảng số liệu thực nghiệm và xuất hệ thống biểu đồ 300 DPI rõ nét.",
                "**Báo cáo cuối kỳ:** Viết và hoàn thiện báo cáo Word/PDF đầy đủ, kiểm duyệt số liệu nhất quán trước khi nộp.",
            ],
            accent_color=PURPLE, bg_color=PURPLE_BG, title_size=12.6, body_size=11.0,
        )

        # ------------------------------------------------------------------
        # SLIDE 15: LỘ TRÌNH PUSH GIT DẦN LÊN KHO CHUNG
        # ------------------------------------------------------------------
        s15 = prs.slides.add_slide(blank)
        add_header_footer(s15, "5. Tổ chức nhóm & Quy trình Git", "Lộ trình 4 mốc đẩy mã nguồn dần lên GitHub (An toàn, không xung đột)", 15)

        # Timeline ngang 4 mốc
        line = s15.shapes.add_shape(MSO_SHAPE.RECTANGLE, Inches(1.2), Inches(1.92), Inches(10.9), Inches(0.08))
        line.fill.solid()
        line.fill.fore_color.rgb = BORDER
        line.line.fill.background()

        milestones = [
            ("MỐC 1", "Khởi tạo nền tảng", "Trưởng nhóm", BLUE, SKY_BG,
             ["Đẩy khung thư mục, .gitignore và hợp đồng khung .phuff lên nhánh main.", "Cả 3 thành viên pull về và tách 3 nhánh riêng."]),
            ("MỐC 2", "Đẩy dần theo nhánh", "Cả 3 thành viên", TEAL, TEAL_BG,
             ["Mỗi người chia thành 3 commit nhỏ rõ ràng theo từng tính năng.", "Không ai sửa trùng tệp của nhau (0 xung đột)."]),
            ("MỐC 3", "Merge PR & Kiểm thử", "Trưởng nhóm duyệt", AMBER, AMBER_BG,
             ["Thứ tự gộp: PR #1 (TV2) → PR #2 (TV1) → PR #3 (TV3).", "Bắt buộc PASS 100% test CRC32 trước khi gộp."]),
            ("MỐC 4", "Chốt Báo cáo & Slide", "TV2, TV3 & Cả nhóm", PURPLE, PURPLE_BG,
             ["Chạy chốt số liệu trên 1 máy chuẩn duy nhất.", "TV2 chốt slide & mô tả; TV3 chốt báo cáo Word/PDF."]),
        ]
        mx = 0.50
        for idx, (mtag, mtitle, owner, col, bg_c, pts) in enumerate(milestones):
            add_badge(s15, mx + 0.85, 1.68, 1.25, 0.54, mtag, fill=col, font_size=12.0)
            add_box(s15, mx, 2.40, 2.92, 2.85, "", fill=bg_c, border=col, border_pt=1.4)
            tb_m = s15.shapes.add_textbox(Inches(mx + 0.14), Inches(2.54), Inches(2.64), Inches(2.58))
            tf_m = tb_m.text_frame
            tf_m.word_wrap = True
            tf_m.margin_left = tf_m.margin_right = tf_m.margin_top = tf_m.margin_bottom = 0
            add_rich_paragraph(tf_m, mtitle, font_size=12.5, color=col, bold=True, first_para=True, space_after=3.0)
            add_rich_paragraph(tf_m, f"Chủ trì: **{owner}**", font_size=10.2, color=SLATE, space_after=8.0)
            for pt in pts:
                add_rich_paragraph(tf_m, pt, font_size=10.5, color=DARK, space_after=5.0, bullet_prefix="• ", line_spacing=1.15)
            mx += 3.14

        add_card(
            s15, 0.50, 5.46, 12.33, 1.42,
            "Quy tắc bắt buộc trước khi mở Pull Request về nhánh main",
            [
                "**Biên dịch sạch không cảnh báo** với C++17 + OpenMP; **không commit tệp rác** (thư mục bin/, data/, tệp .exe, __pycache__/).",
                "**Chỉ sửa các tệp trong gói bàn giao của mình**; nếu cần thay đổi cấu trúc khung .phuff, trao đổi trước với Trưởng nhóm.",
            ],
            accent_color=NAVY, bg_color=CARD_BG, body_size=11.0,
        )

        # ------------------------------------------------------------------
        # SLIDE 16: KẾT LUẬN & HƯỚNG PHÁT TRIỂN
        # ------------------------------------------------------------------
        s16 = prs.slides.add_slide(blank)
        add_header_footer(s16, "6. Tổng kết", "Kết luận rút ra và hướng phát triển tiếp theo", 16)

        add_card(
            s16, 0.50, 1.15, 5.95, 4.30,
            "Ba bài học cốt lõi về Tính toán song song",
            [
                "**1. Chọn đúng pha & tôn trọng độ hạt (PCAM):** Song song hóa 3 pha O(N) mang lại tốc độ giải mã tăng **7,86×**, trong khi song song hóa Pha 2 dựng cây trên 256 byte lại chậm đi **741 lần**.",
                "**2. Kiến trúc bộ nhớ quyết định hiệu năng:** Xử lý False Sharing bằng căn lề 64 byte, gom khối 256 KiB vừa Cache L2 và lập lịch động giúp khai thác tới **81,4%** hiệu suất 6 nhân vật lý.",
                "**3. Định luật Amdahl trong thực tế:** Tốc độ nén bị chặn trần ở ~1,9× không phải do CPU yếu, mà do nút thắt cấp phát bộ nhớ và bước ghép khối tuần tự cuối cùng.",
            ],
            accent_color=NAVY, bg_color=CARD_BG, title_size=13.5, body_size=11.5,
        )

        add_card(
            s16, 6.80, 1.15, 6.03, 4.30,
            "Hướng phát triển mở rộng",
            [
                "**1. Phá trần tốc độ nén (Zero-Copy 2 lượt):** Tính trước tổng độ dài bit từng khối để cấp phát 1 vùng nhớ đầu ra duy nhất, giúp các luồng ghi thẳng mà không cần sao chép ghép tuần tự.",
                "**2. Xử lý dữ liệu luồng (Streaming):** Nén và giải mã từng cửa sổ hàng chục khối liên tiếp cho các tệp lớn hàng chục GiB vượt quá dung lượng RAM.",
                "**3. Mở rộng sang kiến trúc GPU (CUDA):** Khai thác hàng nghìn luồng nhẹ với thuật toán Parallel Prefix Sum trên phần cứng đồ họa.",
            ],
            accent_color=TEAL, bg_color=TEAL_BG, title_size=13.5, body_size=11.5,
        )

        add_box(
            s16, 0.50, 5.72, 12.33, 1.12,
            "**Xin trân trọng cảm ơn Thầy/Cô và các bạn đã lắng nghe!**\nNhóm sẵn sàng trao đổi và giải đáp các câu hỏi về thiết kế PCAM, OpenMP và kết quả thực nghiệm.",
            fill=NAVY, border=None, text_color=WHITE, font_size=14.0, align=PP_ALIGN.CENTER,
        )

        out_path.parent.mkdir(parents=True, exist_ok=True)
        prs.save(str(out_path))

        # Tự kiểm tra nhanh không còn ký tự markdown thô
        raw_md = 0
        for s in prs.slides:
            for sh in s.shapes:
                if sh.has_text_frame:
                    txt = sh.text_frame.text
                    if "**" in txt or "`" in txt:
                        raw_md += 1
        print(f"Saved: {out_path} ({out_path.stat().st_size} bytes, slides={len(prs.slides)}, raw_md={raw_md})")


def main() -> None:
    parser = argparse.ArgumentParser(description="Xuất bộ slide trực quan không trích code (.pptx)")
    parser.add_argument(
        "--root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Thư mục gốc dự án (chứa report/figures/)",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=Path(r"C:\Users\Admin\Downloads\Slide_Song_Song_Hoa_Huffman_PCAM_Visual.pptx"),
        help="Đường dẫn tệp .pptx đầu ra",
    )
    args = parser.parse_args()
    build_deck(args.root, args.out)


if __name__ == "__main__":
    main()

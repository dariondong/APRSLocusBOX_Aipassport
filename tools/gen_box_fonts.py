#!/usr/bin/env python3
"""Generate the APRSlocusBOX CJK glyph-subset fonts.

The firmware cannot ship a full CJK font: the ESP32-C3 has 8 MB Flash and no
PSRAM, and a complete Noto Sans CJK SC would not fit. Instead this script reads
every user-visible string from ``main/box_ui_strings.c``, unions them with the
3,755 GB2312 level-1 characters (so dynamic text such as near-station comments
and phone messages still renders), and asks ``lv_font_conv`` to rasterize only
those glyphs.

Outputs (all committed, because CI does not install font tooling):

    assets/fonts/box_font_12.c       C labels and UI text, ASCII + UI strings
    assets/fonts/box_font_16.c       body / dynamic text, ASCII + UI + GB2312 L1
    assets/fonts/box_font_20.c       page titles, ASCII + UI strings
    assets/fonts/box_font_48.c       countdown/grid display (0-9 A-Z : -)
    main/box_font_coverage.c         sorted codepoints covered by box_font_16
    main/box_font_coverage.h

Usage:

    npm install -g lv_font_conv
    python3 tools/gen_box_fonts.py

The source font is Noto Sans CJK SC (SIL Open Font License 1.1). Point
``BOX_FONT_SOURCE`` at a local ``NotoSansCJKsc-Regular.otf`` if it is not in
``build-tools/fonts/``.
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
STRINGS_C = ROOT / "main" / "box_ui_strings.c"
FONT_DIR = ROOT / "assets" / "fonts"
COVERAGE_C = ROOT / "main" / "box_font_coverage.c"
COVERAGE_H = ROOT / "main" / "box_font_coverage.h"
DEFAULT_FONT = ROOT / "build-tools" / "fonts" / "NotoSansCJKsc-Regular.otf"

ASCII = frozenset(range(0x20, 0x7F))


def ui_codepoints() -> set[int]:
    """Read the string table and return every codepoint that appears in it."""
    source = STRINGS_C.read_text(encoding="utf-8")
    match = re.search(r"STRINGS\[BOX_STR_COUNT\]\s*=\s*\{(.*?)\n\};", source, re.S)
    if not match:
        raise SystemExit(f"cannot find the STRINGS table in {STRINGS_C}")
    body = match.group(1)
    points: set[int] = set()
    for literal in re.findall(r'"((?:[^"\\]|\\.)*)"', body):
        text = codec_unescape(literal)
        points.update(ord(ch) for ch in text)
    return points


def codec_unescape(literal: str) -> str:
    """Decode the C string escapes that appear in the string table."""
    out: list[str] = []
    index = 0
    simple = {"n": "\n", "r": "\r", "t": "\t", "\\": "\\", '"': '"', "'": "'"}
    while index < len(literal):
        char = literal[index]
        if char != "\\":
            out.append(char)
            index += 1
            continue
        index += 1
        if index >= len(literal):
            break
        escape = literal[index]
        index += 1
        if escape in simple:
            out.append(simple[escape])
        elif escape == "x":
            digits = literal[index:index + 2]
            index += 2
            out.append(chr(int(digits, 16)))
        elif escape.isdigit():
            digits = escape
            while index < len(literal) and literal[index].isdigit() and len(digits) < 3:
                digits += literal[index]
                index += 1
            out.append(chr(int(digits, 8)))
        else:
            out.append(escape)
    return "".join(out)


def gb2312_level1() -> set[int]:
    """Enumerate the 3,755 GB2312 level-1 hanzi via the standard codec."""
    points: set[int] = set()
    for high in range(0xB0, 0xD8):
        for low in range(0xA1, 0x100):
            try:
                char = bytes([high, low]).decode("gb2312")
            except UnicodeDecodeError:
                continue
            points.add(ord(char))
    if len(points) != 3755:
        raise SystemExit(f"unexpected GB2312 level-1 size: {len(points)}")
    return points


def run_font_conv(source: Path, size: int, points: set[int], out: Path) -> None:
    symbols = "".join(chr(cp) for cp in sorted(points))
    out.parent.mkdir(parents=True, exist_ok=True)
    command = [
        "lv_font_conv",
        "--font", str(source),
        "--size", str(size),
        "--bpp", "4",
        "--format", "lvgl",
        "--no-compress",
        "--no-kerning",
        # 用 --symbols=<值> 形式：符号集可能以 '-' 开头（如 48px 数字字体的
        # 排序结果是 "-:0123456789"），分开写会被 argparse 当成长选项。
        f"--symbols={symbols}",
        "--lv-font-name", out.stem,
        "--lv-include", "lvgl.h",
        "-o", str(out),
    ]
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode != 0:
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(f"lv_font_conv failed for {out.name}")
    lowered = (result.stdout + result.stderr).lower()
    if "not found" in lowered or "missing" in lowered or "cannot find" in lowered:
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(
            f"{out.name}: some requested glyphs are missing from the source font; "
            "check box_ui_strings.c for characters outside GB2312 level 1"
        )
    print(f"  {out.relative_to(ROOT)}: {len(points)} glyphs, "
          f"{out.stat().st_size / 1024:.0f} KiB source")


def write_coverage(points: set[int]) -> None:
    ordered = sorted(points)
    coverage_c = [
        "// main/box_font_coverage.c — GENERATED by tools/gen_box_fonts.py, do not edit.",
        "// Codepoints rasterized into box_font_16. Dynamic text outside this set is",
        "// replaced with '?' by box_text_sanitize() so the screen never shows a blank.",
        '#include "box_font_coverage.h"',
        "",
        "const uint32_t box_font_coverage[BOX_FONT_COVERAGE_COUNT] = {",
    ]
    for start in range(0, len(ordered), 12):
        chunk = ", ".join(f"0x{cp:04X}" for cp in ordered[start:start + 12])
        coverage_c.append(f"    {chunk},")
    coverage_c.append("};")
    coverage_c.append("")
    COVERAGE_C.write_text("\n".join(coverage_c), encoding="utf-8")

    COVERAGE_H.write_text(
        "\n".join([
            "// main/box_font_coverage.h — GENERATED by tools/gen_box_fonts.py, do not edit.",
            "#pragma once",
            "",
            "#include <stdint.h>",
            "",
            f"#define BOX_FONT_COVERAGE_COUNT {len(ordered)}",
            "",
            "extern const uint32_t box_font_coverage[BOX_FONT_COVERAGE_COUNT];",
            "",
        ]),
        encoding="utf-8",
    )
    print(f"  {COVERAGE_C.relative_to(ROOT)}: {len(ordered)} codepoints")


def main() -> int:
    if shutil.which("lv_font_conv") is None:
        raise SystemExit(
            "lv_font_conv is not installed. Run: npm install -g lv_font_conv"
        )
    source = Path(os.environ.get("BOX_FONT_SOURCE", str(DEFAULT_FONT)))
    if not source.is_file():
        raise SystemExit(
            f"source font not found: {source}\n"
            "Download NotoSansCJKsc-Regular.otf (SIL OFL 1.1) or set BOX_FONT_SOURCE."
        )

    ui = ui_codepoints()
    level1 = gb2312_level1()
    full = set(ui) | level1 | ASCII
    small = set(ui) | ASCII

    print(f"UI strings: {len(ui)} codepoints; GB2312 L1: {len(level1)}; "
          f"16px set: {len(full)}")
    print("Generating fonts...")
    # 12px 只负责静态界面文案（动态备注一律用 16px 全量字体显示），
    # 这样能比全量 GB2312 省约 290KB Flash —— 设备固件要装进 2048K 的 app 槽位。
    run_font_conv(source, 12, small, FONT_DIR / "box_font_12.c")
    run_font_16 = full
    run_font_conv(source, 16, run_font_16, FONT_DIR / "box_font_16.c")
    run_font_conv(source, 20, small, FONT_DIR / "box_font_20.c")
    # 仪表页倒计时（数字/冒号）+ 位置页网格（A-Z/数字）：用 ~38 字形的 48px 字体
    # 替代 LVGL 内置 Montserrat 48（后者占 ~97KB Flash）。
    digits = {ord(c) for c in "0123456789:-ABCDEFGHIJKLMNOPQRSTUVWXYZ"}
    run_font_conv(source, 48, digits, FONT_DIR / "box_font_48.c")
    write_coverage(full)
    print("Done. Build and flash; run the host font-coverage test afterwards.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

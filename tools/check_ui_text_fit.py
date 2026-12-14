#!/usr/bin/env python3
"""Check that fixed UI strings fit their label boxes in both UI languages.

The generated fonts (assets/fonts/box_font_*.c) are lv_font_conv output with
4bpp glyphs, no kerning and a simple cmap table. LVGL 9 computes each glyph's
advance as `(adv_w + 8) >> 4`; summing that for every code point gives the
exact pixel width `label_dot()`/`lv_label` will use. This script parses the
font C files and the two string tables, then verifies the fixed strings against
the label widths from main/box_ui.c. Dynamic phone content (callsigns,
comments, messages) is intentionally ellipsized and is not checked.

Run: python3 tools/check_ui_text_fit.py
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FONTS = {
    12: ROOT / "assets/fonts/box_font_12.c",
    16: ROOT / "assets/fonts/box_font_16.c",
    20: ROOT / "assets/fonts/box_font_20.c",
}
STRINGS = {
    "zh": ROOT / "main/box_ui_strings.c",
    "en": ROOT / "main/box_ui_strings_en.c",
}
HEADER = ROOT / "main/box_ui_strings.h"


def load_font(path: Path) -> dict[int, int]:
    text = path.read_text(encoding="utf-8")
    adv = [int(v) for v in re.findall(r"\{\.bitmap_index = \d+, \.adv_w = (\d+),", text)]
    if not adv:
        raise SystemExit(f"{path}: no glyph data")
    m = re.search(r"static const lv_font_fmt_txt_cmap_t cmaps\[\] =\s*\{(.*?)\n\};", text, re.S)
    if not m:
        raise SystemExit(f"{path}: no cmap table")
    block = m.group(1)
    cmaps = re.findall(
        r"\{\s*\.range_start = (\d+), \.range_length = (\d+), \.glyph_id_start = (\d+),\s*"
        r"\.unicode_list = (\w+), \.glyph_id_ofs_list = \w+, \.list_length = (\d+), "
        r"\.type = LV_FONT_FMT_TXT_CMAP_(\w+)\s*\}",
        block,
    )
    lists = {}
    for name, body in re.findall(r"static const uint16_t (unicode_list_\d+)\[\] = \{(.*?)\};", text, re.S):
        lists[name] = [int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\d+", body)]
    widths: dict[int, int] = {}
    for start, length, gid_start, ulist, list_len, kind in cmaps:
        start, length, gid_start, list_len = int(start), int(length), int(gid_start), int(list_len)
        if kind == "FORMAT0_TINY":
            for offset in range(length):
                gid = gid_start + offset
                if gid < len(adv):
                    widths[start + offset] = (adv[gid] + 8) >> 4
        elif kind == "SPARSE_TINY":
            items = lists.get(ulist, [])
            if len(items) != list_len:
                raise SystemExit(f"{path}: sparse list {ulist} length mismatch")
            for index, offset in enumerate(items):
                gid = gid_start + index
                if gid < len(adv):
                    widths[start + offset] = (adv[gid] + 8) >> 4
        else:
            raise SystemExit(f"{path}: unsupported cmap kind {kind}")
    return widths


def load_strings(path: Path) -> dict[str, str]:
    text = path.read_text(encoding="utf-8")
    entries = re.findall(r'\[(BOX_STR_[A-Z0-9_]+)\]\s*=\s*"((?:[^"\\]|\\.)*)"', text)
    out = {}
    for key, raw in entries:
        out[key] = raw.replace('\\"', '"').replace("\\\\", "\\")
    return out


# Plausible worst-case values for format placeholders.
SAMPLES = {
    "BOX_STR_BOOT_STAGE_FMT": "12",
    "BOX_STR_DASH_UNREAD_FMT": "99",
    "BOX_STR_POS_FRESH_FMT": "59",
    "BOX_STR_NEAR_COUNT_FMT": "8",
    "BOX_STR_NEAR_MORE_FMT": "3",
    "BOX_STR_SET_SEC_FMT": "59",
    "BOX_STR_SET_MIN_FMT": "99",
    "BOX_STR_UPTIME_HM_FMT": "99,59",
    "BOX_STR_UPTIME_M_FMT": "59",
    "BOX_STR_UPTIME_S_FMT": "59",
    "BOX_STR_EV_NEAR_UPDATE": "8",
    "BOX_STR_BLE_FAIL_FMT": "13",
    "BOX_STR_BLE_SKIP_FMT": "13",
}


def render(value: str, sample: str) -> str:
    parts = sample.split(",")
    for part in parts:
        for token in ("%u", "%d"):
            if token in value:
                value = value.replace(token, part, 1)
                break
    return value


def width(text: str, font: dict[int, int]) -> int:
    total = 0
    for ch in text:
        cp = ord(ch)
        if cp not in font:
            raise SystemExit(f"missing glyph U+{cp:04X} {ch!r} in font")
        total += font[cp]
    return total


# (font size, max pixels, ids). Limits come from the label boxes in box_ui.c.
RULES: list[tuple[int, int, list[str]]] = [
    # Page titles: x=16, page dots start at 164.
    (20, 140, ["BOX_STR_PAGE_DASH", "BOX_STR_PAGE_POS", "BOX_STR_PAGE_RADAR",
               "BOX_STR_PAGE_NEAR", "BOX_STR_PAGE_EVT", "BOX_STR_PAGE_SET"]),
    # Splash: full-width 240 labels.
    (12, 232, ["BOX_STR_BRAND_SUB", "BOX_STR_BOOT_STAGE_FMT", "BOX_STR_BOOT_TAG"]),
    # Dashboard.
    (12, 104, ["BOX_STR_DASH_NEXT"]),
    (20, 200, ["BOX_STR_DASH_MANUAL"]),
    (12, 76, ["BOX_STR_DASH_UNREAD_NONE", "BOX_STR_DASH_UNREAD_FMT"]),
    (12, 108, ["BOX_STR_DASH_FIX_OK", "BOX_STR_DASH_FIX_NO"]),
    (12, 200, ["BOX_STR_DASH_WAIT_PHONE", "BOX_STR_DASH_NO_APP", "BOX_STR_DASH_LAST_EVT"]),
    # Position page.
    (12, 190, ["BOX_STR_POS_GRID"]),
    (12, 190, ["BOX_STR_POS_WAIT", "BOX_STR_POS_FRESH_FMT"]),
    (16, 200, ["BOX_STR_POS_WAIT"]),
    (12, 64, ["BOX_STR_POS_LAT", "BOX_STR_POS_LON", "BOX_STR_POS_ALT",
              "BOX_STR_POS_SPD", "BOX_STR_POS_CRS"]),
    # Radar page header/footer.
    (12, 39, ["BOX_STR_RADAR_RANGE"]),
    (12, 154, ["BOX_STR_RADAR_EMPTY"]),
    # Telemetry labels: left column 0..68, right column 108..176.
    (12, 66, ["BOX_STR_TEL_HR", "BOX_STR_TEL_TRIP", "BOX_STR_TEL_STEP"]),
    (12, 68, ["BOX_STR_TEL_BAT", "BOX_STR_TEL_ODO", "BOX_STR_TEL_ACC"]),
    # Nearby / detail.
    (16, 200, ["BOX_STR_NEAR_EMPTY"]),
    (12, 96, ["BOX_STR_NEAR_COUNT_FMT", "BOX_STR_NEAR_MORE_FMT"]),
    (16, 104, ["BOX_STR_NEAR_NO_COMMENT", "BOX_STR_DETAIL_UNKNOWN"]),
    (20, 140, ["BOX_STR_DETAIL_TITLE"]),
    (12, 60, ["BOX_STR_DETAIL_CALL", "BOX_STR_DETAIL_DIST", "BOX_STR_DETAIL_BRG",
              "BOX_STR_DETAIL_AGE", "BOX_STR_DETAIL_COMMENT"]),
    # Events page: kind column ~44 px, text column 104 px, empty label 16 px.
    (16, 200, ["BOX_STR_EVT_EMPTY"]),
    (12, 42, ["BOX_STR_EVT_CMD", "BOX_STR_EVT_CFG", "BOX_STR_EVT_ERR", "BOX_STR_EVT_MSG"]),
    # Settings labels/values.
    (16, 168, ["BOX_STR_SET_BRIGHT", "BOX_STR_SET_DIM", "BOX_STR_SET_DIM_PCT",
               "BOX_STR_SET_SLEEP", "BOX_STR_SET_BEEP", "BOX_STR_SET_BEEP_VOL",
               "BOX_STR_SET_PAGE_NEAR", "BOX_STR_SET_PAGE_EVT", "BOX_STR_SET_BLE",
               "BOX_STR_SET_RESET", "BOX_STR_ABOUT"]),
    (12, 100, ["BOX_STR_SET_RESET_CONFIRM", "BOX_STR_SET_RESET_DONE", "BOX_STR_SET_ON",
               "BOX_STR_SET_OFF", "BOX_STR_SET_NEVER", "BOX_STR_SET_SEC_FMT",
               "BOX_STR_SET_MIN_FMT", "BOX_STR_BLE_STARTING", "BOX_STR_BLE_WAIT",
               "BOX_STR_BLE_CONNECTED", "BOX_STR_BLE_FAIL_FMT", "BOX_STR_BLE_SKIP_FMT"]),
    # About overlay.
    (20, 140, ["BOX_STR_ABOUT"]),
    (12, 60, ["BOX_STR_ABOUT_FW", "BOX_STR_ABOUT_MODEL", "BOX_STR_ABOUT_UPTIME",
              "BOX_STR_ABOUT_HEAP", "BOX_STR_ABOUT_PROTO", "BOX_STR_ABOUT_USB",
              "BOX_STR_ABOUT_BAT", "BOX_STR_ABOUT_LINK"]),
    (16, 126, ["BOX_STR_ABOUT_USB_ON", "BOX_STR_ABOUT_USB_OFF", "BOX_STR_ABOUT_MODEL_NAME",
               "BOX_STR_ABOUT_PROTO_NAME", "BOX_STR_UPTIME_HM_FMT", "BOX_STR_UPTIME_M_FMT",
               "BOX_STR_UPTIME_S_FMT"]),
    # Bottom hint line (width 232, centered).
    (12, 228, ["BOX_STR_HINT_DASH", "BOX_STR_HINT_POS", "BOX_STR_HINT_RADAR",
               "BOX_STR_HINT_NEAR", "BOX_STR_HINT_EMPTY_PAGE", "BOX_STR_HINT_NEAR_EMPTY",
               "BOX_STR_HINT_EVT", "BOX_STR_HINT_SET", "BOX_STR_HINT_DETAIL",
               "BOX_STR_HINT_SAY"]),
    # Event texts in the 108 px column.
    (16, 106, ["BOX_STR_EV_USB_ON", "BOX_STR_EV_USB_OFF", "BOX_STR_EV_BLE_ON",
               "BOX_STR_EV_BLE_OFF", "BOX_STR_EV_BOOT", "BOX_STR_EV_CFG_SET",
               "BOX_STR_EV_CFG_READ", "BOX_STR_EV_SAY", "BOX_STR_EV_CLEAR",
               "BOX_STR_EV_TEST", "BOX_STR_EV_REBOOT", "BOX_STR_EV_NO_RADIO",
               "BOX_STR_EV_BAD_VALUE", "BOX_STR_EV_UNKNOWN_CMD", "BOX_STR_EV_LINE_LONG",
               "BOX_STR_EV_NEW_MSG", "BOX_STR_EV_FIX_OK", "BOX_STR_EV_FIX_LOST",
               "BOX_STR_EV_NEAR_UPDATE", "BOX_STR_EV_POS", "BOX_STR_EV_POS_STALE",
               "BOX_STR_EV_APP", "BOX_STR_SAY_CAPTION"]),
    # Event kinds that are shown verbatim (not in the string table).
    (12, 44, ["__RAW_USB", "__RAW_BLE", "__RAW_POS", "__RAW_APP", "__RAW_FIX",
              "__RAW_NEAR", "__RAW_SAY", "__RAW_BOOT"]),
]

# Event details built from two strings in box_proto.c.
EVENT_COMBOS = [
    (16, 106, "BOX_STR_EV_NEW_MSG", " +1", False),
    (16, 106, "BOX_STR_EV_NEAR_UPDATE", " 8", True),
]

RAW_KINDS = {
    "__RAW_USB": "USB",
    "__RAW_BLE": "BLE",
    "__RAW_POS": "POS",
    "__RAW_APP": "APP",
    "__RAW_FIX": "FIX",
    "__RAW_NEAR": "NEAR",
    "__RAW_SAY": "SAY",
    "__RAW_BOOT": "BOOT",
}


def main() -> int:
    fonts = {size: load_font(path) for size, path in FONTS.items()}
    header = HEADER.read_text(encoding="utf-8")
    enum_ids = [x for x in re.findall(r"^\s*(BOX_STR_[A-Z0-9_]+)", header, re.M) if x != "BOX_STR_COUNT"]
    tables = {lang: load_strings(path) for lang, path in STRINGS.items()}
    failures: list[str] = []
    for lang, table in tables.items():
        missing = [i for i in enum_ids if i not in table]
        extra = [i for i in table if i not in enum_ids]
        if missing:
            failures.append(f"{lang}: missing ids {missing}")
        if extra:
            failures.append(f"{lang}: unknown ids {extra}")
    rows = []
    for lang, table in tables.items():
        for lang2, table2 in tables.items():
            break
        for key, value in table.items():
            for size, font in fonts.items():
                missing_chars = sorted({ch for ch in value if ord(ch) not in font})
                if missing_chars:
                    failures.append(f"{lang} {key}: glyphs missing in {size}px font: {missing_chars!r}")
    for lang, table in tables.items():
        for size, limit, ids in RULES:
            font = fonts[size]
            for key in ids:
                if key.startswith("__RAW_"):
                    text = RAW_KINDS[key]
                else:
                    value = table.get(key)
                    if value is None:
                        continue
                    text = render(value, SAMPLES.get(key, "8"))
                w = width(text, font)
                rows.append((lang, size, limit, w, key, text))
                if w > limit:
                    failures.append(f"{lang} {key} {text!r}: {w}px > {limit}px ({size}px font)")
        for size, limit, key, suffix, uses_placeholder in EVENT_COMBOS:
            value = table.get(key)
            if value is None:
                continue
            # "%s %u": when the localized label has no %u, append the sample count.
            if uses_placeholder and "%u" not in value:
                text = value + suffix
            elif uses_placeholder:
                text = render(value, SAMPLES.get(key, "8"))
            else:
                text = value + suffix
            w = width(text, fonts[size])
            rows.append((lang, size, limit, w, key + "+", text))
            if w > limit:
                failures.append(f"{lang} {key}+{suffix!r}: {text!r} {w}px > {limit}px")
    for lang in ("zh", "en"):
        print(f"--- {lang}: {sum(1 for r in rows if r[0] == lang)} strings checked")
        for _, size, limit, w, key, text in rows:
            if _ == lang:
                mark = "OK " if w <= limit else "BAD"
                if w > limit * 0.9:
                    print(f"  {mark} {w:3d}/{limit:3d}px  {size}px  {key:28s} {text}")
    if failures:
        print("\nFAIL:")
        for item in failures:
            print("  " + item)
        return 1
    print("\nUI text fit: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())

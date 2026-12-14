// tests/test_box_font_coverage.c
// 字体覆盖门禁：界面文案里的每个字符都必须在生成的中文字体子集里，
// 否则真机上会出现方块/空白。另外覆盖动态文本净化与数值格式化。
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../main/box_text.h"
#include "../main/box_ui_strings.h"
#include "../main/box_utf8.h"

static void test_ui_strings_covered(void) {
    for (int id = 0; id < BOX_STR_COUNT; id++) {
        const char *text = box_str((box_str_id_t)id);
        const char *cursor = text;
        while (*cursor != '\0') {
            uint32_t cp = 0;
            const size_t step = box_utf8_decode(cursor, &cp);
            assert(step > 0);
            if (!box_font_has_glyph(cp)) {
                fprintf(stderr, "missing glyph U+%04X in string id %d: %s\n",
                        (unsigned)cp, id, text);
                assert(0);
            }
            cursor += step;
        }
    }
    puts("  ui strings: covered");
}

static void test_sanitize(void) {
    char out[96];
    // 子集内的中文原样保留。
    box_text_sanitize("附近台站", out, sizeof(out));
    assert(strcmp(out, "附近台站") == 0);
    // 子集外的生僻字/emoji 变成 '?'。
    box_text_sanitize("\xF0\x9F\x98\x80", out, sizeof(out));  // 😀
    assert(strcmp(out, "?") == 0);
    // 非法 UTF-8 也变成 '?'。
    box_text_sanitize("a\xFF" "b", out, sizeof(out));
    assert(strcmp(out, "a?b") == 0);
    // 控制字符变空格，连续空格合并，首尾空格去掉。
    box_text_sanitize("  A\t\tB\n\nC  ", out, sizeof(out));
    assert(strcmp(out, "A B C") == 0);
    // 缓冲区不够时不能写半个汉字。
    char small[5];
    box_text_sanitize("附近台站", small, sizeof(small));
    assert(strcmp(small, "附") == 0);
}

static void test_format(void) {
    char out[32];
    box_text_distance(out, sizeof(out), 340);
    assert(strcmp(out, "340m") == 0);
    box_text_distance(out, sizeof(out), 1234);
    assert(strcmp(out, "1.2km") == 0);
    box_text_distance(out, sizeof(out), -1);
    assert(strcmp(out, "-") == 0);

    box_text_bearing(out, sizeof(out), 90);
    assert(strcmp(out, "090°") == 0);
    box_text_bearing(out, sizeof(out), -1);
    assert(strcmp(out, "-") == 0);

    box_text_age(out, sizeof(out), 12);
    assert(strcmp(out, "12s") == 0);
    box_text_age(out, sizeof(out), 90);
    assert(strcmp(out, "1m") == 0);
    box_text_age(out, sizeof(out), 3600);
    assert(strcmp(out, "1h") == 0);

    box_text_duration(out, sizeof(out), 120);
    assert(strcmp(out, "02:00") == 0);
    box_text_duration(out, sizeof(out), 59);
    assert(strcmp(out, "00:59") == 0);
    box_text_duration(out, sizeof(out), 3661);
    assert(strcmp(out, "1:01:01") == 0);

    box_text_uptime(out, sizeof(out), 30);
#ifdef BOX_UI_LANG_EN
    assert(strcmp(out, "30s") == 0);
#else
    assert(strcmp(out, "30 秒") == 0);
#endif
    box_text_uptime(out, sizeof(out), 120);
#ifdef BOX_UI_LANG_EN
    assert(strcmp(out, "2m") == 0);
#else
    assert(strcmp(out, "2 分钟") == 0);
#endif
    box_text_uptime(out, sizeof(out), 3600 + 120);
#ifdef BOX_UI_LANG_EN
    assert(strcmp(out, "1h 2m") == 0);
#else
    assert(strcmp(out, "1 小时 2 分") == 0);
#endif

    // Maidenhead 6 位网格：深圳 22.5431N 114.0579E → OL72AN
    box_text_grid(22.5431, 114.0579, out, sizeof(out));
    assert(strcmp(out, "OL72AN") == 0);
    box_text_grid(0.0, 0.0, out, sizeof(out));
    assert(strcmp(out, "JJ00AA") == 0);
    // 越界值按边界夹取，不能写出乱码或越界字符。
    box_text_grid(95.0, 200.0, out, sizeof(out));
    assert(strlen(out) == 6);
    box_text_grid(-90.0, -180.0, out, sizeof(out));
    assert(strcmp(out, "AA00AA") == 0);
}

int main(void) {
    test_ui_strings_covered();
    test_sanitize();
    test_format();
    puts("test_box_font_coverage: PASS");
    return 0;
}

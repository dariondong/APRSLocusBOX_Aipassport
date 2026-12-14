// tests/test_box_utf8.c
// UTF-8 工具的主机测试：截断必须按码点、非法序列必须被识别。
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../main/box_utf8.h"

static void test_seq_len(void) {
    assert(box_utf8_seq_len('A') == 1);
    assert(box_utf8_seq_len(0x80) == 0);
    assert(box_utf8_seq_len(0xC0) == 0);
    assert(box_utf8_seq_len(0xC2) == 2);
    assert(box_utf8_seq_len(0xE4) == 3);
    assert(box_utf8_seq_len(0xF0) == 4);
    assert(box_utf8_seq_len(0xF5) == 0);
}

static void test_valid(void) {
    assert(box_utf8_valid(""));
    assert(box_utf8_valid("APRSlocusBOX 1.0"));
    assert(box_utf8_valid("附近台站"));
    assert(box_utf8_valid("\xE4\xB8\xAD"));          // 中
    assert(!box_utf8_valid("\xE4\xB8"));             // 截断
    assert(!box_utf8_valid("\xE4\xB8\x41"));         // 续字节不是 10xxxxxx
    assert(!box_utf8_valid("\xC0\x80"));             // 超长编码
    assert(!box_utf8_valid("\xED\xA0\x80"));         // 代理区
    assert(!box_utf8_valid("\xF4\x90\x80\x80"));     // 越界码点
}

static void test_truncate(void) {
    char out[32];
    box_utf8_truncate("中文abc", 4, out, sizeof(out));
    assert(strcmp(out, "中") == 0);
    box_utf8_truncate("中文abc", 3, out, sizeof(out));
    assert(strcmp(out, "中") == 0);
    box_utf8_truncate("中文abc", 6, out, sizeof(out));
    assert(strcmp(out, "中文") == 0);
    box_utf8_truncate("中文abc", 7, out, sizeof(out));
    assert(strcmp(out, "中文a") == 0);
    box_utf8_truncate("中文abc", 0, out, sizeof(out));
    assert(strcmp(out, "") == 0);
    // 缓冲区本身不够时也不能写出界/写半截。
    char small[4];
    box_utf8_truncate("中文", 10, small, sizeof(small));
    assert(strcmp(small, "中") == 0);
}

static void test_count(void) {
    size_t invalid = 0;
    assert(box_utf8_count("abc", &invalid) == 3);
    assert(invalid == 0);
    assert(box_utf8_count("中文", &invalid) == 2);
    assert(invalid == 0);
    assert(box_utf8_count("\xFF", &invalid) == 0);
    assert(invalid == 1);
    assert(box_utf8_count("a\x80" "\x80" "b", &invalid) == 2);
    assert(invalid == 2);
}

static void test_decode_encode(void) {
    uint32_t cp = 0;
    assert(box_utf8_decode("A", &cp) == 1 && cp == 'A');
    assert(box_utf8_decode("\xE4\xB8\xAD", &cp) == 3 && cp == 0x4E2Du);
    assert(box_utf8_decode("\xF0\x9F\x98\x80", &cp) == 4 && cp == 0x1F600u);
    size_t used = box_utf8_decode("\x80", &cp);
    assert(used == 1 && cp == BOX_UTF8_INVALID);
    assert(box_utf8_decode("", &cp) == 0);

    char buf[8] = {0};
    assert(box_utf8_encode(0x4E2Du, buf, sizeof(buf)) == 3);
    assert(memcmp(buf, "\xE4\xB8\xAD", 3) == 0);
    assert(box_utf8_encode(0xD800u, buf, sizeof(buf)) == 0);
    assert(box_utf8_encode(0x110000u, buf, sizeof(buf)) == 0);
    assert(box_utf8_encode('A', buf, 0) == 0);
}

int main(void) {
    test_seq_len();
    test_valid();
    test_truncate();
    test_count();
    test_decode_encode();
    puts("test_box_utf8: PASS");
    return 0;
}

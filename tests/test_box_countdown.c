// tests/test_box_countdown.c
// 仪表页「下次上报」倒计时的本机计时 / 手机校准逻辑（纯主机测试）。
//
// 规则：手机每 5s 给一次 next（秒）；界面用独立定时器按「到达后经过的整秒数」递减，
// 每次带 next 的 TEL 到达时以到达时刻重新锚定。不带 next 的 TEL 不能动锚点。
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../main/box_state.h"
#include "../main/box_text.h"

static void test_remaining(void) {
    // 刚收到：原样显示。
    assert(box_text_countdown(30, 1000u, 1000u) == 30);
    // 未满 1s 不跳。
    assert(box_text_countdown(30, 1000u, 1999u) == 30);
    // 满 1s 减 1；连续两秒逐秒递减，而不是 5s 一跳。
    assert(box_text_countdown(30, 1000u, 2000u) == 29);
    assert(box_text_countdown(30, 1000u, 3000u) == 28);
    // 手机 5s 后给 25 并重新锚定：仍从新锚点起算。
    assert(box_text_countdown(25, 6000u, 6000u) == 25);
    assert(box_text_countdown(25, 6000u, 6500u) == 25);
    assert(box_text_countdown(25, 6000u, 7000u) == 24);
    // 归零后夹住，不出现负数。
    assert(box_text_countdown(30, 1000u, 31000u) == 0);
    assert(box_text_countdown(30, 1000u, 999000u) == 0);
    // -1 = 手动模式。
    assert(box_text_countdown(-1, 1000u, 1000u) == -1);
    // 49.7 天回绕：无符号差仍正确。
    const uint32_t anchor = 0xFFFFFF00u;
    assert(box_text_countdown(30, anchor, anchor + 999u) == 30);
    assert(box_text_countdown(30, anchor, anchor + 1500u) == 29);
}

static void test_anchor_only_on_next_tel(void) {
    box_state_t st;
    box_state_init(&st);
    box_tel_t t;
    memset(&t, 0, sizeof(t));
    t.next_s = 42;
    t.mask = BOX_TEL_NEXT;
    box_state_apply_tel(&st, &t);
    box_state_mark_tel_next(&st, 5000u);
    box_state_t snap;
    box_state_snapshot(&st, &snap);
    assert(snap.tel.next_s == 42);
    assert(snap.tel_next_at_ms == 5000u);

    // 后续不带 next 的 TEL（心率）不应改锚点，否则会拿旧 next 重新起算。
    memset(&t, 0, sizeof(t));
    t.hr = 80;
    t.mask = BOX_TEL_HR;
    box_state_apply_tel(&st, &t);
    box_state_snapshot(&st, &snap);
    assert(snap.tel_next_at_ms == 5000u);
    assert(snap.tel.hr == 80);

    // 新的带 next 的 TEL 才更新锚点。
    memset(&t, 0, sizeof(t));
    t.next_s = 37;
    t.mask = BOX_TEL_NEXT;
    box_state_apply_tel(&st, &t);
    box_state_mark_tel_next(&st, 10000u);
    box_state_snapshot(&st, &snap);
    assert(snap.tel.next_s == 37);
    assert(snap.tel_next_at_ms == 10000u);
}

int main(void) {
    test_remaining();
    test_anchor_only_on_next_tel();
    puts("test_box_countdown: PASS");
    return 0;
}

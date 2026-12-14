// tests/test_box_state.c
// 状态层主机测试：APP 效果、TEL 合并、NEAR 整轮提交、事件环形缓冲、快照。
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../main/box_state.h"

static void test_app_effects(void) {
    box_state_t st;
    box_state_init(&st);
    box_app_t app;
    memset(&app, 0, sizeof(app));
    app.present = true;
    app.fix = true;
    app.is_up = true;
    app.unread = 2;
    app.has_spd = true;
    app.spd_kmh = 12.5f;

    box_app_effect_t effect = box_state_apply_app(&st, &app);
    assert(effect.first);
    assert(effect.unread_added == 0);  // 第一次收到不算"新增未读"
    assert(effect.fix_transition == 0);
    assert(st.app.unread == 2);

    app.unread = 5;
    effect = box_state_apply_app(&st, &app);
    assert(!effect.first);
    assert(effect.unread_added == 3);

    app.unread = 1;  // 用户读掉了几条，不能算负数增长
    effect = box_state_apply_app(&st, &app);
    assert(effect.unread_added == 0);

    app.fix = false;
    effect = box_state_apply_app(&st, &app);
    assert(effect.fix_transition == -1);
    app.fix = true;
    effect = box_state_apply_app(&st, &app);
    assert(effect.fix_transition == 1);
}

static void test_tel_merge(void) {
    box_state_t st;
    box_state_init(&st);

    box_tel_t update;
    memset(&update, 0, sizeof(update));
    update.mask = BOX_TEL_HR | BOX_TEL_BAT;
    update.hr = 72;
    update.bat = 86;
    box_state_apply_tel(&st, &update);
    assert(st.tel.mask == (BOX_TEL_HR | BOX_TEL_BAT));
    assert(st.tel.hr == 72 && st.tel.bat == 86);

    // 只发心率：手机电量必须保留（TEL 是增量字段，不是整表快照）。
    memset(&update, 0, sizeof(update));
    update.mask = BOX_TEL_HR;
    update.hr = 80;
    box_state_apply_tel(&st, &update);
    assert(st.tel.hr == 80);
    assert(st.tel.bat == 86);
    assert(st.tel.mask == (BOX_TEL_HR | BOX_TEL_BAT));

    // next=-1 表示手动：它本身是一个有效值，不能当"缺失"。
    memset(&update, 0, sizeof(update));
    update.mask = BOX_TEL_NEXT;
    update.next_s = -1;
    box_state_apply_tel(&st, &update);
    assert((st.tel.mask & BOX_TEL_NEXT) != 0);
    assert(st.tel.next_s == -1);
}

static void test_near_round(void) {
    box_state_t st;
    box_state_init(&st);

    box_station_t row;
    memset(&row, 0, sizeof(row));
    snprintf(row.call, sizeof(row.call), "%s", "BG7LZQ-9");
    row.dist_m = 340;
    row.brg_deg = 90;
    row.age_s = 12;
    snprintf(row.comment, sizeof(row.comment), "%s", "山下");

    box_state_apply_near_begin(&st, 2);
    box_state_apply_near_row(&st, 2, 1, &row);
    assert(st.near_count == 0);  // 半截列表不能提交
    memset(&row, 0, sizeof(row));
    snprintf(row.call, sizeof(row.call), "%s", "BH7XXX");
    row.dist_m = 850;
    box_state_apply_near_row(&st, 2, 2, &row);
    assert(st.near_count == 2);
    assert(strcmp(st.near[0].call, "BG7LZQ-9") == 0);
    assert(strcmp(st.near[0].comment, "山下") == 0);
    assert(strcmp(st.near[1].call, "BH7XXX") == 0);
    assert(st.near_update_count == 1);

    // 新一轮到来时不能把旧列表清空（界面会闪一下"没有台站"）。
    box_state_apply_near_begin(&st, 1);
    assert(st.near_count == 2);  // 旧列表仍在
    memset(&row, 0, sizeof(row));
    snprintf(row.call, sizeof(row.call), "%s", "BA1XX");
    box_state_apply_near_row(&st, 1, 1, &row);
    assert(st.near_count == 1);
    assert(strcmp(st.near[0].call, "BA1XX") == 0);
    assert(st.near[1].call[0] == '\0');  // 超出的旧项必须清掉

    // 空列表：立即清空。
    box_state_apply_near_begin(&st, 0);
    assert(st.near_count == 0);

    // 超过容量时只保留前 8 条，且不能在 idx==total 时越界。
    box_state_apply_near_begin(&st, 10);
    for (int i = 1; i <= 10; i++) {
        memset(&row, 0, sizeof(row));
        snprintf(row.call, sizeof(row.call), "S%d", i);
        box_state_apply_near_row(&st, 10, i, &row);
    }
    assert(st.near_count == BOX_NEAR_MAX);
    assert(strcmp(st.near[BOX_NEAR_MAX - 1].call, "S8") == 0);
}

static void test_events_ring(void) {
    box_state_t st;
    box_state_init(&st);
    for (int i = 0; i < BOX_EVENT_MAX + 6; i++) {
        char text[16];
        snprintf(text, sizeof(text), "e%d", i);
        box_state_add_event(&st, "CFG", text, (uint32_t)i);
    }
    assert(st.evt_count == BOX_EVENT_MAX);
    const box_event_t *newest = box_state_event_at(&st, 0);
    assert(newest != NULL);
    assert(strcmp(newest->text, "e29") == 0);
    assert(newest->at_s == 29);
    const box_event_t *oldest = box_state_event_at(&st, BOX_EVENT_MAX - 1);
    assert(oldest != NULL);
    assert(strcmp(oldest->text, "e6") == 0);
    assert(box_state_event_at(&st, BOX_EVENT_MAX) == NULL);

    // 超长文本按码点截断，不产生半个汉字。
    const char *long_text =
        "手机留言：这是一条很长的中文消息，用来验证事件文本的截断不会切开汉字，"
        "否则屏幕上会看到乱码方块。";
    box_state_add_event(&st, "SAY", long_text, 100);
    const box_event_t *last = box_state_event_at(&st, 0);
    assert(last != NULL);
    assert(strlen(last->text) < BOX_EVENT_TEXT_MAX);
    assert(strcmp(last->text, long_text) != 0);
}

static void test_pos_and_say(void) {
    box_state_t st;
    box_state_init(&st);
    box_pos_t pos;
    memset(&pos, 0, sizeof(pos));
    pos.valid = true;
    pos.lat = 22.5431;
    pos.lon = 114.0579;
    box_state_apply_pos(&st, false, &pos);
    assert(st.pos.valid);
    assert(fabs(st.pos.lat - 22.5431) < 1e-6);

    box_state_mark_recv(&st, BOX_RECV_POS, 12345);
    assert(st.pos_at_ms == 12345);

    box_state_apply_pos(&st, true, NULL);
    assert(!st.pos.valid);

    box_state_set_say(&st, "你好");
    assert(strcmp(st.say_text, "你好") == 0);
    assert(st.say_seq == 1);
    box_state_set_say(&st, "再见");
    assert(st.say_seq == 2);

    box_state_clear_stations(&st);
    assert(st.near_count == 0);

    box_state_set_usb(&st, true);
    assert(st.usb_connected);
    box_state_set_usb(&st, true);
    assert(st.usb_connected);
}

static void test_snapshot(void) {
    box_state_t st;
    box_state_init(&st);
    box_app_t app;
    memset(&app, 0, sizeof(app));
    app.present = true;
    app.unread = 3;
    box_state_apply_app(&st, &app);
    const uint32_t version = st.version;

    box_state_t copy;
    box_state_snapshot(&st, &copy);
    assert(copy.app.present);
    assert(copy.app.unread == 3);
    assert(copy.version == version);

    // 快照之后写入不应影响已拿到的副本。
    app.unread = 9;
    box_state_apply_app(&st, &app);
    assert(copy.app.unread == 3);
    assert(st.app.unread == 9);
    assert(st.version > version);
}

int main(void) {
    test_app_effects();
    test_tel_merge();
    test_near_round();
    test_events_ring();
    test_pos_and_say();
    test_snapshot();
    puts("test_box_state: PASS");
    return 0;
}

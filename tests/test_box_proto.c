// tests/test_box_proto.c
// 行协议主机测试：命令解析、回行、错误语义、分帧与边界。
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../main/box_proto.h"
#include "../main/box_ui_strings.h"

#define CAP_MAX 128

typedef struct {
    char keys[24][24];
    char values[24][64];
    int count;
} fake_store_t;

static bool fake_load(void *ctx, const char *key, char *out, size_t out_size) {
    fake_store_t *store = (fake_store_t *)ctx;
    for (int i = 0; i < store->count; i++) {
        if (strcmp(store->keys[i], key) == 0) {
            snprintf(out, out_size, "%s", store->values[i]);
            return true;
        }
    }
    return false;
}

static bool fake_save(void *ctx, const char *key, const char *value) {
    fake_store_t *store = (fake_store_t *)ctx;
    for (int i = 0; i < store->count; i++) {
        if (strcmp(store->keys[i], key) == 0) {
            snprintf(store->values[i], sizeof(store->values[i]), "%s", value);
            return true;
        }
    }
    if (store->count >= 24) return false;
    snprintf(store->keys[store->count], sizeof(store->keys[0]), "%s", key);
    snprintf(store->values[store->count], sizeof(store->values[0]), "%s", value);
    store->count++;
    return true;
}

typedef struct {
    char lines[CAP_MAX][BOX_TX_LINE_MAX + 1];
    int count;
} capture_t;

typedef struct {
    capture_t cap;  // 必须是首成员：write 回调从 ctx 取它
    box_cfg_t cfg;
    box_state_t state;
    box_proto_t proto;
    fake_store_t store;
    box_cfg_store_t backend;
    int reboots;
    int clears;
    int self_tests;
    int beeps;
    char say[BOX_SAY_TEXT_MAX];
    char cfg_changed[24];
} fixture_t;

static void cap_write(void *ctx, const char *line) {
    capture_t *cap = &((fixture_t *)ctx)->cap;
    if (cap->count < CAP_MAX) {
        snprintf(cap->lines[cap->count], sizeof(cap->lines[0]), "%s", line);
        cap->count++;
    }
}

static void on_say(void *ctx, const char *text) {
    fixture_t *f = (fixture_t *)ctx;
    snprintf(f->say, sizeof(f->say), "%s", text);
}

static void on_reboot(void *ctx) { ((fixture_t *)ctx)->reboots++; }
static void on_clear(void *ctx) { ((fixture_t *)ctx)->clears++; }
static void on_self_test(void *ctx) { ((fixture_t *)ctx)->self_tests++; }
static void on_beep(void *ctx) { ((fixture_t *)ctx)->beeps++; }

static void on_cfg_changed(void *ctx, const char *key) {
    fixture_t *f = (fixture_t *)ctx;
    snprintf(f->cfg_changed, sizeof(f->cfg_changed), "%s", key);
}

static void fixture_init(fixture_t *f) {
    memset(f, 0, sizeof(*f));
    box_cfg_defaults(&f->cfg);
    box_state_init(&f->state);
    f->backend.load = fake_load;
    f->backend.save = fake_save;
    f->backend.ctx = &f->store;
    box_proto_init(&f->proto, &f->cfg, &f->backend, &f->state);
    box_proto_io_t io = {
        .write = cap_write,
        .cfg_changed = on_cfg_changed,
        .say = on_say,
        .reboot = on_reboot,
        .clear = on_clear,
        .self_test = on_self_test,
        .beep = on_beep,
        .ctx = f,
    };
    box_proto_set_io(&f->proto, &io);
    box_proto_set_now(&f->proto, 5000);
}

static void feed(fixture_t *f, const char *text) {
    box_proto_feed(&f->proto, (const uint8_t *)text, strlen(text));
}

static int count_prefix(const capture_t *cap, const char *prefix) {
    int count = 0;
    const size_t len = strlen(prefix);
    for (int i = 0; i < cap->count; i++) {
        if (strncmp(cap->lines[i], prefix, len) == 0) count++;
    }
    return count;
}

static bool has_line(const capture_t *cap, const char *line) {
    for (int i = 0; i < cap->count; i++) {
        if (strcmp(cap->lines[i], line) == 0) return true;
    }
    return false;
}

static void test_cfg_readback(void) {
    fixture_t f;
    fixture_init(&f);
    feed(&f, "CFG\n");
    assert(f.cap.count == 13);
    assert(strcmp(f.cap.lines[0], "CFG call=BG7LZQ") == 0);
    assert(strcmp(f.cap.lines[1], "CFG ssid=9") == 0);
    assert(strcmp(f.cap.lines[10], "CFG page_evt=1") == 0);
    assert(strcmp(f.cap.lines[11], "CFG ble=1") == 0);
    assert(strcmp(f.cap.lines[12], "CFG radar=0") == 0);
    assert(count_prefix(&f.cap, "CFG ") == 13);
    assert(box_state_event_at(&f.state, 0) != NULL);

    // CRLF、空行、大小写：手机端固定发 `CFG\n`，但这些都不该打破回读。
    fixture_init(&f);
    feed(&f, "\r\ncfg\r\n\r\nCFG?\r\n");
    assert(f.cap.count == 26);
}

static void test_cfg_set(void) {
    fixture_t f;
    fixture_init(&f);
    feed(&f, "CFG bright=55\n");
    assert(has_line(&f.cap, "OK"));
    assert(has_line(&f.cap, "EVT CFG bright"));
    assert(f.cfg.bright == 55);
    assert(strcmp(f.cfg_changed, "bright") == 0);
    assert(f.state.cfg_count == 1);
    // 单键保存：只有 bright 一条（不是整表写回）。
    assert(f.store.count == 1);
    assert(strcmp(f.store.keys[0], "bright") == 0);

    // 未知键与非法值：手机端会把这两行记成错误，所以必须如实回。
    f.cap.count = 0;
    feed(&f, "CFG foo=1\n");
    assert(has_line(&f.cap, "unknown key foo"));
    assert(f.state.err_count == 1);

    f.cap.count = 0;
    feed(&f, "CFG ssid=99\n");
    assert(has_line(&f.cap, "EVT ERR bad-value ssid"));
    assert(f.cfg.ssid == 9);
    assert(f.state.err_count == 2);

    f.cap.count = 0;
    feed(&f, "CFG bright\n");
    assert(has_line(&f.cap, "usage: CFG [<key>=<value>]"));

    // 值里带空格：name 允许（"APRS 屏"），首尾空白被裁掉。
    f.cap.count = 0;
    feed(&f, "CFG name=  APRS 屏  \n");
    assert(has_line(&f.cap, "OK"));
    assert(strcmp(f.cfg.name, "APRS 屏") == 0);

    // 非法 UTF-8：整值拒绝，不写半截。
    f.cap.count = 0;
    feed(&f, "CFG name=AB\xFF\n");
    assert(has_line(&f.cap, "EVT ERR bad-value name"));
}

static void test_pos(void) {
    fixture_t f;
    fixture_init(&f);
    feed(&f, "POS 22.54310 114.05790 12.0 0.00 0\n");
    assert(f.cap.count == 0);  // 数据行不回执
    assert(f.state.pos.valid);
    assert(fabs(f.state.pos.lat - 22.54310) < 1e-6);
    assert(fabs(f.state.pos.lon - 114.05790) < 1e-6);
    assert(f.state.pos.has_alt && fabs(f.state.pos.alt_m - 12.0f) < 0.01f);
    assert(f.state.pos.has_spd);
    assert(f.state.pos.has_crs);
    assert(f.state.pos_at_ms == 5000);

    // 两个参数就够：中间项不跳过，后续字段一律当"没有"。
    feed(&f, "POS 22.5 114.1\n");
    assert(f.state.pos.has_alt == false);
    assert(f.state.pos.has_spd == false);

    // 缺经度 / 非法数字 / 越界：回 EVT ERR（用户可见失败）。
    f.cap.count = 0;
    feed(&f, "POS 22.5\n");
    assert(has_line(&f.cap, "EVT ERR bad-value pos"));
    f.cap.count = 0;
    feed(&f, "POS abc 114.1\n");
    assert(has_line(&f.cap, "EVT ERR bad-value pos"));
    f.cap.count = 0;
    feed(&f, "POS 91 114.1\n");
    assert(has_line(&f.cap, "EVT ERR bad-value pos"));

    feed(&f, "POS OFF\n");
    assert(!f.state.pos.valid);
    feed(&f, "pos off\n");
    assert(!f.state.pos.valid);
}

static void test_app(void) {
    fixture_t f;
    fixture_init(&f);
    feed(&f, "APP 0.0 0 -1 1 0 3\n");
    assert(f.cap.count == 0);
    assert(f.state.app.present);
    assert(f.state.app.fix);
    assert(!f.state.app.is_up);
    assert(f.state.app.unread == 3);
    assert(f.state.app.has_spd);
    assert(!f.state.app.has_alt);
    assert(f.state.app_at_ms == 5000);

    // 未读增长 → 事件 + 提示音（cfg.beep=1）。
    feed(&f, "APP 0.0 0 -1 1 0 5\n");
    assert(f.beeps == 1);
    const box_event_t *evt = box_state_event_at(&f.state, 0);
    assert(evt != NULL && strcmp(evt->kind, "MSG") == 0);

    // 定位丢失 → FIX 事件。
    feed(&f, "APP 0.0 0 -1 0 0 5\n");
    evt = box_state_event_at(&f.state, 0);
    assert(evt != NULL && strcmp(evt->kind, "FIX") == 0);

    // 字段不足：整行忽略，不能把旧状态改坏。
    feed(&f, "APP 1 2 3\n");
    assert(f.state.app.fix == false);
    assert(f.state.app.unread == 5);
}

static void test_tel(void) {
    fixture_t f;
    fixture_init(&f);
    feed(&f,
         "TEL hr=72 bat=86 trip=1.2 odo=35.4 next=120 ival=300 step=3210 "
         "acc=8 guard=1\n");
    assert(f.cap.count == 0);
    assert(f.state.tel.mask == 0x1FFu);
    assert(f.state.tel.hr == 72);
    assert(f.state.tel.bat == 86);
    assert(fabs(f.state.tel.trip_km - 1.2f) < 0.01f);
    assert(fabs(f.state.tel.odo_km - 35.4f) < 0.01f);
    assert(f.state.tel.next_s == 120);
    assert(f.state.tel.ival_s == 300);
    assert(f.state.tel.step == 3210);
    assert(fabs(f.state.tel.acc_m - 8.0f) < 0.01f);
    assert(f.state.tel.guard == 1);

    // 未知键忽略 + 空值不发（"hr=" 不能被当成 0）。
    feed(&f, "TEL foo=1 hr= bat=90 next=-1\n");
    assert(f.state.tel.hr == 72);
    assert(f.state.tel.bat == 90);
    assert(f.state.tel.next_s == -1);
    assert((f.state.tel.mask & BOX_TEL_NEXT) != 0);
}

static void test_near(void) {
    fixture_t f;
    fixture_init(&f);
    feed(&f, "NEAR 2 1 BG7LZQ-9 340 90 12 山下 移动\n");
    assert(f.cap.count == 0);
    assert(f.state.near_count == 0);
    feed(&f, "NEAR 2 2 BH7XXX 850 210 45\n");
    assert(f.state.near_count == 2);
    assert(strcmp(f.state.near[0].call, "BG7LZQ-9") == 0);
    assert(strcmp(f.state.near[0].comment, "山下 移动") == 0);
    assert(f.state.near[0].dist_m == 340);
    assert(f.state.near[1].brg_deg == 210);

    // 空列表清空。
    feed(&f, "NEAR 0\n");
    assert(f.state.near_count == 0);

    // 单条整轮。
    feed(&f, "NEAR 1 1 BA1XX 0 -1 -1\n");
    assert(f.state.near_count == 1);
    assert(strcmp(f.state.near[0].call, "BA1XX") == 0);
    assert(f.state.near[0].dist_m == 0);
    assert(f.state.near[0].brg_deg == -1);

    // 下标越界的垃圾行不能写坏列表。
    feed(&f, "NEAR 3 9 X 1 1 1\n");
    assert(f.state.near_count == 1);
}

static void test_actions(void) {
    fixture_t f;
    fixture_init(&f);

    feed(&f, "SAY 你好 世界\n");
    assert(has_line(&f.cap, "OK"));
    assert(strcmp(f.say, "你好 世界") == 0);
    assert(strcmp(f.state.say_text, "你好 世界") == 0);
    assert(f.state.say_seq == 1);

    f.cap.count = 0;
    feed(&f, "BEACON\n");
    assert(has_line(&f.cap, "EVT ERR no-radio"));
    assert(f.state.err_count == 1);
    f.cap.count = 0;
    feed(&f, "STATUS\nNET\n");
    assert(has_line(&f.cap, "EVT ERR no-radio"));
    assert(f.state.err_count == 3);

    f.cap.count = 0;
    feed(&f, "TEST\n");
    assert(has_line(&f.cap, "selftest OK"));
    assert(f.self_tests == 1);

    f.cap.count = 0;
    feed(&f, "CLEAR\n");
    assert(has_line(&f.cap, "OK"));
    assert(f.clears == 1);

    f.cap.count = 0;
    feed(&f, "REBOOT\n");
    assert(has_line(&f.cap, "OK"));
    assert(f.reboots == 1);

    f.cap.count = 0;
    feed(&f, "FOO bar\n");
    assert(has_line(&f.cap, "unknown FOO"));
    assert(f.state.err_count == 4);
}

static void test_framing(void) {
    fixture_t f;
    fixture_init(&f);
    // 逐字节喂：断行前不能提前处理。
    feed(&f, "CF");
    assert(f.cap.count == 0);
    feed(&f, "G\n");
    assert(f.cap.count == 13);

    // 超长行整行丢弃，不能把前半段当命令执行。
    f.cap.count = 0;
    char long_line[BOX_RX_LINE_MAX + 40];
    memset(long_line, 'A', sizeof(long_line) - 1);
    long_line[sizeof(long_line) - 1] = '\0';
    feed(&f, long_line);
    feed(&f, "\n");
    assert(f.cap.count == 0);
    assert(f.proto.dropped_long == 1);
    // 丢弃后必须能重新同步。
    feed(&f, "CFG\n");
    assert(f.cap.count == 13);

    // SAY 文本里的 \r 也能断行（协议：\n 或 \r 都断行）。
    f.cap.count = 0;
    feed(&f, "SAY a\rSAY b\r");
    assert(f.cap.count == 2);
    assert(has_line(&f.cap, "OK"));
}

static void test_boot_banner(void) {
    fixture_t f;
    fixture_init(&f);
    box_proto_emit_boot(&f.proto);
    assert(f.cap.count == 1);
    assert(strncmp(f.cap.lines[0], "[boot] APRSlocusBOX ", 20) == 0);
}

int main(void) {
    test_cfg_readback();
    test_cfg_set();
    test_pos();
    test_app();
    test_tel();
    test_near();
    test_actions();
    test_framing();
    test_boot_banner();
    puts("test_box_proto: PASS");
    return 0;
}

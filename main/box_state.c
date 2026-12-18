// main/box_state.c
// 运行时状态实现。所有公开写入口都在内部加同一把锁（若注入了钩子）。
#include "box_state.h"

#include <stdio.h>
#include <string.h>

#include "box_utf8.h"

static box_state_lock_fn s_lock;
static box_state_lock_fn s_unlock;

void box_state_set_lock(box_state_lock_fn lock, box_state_lock_fn unlock) {
    s_lock = lock;
    s_unlock = unlock;
}

static void state_lock(void) {
    if (s_lock != NULL) s_lock();
}

static void state_unlock(void) {
    if (s_unlock != NULL) s_unlock();
}

void box_state_init(box_state_t *state) {
    if (state == NULL) return;
    memset(state, 0, sizeof(*state));
}

void box_state_snapshot(const box_state_t *state, box_state_t *dst) {
    if (state == NULL || dst == NULL) return;
    state_lock();
    memcpy(dst, state, sizeof(*state));
    state_unlock();
}

static void touch_locked(box_state_t *state) { state->version++; }

box_app_effect_t box_state_apply_app(box_state_t *state, const box_app_t *app) {
    box_app_effect_t effect = {0};
    if (state == NULL || app == NULL) return effect;
    state_lock();
    effect.first = !state->app.present;
    if (state->app.present && app->unread > state->app.unread) {
        effect.unread_added = app->unread - state->app.unread;
    }
    if (state->app.present && state->app.fix != app->fix) {
        effect.fix_transition = app->fix ? 1 : -1;
    }
    state->app = *app;
    state->app.present = true;
    touch_locked(state);
    state_unlock();
    return effect;
}

void box_state_apply_pos(box_state_t *state, bool off, const box_pos_t *pos) {
    if (state == NULL) return;
    state_lock();
    if (off || pos == NULL) {
        memset(&state->pos, 0, sizeof(state->pos));
    } else {
        state->pos = *pos;
        state->pos.valid = true;
    }
    touch_locked(state);
    state_unlock();
}

void box_state_apply_tel(box_state_t *state, const box_tel_t *update) {
    if (state == NULL || update == NULL) return;
    state_lock();
    const uint32_t m = update->mask;
    if (m & BOX_TEL_HR) {
        state->tel.hr = update->hr;
        state->tel.mask |= BOX_TEL_HR;
    }
    if (m & BOX_TEL_BAT) {
        state->tel.bat = update->bat;
        state->tel.mask |= BOX_TEL_BAT;
    }
    if (m & BOX_TEL_NEXT) {
        state->tel.next_s = update->next_s;
        state->tel.mask |= BOX_TEL_NEXT;
    }
    if (m & BOX_TEL_IVAL) {
        state->tel.ival_s = update->ival_s;
        state->tel.mask |= BOX_TEL_IVAL;
    }
    if (m & BOX_TEL_STEP) {
        state->tel.step = update->step;
        state->tel.mask |= BOX_TEL_STEP;
    }
    if (m & BOX_TEL_TRIP) {
        state->tel.trip_km = update->trip_km;
        state->tel.mask |= BOX_TEL_TRIP;
    }
    if (m & BOX_TEL_ODO) {
        state->tel.odo_km = update->odo_km;
        state->tel.mask |= BOX_TEL_ODO;
    }
    if (m & BOX_TEL_ACC) {
        state->tel.acc_m = update->acc_m;
        state->tel.mask |= BOX_TEL_ACC;
    }
    if (m & BOX_TEL_GUARD) {
        state->tel.guard = update->guard;
        state->tel.mask |= BOX_TEL_GUARD;
    }
    touch_locked(state);
    state_unlock();
}

void box_state_mark_tel_next(box_state_t *state, uint32_t now_ms) {
    if (state == NULL) return;
    state_lock();
    state->tel_next_at_ms = now_ms;
    touch_locked(state);
    state_unlock();
}

void box_state_apply_near_begin(box_state_t *state, int total) {
    if (state == NULL) return;
    state_lock();
    if (total <= 0) {
        state->near_total = 0;
        state->near_received = 0;
        state->near_count = 0;
        state->near_update_count++;
    } else {
        if (total > 255) total = 255;
        state->near_total = (uint8_t)total;
        state->near_received = 0;
        memset(state->near_next, 0, sizeof(state->near_next));
    }
    touch_locked(state);
    state_unlock();
}

void box_state_apply_near_row(box_state_t *state, int total, int idx,
                              const box_station_t *row) {
    if (state == NULL || row == NULL) return;
    if (total <= 0 || idx <= 0) {
        box_state_apply_near_begin(state, 0);
        return;
    }
    if (total > 255) total = 255;
    if (idx > total) return;
    state_lock();
    // 新一轮（总条数变了）就重开一轮：旧行不能和新行混在一起。
    if ((uint8_t)total != state->near_total) {
        state->near_total = (uint8_t)total;
        state->near_received = 0;
        memset(state->near_next, 0, sizeof(state->near_next));
    }
    if (idx <= BOX_NEAR_MAX) {
        state->near_next[idx - 1] = *row;
        if (state->near_received < (uint8_t)idx) {
            state->near_received = (uint8_t)idx;
        }
    }
    // 固件只在收到 idx == total 时提交整轮：半截列表一闪而过，
    // 看起来像"台站突然少了一半"。
    if (idx == total) {
        memset(state->near, 0, sizeof(state->near));
        const int stored = total > BOX_NEAR_MAX ? BOX_NEAR_MAX : total;
        memcpy(state->near, state->near_next,
               sizeof(box_station_t) * (size_t)stored);
        state->near_count = (uint8_t)stored;
        state->near_update_count++;
        state->near_total = 0;
        state->near_received = 0;
    }
    touch_locked(state);
    state_unlock();
}

void box_state_add_event(box_state_t *state, const char *kind, const char *text,
                         uint32_t now_s) {
    if (state == NULL) return;
    state_lock();
    box_event_t *slot = &state->evt[state->evt_head];
    memset(slot, 0, sizeof(*slot));
    if (kind != NULL) {
        box_utf8_truncate(kind, sizeof(slot->kind) - 1, slot->kind,
                          sizeof(slot->kind));
    }
    if (text != NULL) {
        box_utf8_truncate(text, sizeof(slot->text) - 1, slot->text,
                          sizeof(slot->text));
    }
    slot->at_s = now_s;
    state->evt_head = (uint8_t)((state->evt_head + 1) % BOX_EVENT_MAX);
    if (state->evt_count < BOX_EVENT_MAX) state->evt_count++;
    touch_locked(state);
    state_unlock();
}

const box_event_t *box_state_event_at(const box_state_t *state, size_t index) {
    if (state == NULL || index >= state->evt_count) return NULL;
    const size_t newest = state->evt_head + BOX_EVENT_MAX - 1;
    const size_t slot = (newest + BOX_EVENT_MAX - index) % BOX_EVENT_MAX;
    return &state->evt[slot];
}

void box_state_set_say(box_state_t *state, const char *text) {
    if (state == NULL) return;
    state_lock();
    if (text == NULL) {
        state->say_text[0] = '\0';
    } else {
        box_utf8_truncate(text, sizeof(state->say_text) - 1, state->say_text,
                          sizeof(state->say_text));
    }
    state->say_seq++;
    touch_locked(state);
    state_unlock();
}

void box_state_note_command(box_state_t *state) {
    if (state == NULL) return;
    state_lock();
    state->cmd_count++;
    touch_locked(state);
    state_unlock();
}

void box_state_note_line(box_state_t *state, uint32_t now_ms) {
    if (state == NULL) return;
    state_lock();
    state->line_count++;
    state->last_rx_ms = now_ms;
    touch_locked(state);
    state_unlock();
}

void box_state_mark_recv(box_state_t *state, box_recv_kind_t kind,
                         uint32_t now_ms) {
    if (state == NULL) return;
    state_lock();
    switch (kind) {
        case BOX_RECV_POS:
            state->pos_at_ms = now_ms;
            break;
        case BOX_RECV_APP:
            state->app_at_ms = now_ms;
            break;
        case BOX_RECV_TEL:
            state->tel_at_ms = now_ms;
            break;
        case BOX_RECV_NEAR:
            state->near_at_ms = now_ms;
            break;
        default:
            break;
    }
    touch_locked(state);
    state_unlock();
}

void box_state_note_error(box_state_t *state) {
    if (state == NULL) return;
    state_lock();
    state->err_count++;
    touch_locked(state);
    state_unlock();
}

void box_state_note_cfg_change(box_state_t *state) {
    if (state == NULL) return;
    state_lock();
    state->cfg_count++;
    touch_locked(state);
    state_unlock();
}

void box_state_clear_stations(box_state_t *state) {
    if (state == NULL) return;
    state_lock();
    state->near_count = 0;
    state->near_total = 0;
    state->near_received = 0;
    memset(state->near, 0, sizeof(state->near));
    memset(state->near_next, 0, sizeof(state->near_next));
    touch_locked(state);
    state_unlock();
}

void box_state_set_usb(box_state_t *state, bool connected) {
    if (state == NULL) return;
    state_lock();
    if (state->usb_connected != connected) {
        state->usb_connected = connected;
        touch_locked(state);
    }
    state_unlock();
}

void box_state_set_ble(box_state_t *state, bool connected) {
    if (state == NULL) return;
    state_lock();
    if (state->ble_connected != connected) {
        state->ble_connected = connected;
        touch_locked(state);
    }
    state_unlock();
}

void box_state_touch(box_state_t *state) {
    if (state == NULL) return;
    state_lock();
    touch_locked(state);
    state_unlock();
}

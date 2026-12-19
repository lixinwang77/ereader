#include "input_fsm.h"

#include <string.h>

void key_fsm_reset(key_fsm_t *k)
{
    memset(k, 0, sizeof(*k));
}

input_evt_type_t key_fsm_step(key_fsm_t *k, bool raw, int64_t t, const key_fsm_cfg_t *cfg,
                              bool repeat)
{
    if (raw != k->raw_last) {
        k->raw_last = raw;
        k->raw_since = t;
    }
    bool settled = (t - k->raw_since) >= cfg->debounce_ms;

    if (settled && raw != k->down) {
        if (raw) {
            k->down = true;
            k->long_fired = false;
            k->down_ms = k->raw_since; /* hold time counts from the first edge */
            k->last_repeat_ms = k->raw_since;
        } else {
            bool was_long = k->long_fired;
            k->down = false;
            k->long_fired = false;
            return was_long ? INPUT_EVT_NONE : INPUT_EVT_SHORT;
        }
    }

    if (k->down) {
        if (!k->long_fired && (t - k->down_ms) >= cfg->long_ms) {
            k->long_fired = true;
            k->last_repeat_ms = t;
            return INPUT_EVT_LONG;
        }
        if (repeat && k->long_fired && (t - k->last_repeat_ms) >= cfg->repeat_ms) {
            k->last_repeat_ms = t;
            return INPUT_EVT_REPEAT;
        }
    }
    return INPUT_EVT_NONE;
}

void key_fsm_inject_down(key_fsm_t *k, int64_t t0)
{
    k->raw_last = true;
    k->raw_since = t0;
    k->down = true;
    k->long_fired = false;
    k->down_ms = t0;
    k->last_repeat_ms = t0;
}

bool key_fsm_busy(const key_fsm_t *k)
{
    return k->down || k->raw_last;
}

void evq_init(input_evq_t *q)
{
    memset(q, 0, sizeof(*q));
}

static input_event_t *evq_at(input_evq_t *q, int i)
{
    return &q->buf[(q->head + i) % INPUT_QUEUE_LEN];
}

bool evq_push(input_evq_t *q, input_event_t ev)
{
    if (ev.type == INPUT_EVT_NONE) {
        return false;
    }
    if (ev.type == INPUT_EVT_REPEAT) {
        for (int i = 0; i < q->count; i++) {
            const input_event_t *e = evq_at(q, i);
            if (e->type == INPUT_EVT_REPEAT && e->key == ev.key) {
                return false;
            }
        }
    }
    if (q->count >= INPUT_QUEUE_LEN) {
        return false;
    }
    *evq_at(q, q->count) = ev;
    q->count++;
    return true;
}

bool evq_pop(input_evq_t *q, input_event_t *out)
{
    if (q->count == 0) {
        return false;
    }
    *out = q->buf[q->head];
    q->head = (uint8_t)((q->head + 1) % INPUT_QUEUE_LEN);
    q->count--;
    return true;
}

void evq_drop_repeats(input_evq_t *q, input_key_t key)
{
    int keep = 0;
    input_event_t tmp[INPUT_QUEUE_LEN];
    for (int i = 0; i < q->count; i++) {
        const input_event_t *e = evq_at(q, i);
        if (!(e->type == INPUT_EVT_REPEAT && e->key == key)) {
            tmp[keep++] = *e;
        }
    }
    q->head = 0;
    q->count = (uint8_t)keep;
    memcpy(q->buf, tmp, sizeof(tmp[0]) * (size_t)keep);
}

int input_sample_tick(key_fsm_t keys[INPUT_KEY_COUNT], const bool raw[INPUT_KEY_COUNT],
                      int64_t t, const key_fsm_cfg_t *cfg, input_evq_t *q)
{
    int dropped = 0;
    for (int i = 0; i < INPUT_KEY_COUNT; i++) {
        key_fsm_t *k = &keys[i];
        input_evt_type_t type = key_fsm_step(k, raw[i], t, cfg, i == INPUT_KEY_NEXT);
        if (type != INPUT_EVT_NONE) {
            input_event_t ev = {.key = (input_key_t)i, .type = type};
            if (!evq_push(q, ev) && type != INPUT_EVT_REPEAT) {
                dropped++;
            }
        }
        if (!k->down) {
            evq_drop_repeats(q, (input_key_t)i); /* let go: stop turning */
        }
    }
    return dropped;
}

#pragma once
/*
 * Key state machine and event queue behind input.c. Plain C with no ESP-IDF
 * calls so the host tests in test_host/ can drive it with made-up times.
 */

#include <stdbool.h>
#include <stdint.h>

#include "input.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int long_ms;     /* held this long → LONG */
    int repeat_ms;   /* after LONG, REPEAT every repeat_ms (repeat keys only) */
    int debounce_ms; /* a level must stay this long before it counts */
} key_fsm_cfg_t;

typedef struct {
    bool raw_last;       /* last sampled level (true = pressed) */
    int64_t raw_since;   /* when raw_last was first seen */
    bool down;           /* debounced state */
    bool long_fired;     /* LONG already sent for this press */
    int64_t down_ms;     /* when the press started (first edge) */
    int64_t last_repeat_ms;
} key_fsm_t;

void key_fsm_reset(key_fsm_t *k);

/**
 * Feed one sample taken at time `t` (ms). Returns the event this sample
 * completes, or INPUT_EVT_NONE. SHORT fires on release of a press that never
 * reached LONG; a press only has to stay down for debounce_ms to count.
 */
input_evt_type_t key_fsm_step(key_fsm_t *k, bool raw, int64_t t, const key_fsm_cfg_t *cfg,
                              bool repeat);

/** Key pressed since `t0` (wake key): SHORT on release, LONG if still held. */
void key_fsm_inject_down(key_fsm_t *k, int64_t t0);

/** True while the key is down or its level has changed but not yet settled. */
bool key_fsm_busy(const key_fsm_t *k);

#define INPUT_QUEUE_LEN 8

/*
 * Events waiting for the app loop. Presses made while a page refresh blocks the
 * loop wait here instead of being missed. At most one REPEAT per key waits at a
 * time, so holding NEXT through a slow refresh turns one page per refresh and
 * stops when the key is let go.
 */
typedef struct {
    input_event_t buf[INPUT_QUEUE_LEN];
    uint8_t head;
    uint8_t count;
} input_evq_t;

void evq_init(input_evq_t *q);
/** False when the event was dropped (queue full, or a REPEAT already waits). */
bool evq_push(input_evq_t *q, input_event_t ev);
bool evq_pop(input_evq_t *q, input_event_t *out);
/** Remove waiting REPEATs of `key` (it was let go). */
void evq_drop_repeats(input_evq_t *q, input_key_t key);

/**
 * One timer tick: feed each key's sample (raw[INPUT_KEY_COUNT], true = pressed)
 * to its state machine and queue the events. NEXT repeats while held; a key
 * that is let go loses its waiting REPEATs. Returns how many SHORT/LONG events
 * did not fit in the queue.
 */
int input_sample_tick(key_fsm_t keys[INPUT_KEY_COUNT], const bool raw[INPUT_KEY_COUNT],
                      int64_t t, const key_fsm_cfg_t *cfg, input_evq_t *q);

#ifdef __cplusplus
}
#endif

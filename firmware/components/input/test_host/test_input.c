/*
 * Host unit tests for components/input: debouncing, short / long / repeat,
 * the wake key, and the event queue that keeps presses made while the app
 * loop is busy with a page refresh.
 *
 *   make -C firmware/components/input/test_host
 *
 * Time is simulated in 1 ms steps. The "device" samples every 5 ms like the
 * firmware's key timer; the "app loop" polls every 20 ms and, after taking an
 * event, is blocked for `busy_ms` (a page refresh).
 */
#include <stdio.h>
#include <string.h>

#include "input_fsm.h"

static int g_checks, g_failed;
static const char *g_test;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        g_checks++;                                                                                \
        if (!(cond)) {                                                                             \
            g_failed++;                                                                            \
            fprintf(stderr, "%s:%d [%s] CHECK(%s) failed\n", __FILE__, __LINE__, g_test, #cond);   \
        }                                                                                          \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do {                                                                                           \
        long long _a = (long long)(a), _b = (long long)(b);                                        \
        g_checks++;                                                                                \
        if (_a != _b) {                                                                            \
            g_failed++;                                                                            \
            fprintf(stderr, "%s:%d [%s] %s == %lld, expected %lld\n", __FILE__, __LINE__, g_test,  \
                    #a, _a, _b);                                                                   \
        }                                                                                          \
    } while (0)

/* Same values as input_config_defaults() with the default Kconfig. */
static const key_fsm_cfg_t CFG = {.long_ms = 500, .repeat_ms = 350, .debounce_ms = 20};

#define SAMPLE_MS 5
#define POLL_MS 20

/* Key `key` reads pressed during [from, to). A bouncy press is several spans. */
typedef struct {
    input_key_t key;
    int from, to;
} span_t;

typedef struct {
    input_event_t ev[64];
    int at[64]; /* time the app loop got it */
    int n;
    int dropped;
} result_t;

static bool level(const span_t *s, int ns, int key, int t)
{
    for (int i = 0; i < ns; i++) {
        if ((int)s[i].key == key && t >= s[i].from && t < s[i].to) {
            return true;
        }
    }
    return false;
}

/* `inject_key` >= 0: that key woke the device and is replayed at t = 0. */
static void run(const span_t *s, int ns, int t_end, int busy_ms, int inject_key, result_t *r)
{
    key_fsm_t keys[INPUT_KEY_COUNT];
    input_evq_t q;
    for (int i = 0; i < INPUT_KEY_COUNT; i++) {
        key_fsm_reset(&keys[i]);
    }
    evq_init(&q);
    if (inject_key >= 0) {
        key_fsm_inject_down(&keys[inject_key], 0);
    }
    memset(r, 0, sizeof(*r));
    int busy_until = 0;
    for (int t = 1; t <= t_end; t++) {
        if (t % SAMPLE_MS == 0) {
            bool raw[INPUT_KEY_COUNT];
            for (int k = 0; k < INPUT_KEY_COUNT; k++) {
                raw[k] = level(s, ns, k, t);
            }
            r->dropped += input_sample_tick(keys, raw, t, &CFG, &q);
        }
        if (t >= busy_until && t % POLL_MS == 0) {
            input_event_t ev;
            if (evq_pop(&q, &ev) && r->n < 64) {
                r->ev[r->n] = ev;
                r->at[r->n] = t;
                r->n++;
                busy_until = t + busy_ms;
            }
        }
    }
}

static int count(const result_t *r, input_key_t key, input_evt_type_t type)
{
    int c = 0;
    for (int i = 0; i < r->n; i++) {
        c += (r->ev[i].key == key && r->ev[i].type == type);
    }
    return c;
}

/* The firmware before this fix, for comparison: the app loop itself read the
 * pins every 20 ms and dropped releases measured under 30 ms. */
static int old_loop_shorts(const span_t *s, int ns, int t_end, int busy_ms, input_key_t key)
{
    bool down = false;
    int down_ms = 0, shorts = 0, next_poll = POLL_MS;
    for (int t = 1; t <= t_end; t++) {
        if (t < next_poll) {
            continue;
        }
        next_poll = t + POLL_MS;
        bool p = level(s, ns, key, t);
        if (p && !down) {
            down = true;
            down_ms = t;
        } else if (!p && down) {
            down = false;
            if (t - down_ms >= 30) {
                shorts++;
                next_poll = t + busy_ms; /* the page refresh blocks the loop */
            }
        }
    }
    return shorts;
}

static void test_quick_tap(void)
{
    g_test = "quick_tap";
    /* 35 ms tap that falls between two old 20 ms polls in a bad phase. */
    const span_t s[] = {{INPUT_KEY_NEXT, 103, 138}};
    result_t r;
    run(s, 1, 1000, 0, -1, &r);
    CHECK_EQ(r.n, 1);
    CHECK_EQ(r.ev[0].key, INPUT_KEY_NEXT);
    CHECK_EQ(r.ev[0].type, INPUT_EVT_SHORT);
    CHECK_EQ(old_loop_shorts(s, 1, 1000, 0, INPUT_KEY_NEXT), 0); /* the old loop lost it */
}

static void test_bounce_is_one_press(void)
{
    g_test = "bounce_is_one_press";
    /* Contact bounce on press and on release around an 80 ms press. */
    const span_t s[] = {
        {INPUT_KEY_PREV, 100, 102}, {INPUT_KEY_PREV, 104, 107}, {INPUT_KEY_PREV, 109, 190},
        {INPUT_KEY_PREV, 193, 195}, {INPUT_KEY_PREV, 198, 199},
    };
    result_t r;
    run(s, 5, 1000, 0, -1, &r);
    CHECK_EQ(r.n, 1);
    CHECK_EQ(count(&r, INPUT_KEY_PREV, INPUT_EVT_SHORT), 1);
}

static void test_glitch_ignored(void)
{
    g_test = "glitch_ignored";
    const span_t s[] = {{INPUT_KEY_OK, 200, 212}};
    result_t r;
    run(s, 1, 1000, 0, -1, &r);
    CHECK_EQ(r.n, 0);
}

static void test_long_press(void)
{
    g_test = "long_press";
    const span_t s[] = {{INPUT_KEY_OK, 100, 900}};
    result_t r;
    run(s, 1, 1500, 0, -1, &r);
    CHECK_EQ(r.n, 1);
    CHECK_EQ(r.ev[0].type, INPUT_EVT_LONG);
    /* LONG comes about long_ms after the press, not after the release. */
    CHECK(r.at[0] >= 600 && r.at[0] <= 640);
}

static void test_tap_during_refresh_is_kept(void)
{
    g_test = "tap_during_refresh_is_kept";
    /* Three taps; the second lands in the middle of the 700 ms refresh the
     * first one started, the third during the second refresh. */
    const span_t s[] = {
        {INPUT_KEY_NEXT, 100, 160}, {INPUT_KEY_NEXT, 450, 510}, {INPUT_KEY_NEXT, 1000, 1060},
    };
    result_t r;
    run(s, 3, 4000, 700, -1, &r);
    CHECK_EQ(count(&r, INPUT_KEY_NEXT, INPUT_EVT_SHORT), 3);
    CHECK_EQ(r.n, 3);
    /* The old loop lost the tap made during the refresh. */
    CHECK_EQ(old_loop_shorts(s, 3, 4000, 700, INPUT_KEY_NEXT), 2);
}

static void test_other_key_during_refresh(void)
{
    g_test = "other_key_during_refresh";
    /* Page turn, then OK (open the menu) pressed while the page refreshes. */
    const span_t s[] = {{INPUT_KEY_NEXT, 100, 160}, {INPUT_KEY_OK, 400, 470}};
    result_t r;
    run(s, 2, 3000, 700, -1, &r);
    CHECK_EQ(r.n, 2);
    CHECK_EQ(r.ev[0].key, INPUT_KEY_NEXT);
    CHECK_EQ(r.ev[1].key, INPUT_KEY_OK);
    CHECK_EQ(r.ev[1].type, INPUT_EVT_SHORT);
}

static void test_hold_next_stops_on_release(void)
{
    g_test = "hold_next_stops_on_release";
    /* Hold NEXT 3 s while each page takes 700 ms: about one page per refresh,
     * and nothing more once the key is let go. */
    const span_t s[] = {{INPUT_KEY_NEXT, 100, 3100}};
    result_t r;
    run(s, 1, 8000, 700, -1, &r);
    CHECK_EQ(count(&r, INPUT_KEY_NEXT, INPUT_EVT_LONG), 1);
    CHECK_EQ(count(&r, INPUT_KEY_NEXT, INPUT_EVT_SHORT), 0);
    int reps = count(&r, INPUT_KEY_NEXT, INPUT_EVT_REPEAT);
    CHECK(reps >= 2 && reps <= 4);
    CHECK(r.at[r.n - 1] <= 3100 + 20); /* last turn started before the release */
}

static void test_hold_next_fast_screen(void)
{
    g_test = "hold_next_fast_screen";
    /* No refresh delay: LONG at 500 ms, then REPEAT every 350 ms. */
    const span_t s[] = {{INPUT_KEY_NEXT, 0, 1600}};
    result_t r;
    run(s, 1, 2500, 0, -1, &r);
    CHECK_EQ(count(&r, INPUT_KEY_NEXT, INPUT_EVT_LONG), 1);
    CHECK_EQ(count(&r, INPUT_KEY_NEXT, INPUT_EVT_REPEAT), 3); /* ~850, 1200, 1550 */
}

static void test_prev_does_not_repeat(void)
{
    g_test = "prev_does_not_repeat";
    const span_t s[] = {{INPUT_KEY_PREV, 0, 2000}};
    result_t r;
    run(s, 1, 2500, 0, -1, &r);
    CHECK_EQ(r.n, 1);
    CHECK_EQ(r.ev[0].type, INPUT_EVT_LONG);
}

static void test_wake_key(void)
{
    g_test = "wake_key";
    result_t r;
    /* Woke on NEXT, already released when sampling starts: one SHORT. */
    run(NULL, 0, 500, 0, INPUT_KEY_NEXT, &r);
    CHECK_EQ(r.n, 1);
    CHECK_EQ(r.ev[0].key, INPUT_KEY_NEXT);
    CHECK_EQ(r.ev[0].type, INPUT_EVT_SHORT);

    /* Woke on POWER, still held past long_ms: LONG, no SHORT on release. */
    const span_t s[] = {{INPUT_KEY_POWER, 0, 800}};
    run(s, 1, 1500, 0, INPUT_KEY_POWER, &r);
    CHECK_EQ(r.n, 1);
    CHECK_EQ(r.ev[0].key, INPUT_KEY_POWER);
    CHECK_EQ(r.ev[0].type, INPUT_EVT_LONG);
}

static void test_queue_limits(void)
{
    g_test = "queue_limits";
    input_evq_t q;
    evq_init(&q);
    for (int i = 0; i < INPUT_QUEUE_LEN; i++) {
        CHECK(evq_push(&q, (input_event_t){INPUT_KEY_NEXT, INPUT_EVT_SHORT}));
    }
    CHECK(!evq_push(&q, (input_event_t){INPUT_KEY_PREV, INPUT_EVT_SHORT}));
    CHECK_EQ(q.count, INPUT_QUEUE_LEN);

    evq_init(&q);
    CHECK(evq_push(&q, (input_event_t){INPUT_KEY_NEXT, INPUT_EVT_REPEAT}));
    CHECK(!evq_push(&q, (input_event_t){INPUT_KEY_NEXT, INPUT_EVT_REPEAT}));
    CHECK(evq_push(&q, (input_event_t){INPUT_KEY_OK, INPUT_EVT_SHORT}));
    evq_drop_repeats(&q, INPUT_KEY_NEXT);
    CHECK_EQ(q.count, 1);
    input_event_t ev;
    CHECK(evq_pop(&q, &ev));
    CHECK_EQ(ev.key, INPUT_KEY_OK);
    CHECK(!evq_pop(&q, &ev));

    /* Wrap-around keeps order. */
    evq_init(&q);
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < 5; i++) {
            CHECK(evq_push(&q, (input_event_t){(input_key_t)(i % INPUT_KEY_COUNT), INPUT_EVT_SHORT}));
        }
        for (int i = 0; i < 5; i++) {
            CHECK(evq_pop(&q, &ev));
            CHECK_EQ(ev.key, i % INPUT_KEY_COUNT);
        }
    }

    /* Ten taps; the first starts a 2 s refresh, eight of the other nine wait
     * for it and the last is reported as dropped. */
    span_t s[10];
    for (int i = 0; i < 10; i++) {
        s[i] = (span_t){INPUT_KEY_NEXT, 200 + i * 100, 250 + i * 100};
    }
    result_t r;
    run(s, 10, 20000, 2000, -1, &r);
    CHECK_EQ(r.dropped, 1);
    CHECK_EQ(r.n, 1 + INPUT_QUEUE_LEN);
}

int main(void)
{
    test_quick_tap();
    test_bounce_is_one_press();
    test_glitch_ignored();
    test_long_press();
    test_tap_during_refresh_is_kept();
    test_other_key_during_refresh();
    test_hold_next_stops_on_release();
    test_hold_next_fast_screen();
    test_prev_does_not_repeat();
    test_wake_key();
    test_queue_limits();
    printf("input tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

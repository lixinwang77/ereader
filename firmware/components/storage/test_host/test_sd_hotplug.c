/*
 * microSD hot-plug state machine (sd_hotplug.c) against a simulated card slot,
 * stepped every 20 ms like the firmware main loop:
 *   make -C firmware/components/storage/test_host
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "sd_hotplug.h"

#define STEP_MS 20

static int s_failures;

#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            fprintf(stderr, "  FAIL %s:%d: ", __FILE__, __LINE__);         \
            fprintf(stderr, __VA_ARGS__);                                  \
            fprintf(stderr, "\n");                                         \
            s_failures++;                                                  \
        }                                                                  \
    } while (0)

/* ---- simulated slot ---- */

typedef struct {
    bool has_cd;
    int cd_in_level;      /* level the real switch gives with a card in */
    bool cd_stuck;        /* switch broken: always reads cd_in_level */
    int cfg_present;      /* Kconfig guess passed to sd_hp_init */
    bool contact;         /* card pins touch the slot */
    bool cd_in;           /* switch sees a card */
    int64_t contact_since;
    int settle_ms;        /* card answers this long after contact */
    bool initialized;     /* card was initialised (mounted) since it got power */
    int bounce_left_ms;   /* CD chatter after an insert */
    /* firmware side */
    sd_hp_t hp;
    bool mounted;
    int64_t now;
    int mount_attempts;
    int checks;
    int removed_events;
    int inserted_events;
} slot_t;

static int cd_level(slot_t *s)
{
    if (!s->has_cd) {
        return 0;
    }
    if (s->cd_stuck) {
        return s->cd_in_level;
    }
    bool in = s->cd_in;
    if (s->bounce_left_ms > 0 && ((s->bounce_left_ms / 30) & 1)) {
        in = !in;
    }
    return in ? s->cd_in_level : !s->cd_in_level;
}

static bool card_ready(const slot_t *s)
{
    return s->contact && s->now - s->contact_since >= s->settle_ms;
}

static void boot(slot_t *s)
{
    sd_hp_init(&s->hp, s->has_cd, cd_level(s), s->cfg_present, s->now);
    bool ok = card_ready(s);
    s->initialized = ok;
    s->mounted = ok;
    sd_hp_mount_result(&s->hp, s->now, ok);
}

static void step(slot_t *s)
{
    sd_hp_action_t a = sd_hp_step(&s->hp, s->now, cd_level(s), s->mounted);
    if (a == SD_HP_CHECK) {
        s->checks++;
        if (!(s->mounted && s->contact && s->initialized)) {
            sd_hp_card_lost(&s->hp, s->now);
            s->mounted = false; /* storage_sd_commit() unmounts */
            s->removed_events++;
        }
    } else if (a == SD_HP_MOUNT) {
        s->mount_attempts++;
        bool ok = card_ready(s);
        if (ok) {
            s->initialized = true;
            s->mounted = true;
            s->inserted_events++;
        }
        sd_hp_mount_result(&s->hp, s->now, ok);
    }
    s->now += STEP_MS;
    if (s->bounce_left_ms > 0) {
        s->bounce_left_ms -= STEP_MS;
    }
}

static void run_ms(slot_t *s, int ms)
{
    for (int t = 0; t < ms; t += STEP_MS) {
        step(s);
    }
}

/* Run until `mounted == want` or `limit_ms`; returns ms taken, -1 on timeout. */
static int run_until(slot_t *s, bool want, int limit_ms)
{
    for (int t = 0; t <= limit_ms; t += STEP_MS) {
        if (s->mounted == want) {
            return t;
        }
        step(s);
    }
    return -1;
}

static void pull(slot_t *s)
{
    s->contact = false;
    s->cd_in = false;
    s->initialized = false; /* card loses power */
}

static void push(slot_t *s, int bounce_ms)
{
    s->contact = true;
    s->cd_in = true;
    s->contact_since = s->now;
    s->bounce_left_ms = bounce_ms;
}

static slot_t new_slot(bool has_cd, int cd_in_level, int cfg_present, bool card)
{
    slot_t s = {
        .has_cd = has_cd,
        .cd_in_level = cd_in_level,
        .cfg_present = cfg_present,
        .now = 1000,
        .settle_ms = 0,
    };
    if (card) {
        s.contact = s.cd_in = true;
        s.contact_since = 0;
    }
    return s;
}

/* ---- tests ---- */

static void test_cd_pull_and_reinsert(int cd_in_level, int cfg_present)
{
    printf("pull and reinsert (CD reads %d with a card, Kconfig guess %d)\n", cd_in_level,
           cfg_present);
    slot_t s = new_slot(true, cd_in_level, cfg_present, true);
    boot(&s);
    CHECK(s.mounted, "boot mount");
    CHECK(s.hp.learned && s.hp.present_level == cd_in_level, "learned level %d",
          s.hp.present_level);
    run_ms(&s, 10000);
    CHECK(s.mounted, "still mounted after 10 s");

    pull(&s);
    int t = run_until(&s, false, 5000);
    CHECK(t >= 0 && t <= SD_HP_DEBOUNCE_MS + 3 * STEP_MS, "removal seen after %d ms", t);
    CHECK(s.removed_events == 1, "removed events %d", s.removed_events);

    int before = s.mount_attempts;
    run_ms(&s, 5 * 60 * 1000);
    CHECK(s.mount_attempts == before, "%d mount attempts with the slot empty",
          s.mount_attempts - before);

    s.settle_ms = 100;
    push(&s, 0);
    t = run_until(&s, true, 5000);
    CHECK(t >= 0 && t <= SD_HP_DEBOUNCE_MS + SD_HP_QUICK_MS + 3 * STEP_MS,
          "remount after %d ms", t);
    CHECK(s.inserted_events == 1, "inserted events %d", s.inserted_events);
    run_ms(&s, 30000);
    CHECK(s.mounted && s.removed_events == 1, "stays mounted");
}

static void test_bouncy_slow_insert(void)
{
    printf("insert with CD chatter, card answers after 1.2 s\n");
    slot_t s = new_slot(true, 0, 0, true);
    boot(&s);
    pull(&s);
    run_until(&s, false, 5000);
    run_ms(&s, 3000);
    s.settle_ms = 1200;
    push(&s, 200);
    int t = run_until(&s, true, 10000);
    CHECK(t >= 0 && t <= 3500, "remount after %d ms", t);
}

static void test_boot_without_card(int cd_in_level, int cfg_present)
{
    printf("boot without a card (CD reads %d with a card, Kconfig guess %d)\n", cd_in_level,
           cfg_present);
    slot_t s = new_slot(true, cd_in_level, cfg_present, false);
    boot(&s);
    CHECK(!s.mounted, "nothing mounted");
    run_ms(&s, 5 * 60 * 1000);
    if (cd_in_level == cfg_present) {
        CHECK(s.mount_attempts == 0, "%d attempts with the slot empty", s.mount_attempts);
    } else {
        /* Wrong guess: backoff tries, at most about once a minute after the first few. */
        CHECK(s.mount_attempts <= 10, "%d attempts in 5 min", s.mount_attempts);
    }
    push(&s, 0);
    int t = run_until(&s, true, 5000);
    CHECK(t >= 0 && t <= SD_HP_DEBOUNCE_MS + 3 * STEP_MS, "mount after %d ms", t);
    CHECK(s.hp.present_level == cd_in_level, "learned %d", s.hp.present_level);

    pull(&s);
    t = run_until(&s, false, 5000);
    CHECK(t >= 0 && t <= SD_HP_DEBOUNCE_MS + 3 * STEP_MS, "removal after %d ms", t);
    int before = s.mount_attempts;
    run_ms(&s, 5 * 60 * 1000);
    CHECK(s.mount_attempts == before, "%d attempts after learning", s.mount_attempts - before);
}

static void test_no_cd_pin(bool stuck_switch)
{
    printf("%s\n", stuck_switch ? "CD switch stuck at 'card in'" : "no CD pin");
    slot_t s = new_slot(stuck_switch, 0, 0, true);
    s.cd_stuck = stuck_switch;
    boot(&s);
    CHECK(s.mounted, "boot mount");
    run_ms(&s, 7000);
    pull(&s);
    int t = run_until(&s, false, 5000);
    CHECK(t >= 0 && t <= SD_HP_CHECK_MS + 2 * STEP_MS, "removal after %d ms", t);
    int before = s.mount_attempts;
    run_ms(&s, 10 * 60 * 1000);
    int tries = s.mount_attempts - before;
    CHECK(tries >= 5 && tries <= 16, "%d attempts in 10 min empty", tries);
    push(&s, 0);
    t = run_until(&s, true, 70000);
    CHECK(t >= 0 && t <= SD_HP_BACKOFF_MAX_MS + STEP_MS, "remount after %d ms", t);
    /* Backoff starts again from the minimum after a mount. */
    pull(&s);
    run_until(&s, false, 5000);
    run_ms(&s, 2000);
    push(&s, 0);
    t = run_until(&s, true, 70000);
    CHECK(t >= 0 && t <= SD_HP_BACKOFF_MIN_MS + 4 * STEP_MS, "second remount after %d ms", t);
}

static void test_quick_swap(void)
{
    printf("card pulled and pushed back within the debounce\n");
    slot_t s = new_slot(true, 0, 0, true);
    boot(&s);
    run_ms(&s, 3000);
    pull(&s);
    run_ms(&s, 100); /* shorter than the debounce: CD never reports the card out */
    push(&s, 0);
    int t = run_until(&s, false, 5000);
    CHECK(t >= 0 && t <= SD_HP_CHECK_MS + 2 * STEP_MS, "re-init needed, seen after %d ms", t);
    t = run_until(&s, true, 5000);
    CHECK(t >= 0 && t <= SD_HP_QUICK_MS + 2 * STEP_MS, "remount after %d ms", t);
}

static void test_contacts_part_late(void)
{
    printf("CD opens 400 ms before the card pins part\n");
    slot_t s = new_slot(true, 0, 0, true);
    boot(&s);
    run_ms(&s, 3000);
    s.cd_in = false; /* switch first, pins still touching */
    run_ms(&s, 400);
    CHECK(s.mounted, "card still answers");
    s.contact = false;
    s.initialized = false;
    int t = run_until(&s, false, 5000);
    CHECK(t >= 0 && t <= SD_HP_GONE_CHECK_MS + 2 * STEP_MS, "removal after %d ms", t);
}

static void test_periodic_check_rate(void)
{
    printf("card checks while mounted\n");
    slot_t s = new_slot(true, 0, 0, true);
    boot(&s);
    run_ms(&s, 60000);
    CHECK(s.checks >= 28 && s.checks <= 31, "%d checks in 60 s", s.checks);
    CHECK(s.mount_attempts == 0, "no mount attempts while mounted");
}

int main(void)
{
    test_cd_pull_and_reinsert(0, 0);
    test_cd_pull_and_reinsert(1, 0);
    test_cd_pull_and_reinsert(0, 1);
    test_bouncy_slow_insert();
    test_boot_without_card(0, 0);
    test_boot_without_card(1, 0);
    test_no_cd_pin(false);
    test_no_cd_pin(true);
    test_quick_swap();
    test_contacts_part_late();
    test_periodic_check_rate();
    if (s_failures) {
        printf("%d FAILED\n", s_failures);
        return 1;
    }
    printf("all sd_hotplug tests passed\n");
    return 0;
}

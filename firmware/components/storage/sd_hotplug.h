#pragma once
/*
 * microSD hot-plug decisions, kept free of ESP-IDF so the host tests can drive them
 * (test_host/test_sd_hotplug.c). storage.c samples the card-detect pin, asks
 * sd_hp_step() what to do, does it (CMD13 status check or a mount attempt) and reports
 * back with sd_hp_mount_result() / sd_hp_card_lost().
 *
 * - Card-detect (CD) pin: an edge is accepted after it has been stable SD_HP_DEBOUNCE_MS.
 *   Either edge triggers work, so a CD pin wired the other way round still works: an
 *   edge while mounted checks the card, an edge while unmounted tries to mount it.
 * - Which level means "card in" comes from Kconfig and is replaced by the level seen
 *   at the first successful mount.
 * - While mounted the card is checked every SD_HP_CHECK_MS (catches removal without a
 *   working CD pin), and every SD_HP_GONE_CHECK_MS while CD says the card is out.
 * - While unmounted and CD says out: no mount attempts until the next edge. Otherwise
 *   (CD says in, or no CD pin) attempts back off from SD_HP_BACKOFF_MIN_MS to
 *   SD_HP_BACKOFF_MAX_MS. After an edge a few quick retries cover a card that is still
 *   being pushed in.
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SD_HP_DEBOUNCE_MS     250
#define SD_HP_CHECK_MS        2000
#define SD_HP_GONE_CHECK_MS   250
#define SD_HP_QUICK_TRIES     3   /* retries after the first attempt following an edge */
#define SD_HP_QUICK_MS        700
#define SD_HP_BACKOFF_MIN_MS  5000
#define SD_HP_BACKOFF_MAX_MS  60000
#define SD_HP_NEVER           INT64_MAX

typedef enum {
    SD_HP_NONE = 0,
    SD_HP_CHECK, /* mounted: ask the card for its status (CMD13) */
    SD_HP_MOUNT, /* unmounted: try to mount */
} sd_hp_action_t;

typedef struct {
    bool has_cd;
    int present_level; /* CD level meaning "card in" */
    bool learned;      /* present_level was seen at a successful mount */
    int raw;           /* last CD sample */
    int stable;        /* debounced CD level */
    int64_t raw_since;
    int64_t next_check;
    int64_t next_mount;
    uint32_t backoff_ms;
    int quick_left;
} sd_hp_t;

/** `level_now` is ignored without a CD pin. The caller mounts next and reports it. */
void sd_hp_init(sd_hp_t *s, bool has_cd, int level_now, int present_level, int64_t now_ms);

/** Call often (every main-loop pass). `level` is ignored without a CD pin. */
sd_hp_action_t sd_hp_step(sd_hp_t *s, int64_t now_ms, int level, bool mounted);

/** After an SD_HP_MOUNT attempt (and after the boot-time mount). */
void sd_hp_mount_result(sd_hp_t *s, int64_t now_ms, bool ok);

/** After an SD_HP_CHECK that failed: the card is gone and gets unmounted. If CD still
 * says a card is in, a remount is tried soon. */
void sd_hp_card_lost(sd_hp_t *s, int64_t now_ms);

/** CD says the card is out (always false without a CD pin). */
bool sd_hp_cd_says_out(const sd_hp_t *s);

#ifdef __cplusplus
}
#endif

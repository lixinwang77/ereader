/* microSD hot-plug decisions; see sd_hotplug.h. No ESP-IDF calls here. */
#include "sd_hotplug.h"

#include <string.h>

void sd_hp_init(sd_hp_t *s, bool has_cd, int level_now, int present_level, int64_t now_ms)
{
    memset(s, 0, sizeof(*s));
    s->has_cd = has_cd;
    s->present_level = present_level ? 1 : 0;
    s->raw = s->stable = has_cd ? (level_now ? 1 : 0) : 0;
    s->raw_since = now_ms;
    s->next_check = now_ms + SD_HP_CHECK_MS;
    s->next_mount = now_ms;
    s->backoff_ms = SD_HP_BACKOFF_MIN_MS;
}

bool sd_hp_cd_says_out(const sd_hp_t *s)
{
    return s->has_cd && s->stable != s->present_level;
}

/* No quick retries left: wait for an edge when CD says out, else back off. */
static void schedule_backoff(sd_hp_t *s, int64_t now_ms)
{
    s->quick_left = 0;
    if (sd_hp_cd_says_out(s)) {
        s->next_mount = SD_HP_NEVER;
        return;
    }
    s->next_mount = now_ms + s->backoff_ms;
    s->backoff_ms *= 2;
    if (s->backoff_ms > SD_HP_BACKOFF_MAX_MS) {
        s->backoff_ms = SD_HP_BACKOFF_MAX_MS;
    }
}

sd_hp_action_t sd_hp_step(sd_hp_t *s, int64_t now_ms, int level, bool mounted)
{
    bool edge = false;
    if (s->has_cd) {
        level = level ? 1 : 0;
        if (level != s->raw) {
            s->raw = level;
            s->raw_since = now_ms;
        } else if (s->raw != s->stable && now_ms - s->raw_since >= SD_HP_DEBOUNCE_MS) {
            s->stable = s->raw;
            edge = true;
        }
    }

    if (mounted) {
        if (edge || now_ms >= s->next_check) {
            /* CD says out but the card still answered (contacts not yet apart):
             * look again soon instead of in SD_HP_CHECK_MS. */
            s->next_check = now_ms + (sd_hp_cd_says_out(s) ? SD_HP_GONE_CHECK_MS : SD_HP_CHECK_MS);
            return SD_HP_CHECK;
        }
        return SD_HP_NONE;
    }

    if (edge) {
        s->backoff_ms = SD_HP_BACKOFF_MIN_MS;
        if (!s->learned || !sd_hp_cd_says_out(s)) {
            /* Unsure which level is "in" until the first mount: try on either edge. */
            s->quick_left = SD_HP_QUICK_TRIES;
            s->next_mount = now_ms;
        } else {
            s->quick_left = 0;
            s->next_mount = SD_HP_NEVER;
        }
    }
    if (now_ms >= s->next_mount) {
        return SD_HP_MOUNT;
    }
    return SD_HP_NONE;
}

void sd_hp_mount_result(sd_hp_t *s, int64_t now_ms, bool ok)
{
    if (ok) {
        if (s->has_cd) {
            s->present_level = s->stable;
            s->learned = true;
        }
        s->quick_left = 0;
        s->backoff_ms = SD_HP_BACKOFF_MIN_MS;
        s->next_mount = SD_HP_NEVER;
        s->next_check = now_ms + SD_HP_CHECK_MS;
        return;
    }
    if (s->quick_left > 0) {
        s->quick_left--;
        s->next_mount = now_ms + SD_HP_QUICK_MS;
        return;
    }
    schedule_backoff(s, now_ms);
}

void sd_hp_card_lost(sd_hp_t *s, int64_t now_ms)
{
    s->backoff_ms = SD_HP_BACKOFF_MIN_MS;
    if (s->has_cd && !sd_hp_cd_says_out(s)) {
        /* CD says a card is in: pulled and pushed back between two looks (it needs a
         * fresh init), or a different card. Remount soon. */
        s->quick_left = SD_HP_QUICK_TRIES - 1;
        s->next_mount = now_ms + SD_HP_QUICK_MS;
        return;
    }
    schedule_backoff(s, now_ms);
}

#include "module_link.h"

#include "module_config.h"

#define MODULE_LINK_FIRST_WINDOW_US (1200ULL * 1000ULL)
#define MODULE_LINK_WINDOW_US       (600ULL * 1000ULL)
#define MODULE_LINK_PROBE_PING_US   (25ULL * 1000ULL)
#define MODULE_LINK_LOCK_FRAMES     2u
#define MODULE_LINK_LOSS_US         (3000ULL * 1000ULL)

/* ELRS first so a stock module keeps its boot behaviour; TBS follows. */
static const module_link_candidate_t s_candidates[] = {
#if ELRS_HELPER_ENABLE_ELRS
    {3750000, true,  CRSF_MODULE_FAMILY_ELRS},
#endif
#if ELRS_HELPER_ENABLE_TBS
    { 400000, false, CRSF_MODULE_FAMILY_TBS},
    { 400000, true,  CRSF_MODULE_FAMILY_TBS},
    { 115200, false, CRSF_MODULE_FAMILY_TBS},
    { 115200, true,  CRSF_MODULE_FAMILY_TBS},
#endif
};

static const size_t s_candidate_count =
    sizeof(s_candidates) / sizeof(s_candidates[0]);

size_t module_link_candidate_count(void)
{
    return s_candidate_count;
}

const module_link_candidate_t *module_link_candidate_at(size_t index)
{
    return index < s_candidate_count ? &s_candidates[index] : NULL;
}

const module_link_candidate_t *module_link_current(const module_link_state_t *st)
{
    return st ? module_link_candidate_at(st->candidate_index) : NULL;
}

int module_link_probe_ping_burst(const module_link_state_t *st)
{
    const module_link_candidate_t *c = module_link_current(st);
    /* ELRS autobaud counts RX edges, so its candidate gets the burst. A TBS
     * module answers a ping at 400 kbaud in ~1 ms; one ping per 25 ms slot
     * leaves the line quiet for that reply instead of stepping on it. */
    if (c && c->family == CRSF_MODULE_FAMILY_ELRS) {
        return (int)MODULE_LINK_PROBE_PING_BURST;
    }
    return 1;
}

void module_link_init(module_link_state_t *st, uint64_t now_us)
{
    if (!st) {
        return;
    }
    st->candidate_index = 0;
    st->valid_frames = 0;
    st->locked = false;
    st->deadline_us = now_us + MODULE_LINK_FIRST_WINDOW_US;
    st->last_valid_us = now_us;
    st->next_ping_us = now_us;
}

void module_link_note_valid_frame(module_link_state_t *st, uint64_t now_us)
{
    if (!st) {
        return;
    }
    st->last_valid_us = now_us;
    if (!st->locked && st->valid_frames < 0xFFu) {
        st->valid_frames++;
    }
}

bool module_link_should_ping(const module_link_state_t *st, uint64_t now_us)
{
    return st && !st->locked && now_us >= st->next_ping_us;
}

void module_link_note_ping(module_link_state_t *st, uint64_t now_us)
{
    if (!st) {
        return;
    }
    st->next_ping_us = now_us + MODULE_LINK_PROBE_PING_US;
}

module_link_action_t module_link_tick(module_link_state_t *st, uint64_t now_us)
{
    if (!st || s_candidate_count == 0) {
        return MODULE_LINK_ACTION_NONE;
    }

    if (st->locked) {
        if (now_us - st->last_valid_us > MODULE_LINK_LOSS_US) {
            st->locked = false;
            st->valid_frames = 0;
            st->deadline_us = now_us + MODULE_LINK_WINDOW_US;
            st->next_ping_us = now_us;
            return MODULE_LINK_ACTION_RELOCK;
        }
        return MODULE_LINK_ACTION_NONE;
    }

    if (st->valid_frames >= MODULE_LINK_LOCK_FRAMES) {
        st->locked = true;
        return MODULE_LINK_ACTION_LOCK;
    }

    if (now_us >= st->deadline_us) {
        st->candidate_index =
            (uint8_t)((size_t)(st->candidate_index + 1) % s_candidate_count);
        st->valid_frames = 0;
        st->deadline_us = now_us + (st->candidate_index == 0
                                        ? MODULE_LINK_FIRST_WINDOW_US
                                        : MODULE_LINK_WINDOW_US);
        st->next_ping_us = now_us;
        return MODULE_LINK_ACTION_NEXT;
    }

    return MODULE_LINK_ACTION_NONE;
}

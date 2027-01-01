#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "module_family.h"

/* Pings the bridge sends back-to-back in one probe slot for the ELRS
 * candidate (the 3.75 Mbaud autobaud needs the edges). TBS candidates send a
 * single ping per slot so the module's slower reply is not collided with. */
#define MODULE_LINK_PROBE_PING_BURST 4

typedef struct {
    uint32_t baud;
    bool inverted;
    crsf_module_family_t family;
} module_link_candidate_t;

typedef enum {
    MODULE_LINK_ACTION_NONE = 0,
    MODULE_LINK_ACTION_LOCK,
    MODULE_LINK_ACTION_NEXT,
    MODULE_LINK_ACTION_RELOCK,
} module_link_action_t;

typedef struct {
    uint8_t candidate_index;
    uint8_t valid_frames;
    bool locked;
    uint64_t deadline_us;
    uint64_t last_valid_us;
    uint64_t next_ping_us;
} module_link_state_t;

size_t module_link_candidate_count(void);
const module_link_candidate_t *module_link_candidate_at(size_t index);

void module_link_init(module_link_state_t *st, uint64_t now_us);
void module_link_note_valid_frame(module_link_state_t *st, uint64_t now_us);
bool module_link_should_ping(const module_link_state_t *st, uint64_t now_us);
void module_link_note_ping(module_link_state_t *st, uint64_t now_us);
const module_link_candidate_t *module_link_current(const module_link_state_t *st);
/* Pings to send back-to-back in one probe slot on the current candidate. */
int module_link_probe_ping_burst(const module_link_state_t *st);
module_link_action_t module_link_tick(module_link_state_t *st, uint64_t now_us);

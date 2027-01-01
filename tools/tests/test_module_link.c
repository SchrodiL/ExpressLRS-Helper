#include "module_link.h"
#include "test_harness.h"

#define MS 1000ULL

void test_module_link(void)
{
    module_link_state_t st;

    /* Default Both: 3.75M inverted first, then four TBS combinations. */
    module_link_init(&st, 0);
    TEST_ASSERT(module_link_candidate_count() == 5);
    TEST_ASSERT(module_link_current(&st)->baud == 3750000UL);
    TEST_ASSERT(module_link_current(&st)->inverted);

    /* Probe ping cadence is 25 ms. */
    TEST_ASSERT(module_link_should_ping(&st, 0));
    module_link_note_ping(&st, 0);
    TEST_ASSERT(!module_link_should_ping(&st, 24 * MS));
    TEST_ASSERT(module_link_should_ping(&st, 25 * MS));

    /* First window 1200 ms, later windows 600 ms, then wrap. */
    TEST_ASSERT(module_link_tick(&st, 1199 * MS) == MODULE_LINK_ACTION_NONE);
    TEST_ASSERT(module_link_tick(&st, 1200 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_current(&st)->baud == 400000UL);
    TEST_ASSERT(!module_link_current(&st)->inverted);
    TEST_ASSERT(module_link_tick(&st, 1800 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_tick(&st, 2400 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_tick(&st, 3000 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_tick(&st, 3600 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_current(&st)->baud == 3750000UL);

    /* ELRS bursts pings so autobaud sees enough edges; TBS candidates send
     * one ping per slot so the slower reply is not stepped on. */
    TEST_ASSERT(module_link_probe_ping_burst(&st) == MODULE_LINK_PROBE_PING_BURST);
    TEST_ASSERT(module_link_probe_ping_burst(NULL) == 1);
    TEST_ASSERT(module_link_tick(&st, 4799 * MS) == MODULE_LINK_ACTION_NONE);
    TEST_ASSERT(module_link_tick(&st, 4800 * MS) == MODULE_LINK_ACTION_NEXT);
    TEST_ASSERT(module_link_current(&st)->family == CRSF_MODULE_FAMILY_TBS);
    TEST_ASSERT(module_link_probe_ping_burst(&st) == 1);

    /* Two valid frames lock the link; probing pings stop. */
    module_link_init(&st, 0);
    module_link_note_valid_frame(&st, 10 * MS);
    TEST_ASSERT(module_link_tick(&st, 11 * MS) == MODULE_LINK_ACTION_NONE);
    module_link_note_valid_frame(&st, 20 * MS);
    TEST_ASSERT(module_link_tick(&st, 21 * MS) == MODULE_LINK_ACTION_LOCK);
    TEST_ASSERT(!module_link_should_ping(&st, 22 * MS));

    /* Re-probe only after 3 s of silence. */
    TEST_ASSERT(module_link_tick(&st, 3020 * MS) == MODULE_LINK_ACTION_NONE);
    TEST_ASSERT(module_link_tick(&st, 3022 * MS) == MODULE_LINK_ACTION_RELOCK);
    TEST_ASSERT(module_link_should_ping(&st, 3022 * MS));
}

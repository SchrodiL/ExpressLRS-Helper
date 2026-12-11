#include "v2_anim.h"

#include "test_harness.h"

/*
 * Frame-index math only. v2_anim owns no buffer and the decode path is the
 * already-covered v2_image_decode_frame(), so there is nothing to fixture
 * here beyond the pure function.
 */
void test_anim(void)
{
    TEST_ASSERT(v2_anim_frame_for(0, 1000, 10) == 0);        /* fps 0 -> frame 0 */
    TEST_ASSERT(v2_anim_frame_for(100, 1000, 0) == 0);       /* no frames -> 0 */
    TEST_ASSERT(v2_anim_frame_for(100, 350, 10) == 3);       /* 10 fps, 350 ms */
    TEST_ASSERT(v2_anim_frame_for(100, 1000, 10) == 0);      /* wraps at 1 s */
    TEST_ASSERT(v2_anim_frame_for(100, 0xFFFFFFFFu, 10) < 10); /* no overflow */
    TEST_ASSERT(v2_anim_frame_for(0xFFFF, 0xFFFFFFFFu, 7) < 7);
    TEST_ASSERT(v2_anim_frame_for(100, 0, 10) == 0);
    TEST_ASSERT(v2_anim_frame_for(50, 600, 1) == 0);         /* single frame */
}

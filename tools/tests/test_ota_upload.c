/* Host tests for main/ota_upload.h (WiFi OTA upload loop decisions). */
#include "ota_upload.h"
#include "test_harness.h"

void test_ota_upload(void)
{
    /* Mid-body chunk: keep reading. */
    TEST_ASSERT(ota_recv_verdict(2048, 2048, 4096) == OTA_RECV_CONTINUE);
    /* Final chunk fills Content-Length exactly. */
    TEST_ASSERT(ota_recv_verdict(2048, 4096, 4096) == OTA_RECV_DONE);
    /* ESP-IDF httpd_req_recv returns 0 once Content-Length is drained:
       that is normal completion, not a truncated upload. */
    TEST_ASSERT(ota_recv_verdict(0, 4096, 4096) == OTA_RECV_DONE);
    /* Client closed early: r == 0 before Content-Length bytes arrived. */
    TEST_ASSERT(ota_recv_verdict(0, 2048, 4096) == OTA_RECV_SHORT);
    /* Socket error. */
    TEST_ASSERT(ota_recv_verdict(-1, 2048, 4096) == OTA_RECV_ERROR);
    /* Unknown length (Content-Length absent): 0 marks the end of the body. */
    TEST_ASSERT(ota_recv_verdict(1024, 1024, 0) == OTA_RECV_CONTINUE);
    TEST_ASSERT(ota_recv_verdict(0, 2048, 0) == OTA_RECV_DONE);
}

#pragma once

#include <stddef.h>

/* Outcome of one httpd_req_recv() in the WiFi OTA upload loop. */
typedef enum {
    OTA_RECV_CONTINUE = 0, /* more body bytes expected */
    OTA_RECV_DONE,         /* full Content-Length body received */
    OTA_RECV_SHORT,        /* peer closed before Content-Length was met */
    OTA_RECV_ERROR,        /* socket error */
} ota_recv_verdict_t;

/*
 * ESP-IDF's httpd_req_recv() returns 0 both at the normal end of the request
 * body (remaining_len drained) and when the peer closes the connection.
 * Compare bytes written so far with Content-Length to tell the two apart.
 * A zero Content-Length means the length is unknown; 0 then ends the body.
 */
static inline ota_recv_verdict_t ota_recv_verdict(int recv_result,
                                                  size_t written,
                                                  size_t content_len)
{
    if (recv_result > 0) {
        return (content_len > 0 && written >= content_len)
                   ? OTA_RECV_DONE
                   : OTA_RECV_CONTINUE;
    }
    if (recv_result == 0) {
        if (content_len > 0 && written < content_len) {
            return OTA_RECV_SHORT;
        }
        return OTA_RECV_DONE;
    }
    return OTA_RECV_ERROR;
}

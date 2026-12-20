#include "host_stubs.h"

/*
 * Recording stand-in for the panel pixel path. It clips nothing: the blit is
 * responsible for its own clipping, so tests can observe exactly what was
 * passed in. The last write and the total count are exposed through
 * host_stubs.h.
 */
v2_color_t g_last_px;
int g_last_x = -1;
int g_last_y = -1;
int g_px_writes;

void v2_display_pixel(int x, int y, v2_color_t color)
{
    g_px_writes++;
    g_last_x = x;
    g_last_y = y;
    g_last_px = color;
}

/*
 * Real firmware UI fragment compiled bare-metal to RV32IMC.
 *
 * Everything drawn below goes through the unmodified main/v2/v2_display.c
 * primitive code (which in turn calls main/v2/v2_font.c) and the real
 * main/v2/v2_theme.c default palette.  snprintf() from newlib formats the
 * status line to exercise the libc path the full UI relies on.
 */
#include <stdio.h>

#include "v2_display.h"
#include "v2_font.h"
#include "v2_theme.h"

int rv_fragment_main(void)
{
    v2_theme_init();
    const v2_color_t bg = v2_theme_color_bg();
    const v2_color_t accent = v2_theme_color_accent();
    const v2_color_t text = v2_theme_color_text();
    const v2_color_t dim = v2_theme_color_text_dim();

    v2_display_clear(bg);
    v2_display_fill(10, 10, 80, 16, accent);
    v2_display_rect(5, 5, 120, 40, text);
    v2_display_text(8, 50, "ELRS 240x135", 2, text);

    char status[48];
    snprintf(status, sizeof(status), "RV32IMC %dx%d", 240, 135);
    v2_display_text(8, 78, status, 1, dim);
    v2_display_text_center(96, "bare-metal UI fragment", 1, accent);
    v2_display_fill(200, 100, 30, 20, 0x1234);

    return 0;
}

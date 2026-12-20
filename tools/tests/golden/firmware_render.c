/*
 * Execute tools/tests/golden/script.txt through the REAL firmware drawing code
 * (main/v2/v2_display.c) and dump the 240x135 RGB565 framebuffer.
 *
 * The editor renderer runs the same script; the byte streams must be identical.
 * Any font-metric, layout or clipping drift shows up here.
 *
 * usage: firmware_render <script.txt> <out.rgb565>
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "v2_display.h"

/* Provided by v2_display.c only when built with -DV2_GOLDEN_TEST. */
extern const v2_color_t *v2_display_golden_fb(void);

#define MAX_LINE 256

static int parse_color(const char *s, v2_color_t *out)
{
    if (s == NULL) {
        return 0;
    }
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 0);
    if (end == s) {
        return 0;
    }
    *out = (v2_color_t)v;
    return 1;
}

/* Reads a quoted string, handling \" and \n. Returns the pointer past it. */
static const char *parse_string(const char *p, char *out, size_t cap)
{
    size_t n = 0;
    if (p == NULL || *p != '"') {
        return NULL;
    }
    p++;
    while (*p != '\0' && *p != '"') {
        if (*p == '\\' && p[1] != '\0') {
            p++;
            if (*p == 'n') {
                if (n + 1 < cap) out[n++] = '\n';
                p++;
                continue;
            }
            if (*p == '"' || *p == '\\') {
                if (n + 1 < cap) out[n++] = *p;
                p++;
                continue;
            }
        }
        if (n + 1 < cap) {
            out[n++] = *p;
        }
        p++;
    }
    if (*p == '"') {
        p++;
    }
    out[n < cap ? n : cap - 1] = '\0';
    return p;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: firmware_render <script.txt> <out.rgb565>\n");
        return 2;
    }

    FILE *in = fopen(argv[1], "rb");
    if (!in) {
        perror(argv[1]);
        return 2;
    }

    int applied = 0;
    char line[MAX_LINE];

    while (fgets(line, sizeof(line), in)) {
        char *p = line;
        while (*p != '\0' && isspace((unsigned char)*p)) {
            p++;
        }
        if (*p == '\0' || *p == '#') {
            continue;
        }

        char op[32] = {0};
        if (sscanf(p, "%31s", op) != 1) {
            continue;
        }
        p += strlen(op);
        while (*p != '\0' && isspace((unsigned char)*p)) {
            p++;
        }

        if (strcmp(op, "clear") == 0) {
            v2_color_t c;
            if (parse_color(p, &c)) { v2_display_clear(c); applied++; }
            continue;
        }
        if (strcmp(op, "fill") == 0) {
            int x, y, w, h; char cs[32];
            v2_color_t c;
            if (sscanf(p, "%d %d %d %d %31s", &x, &y, &w, &h, cs) == 5 &&
                parse_color(cs, &c)) {
                v2_display_fill(x, y, w, h, c); applied++;
            }
            continue;
        }
        if (strcmp(op, "hline") == 0) {
            int x, y, w; char cs[32]; v2_color_t c;
            if (sscanf(p, "%d %d %d %31s", &x, &y, &w, cs) == 4 &&
                parse_color(cs, &c)) {
                v2_display_hline(x, y, w, c); applied++;
            }
            continue;
        }
        if (strcmp(op, "vline") == 0) {
            int x, y, h; char cs[32]; v2_color_t c;
            if (sscanf(p, "%d %d %d %31s", &x, &y, &h, cs) == 4 &&
                parse_color(cs, &c)) {
                v2_display_vline(x, y, h, c); applied++;
            }
            continue;
        }
        if (strcmp(op, "rect") == 0) {
            int x, y, w, h; char cs[32]; v2_color_t c;
            if (sscanf(p, "%d %d %d %d %31s", &x, &y, &w, &h, cs) == 5 &&
                parse_color(cs, &c)) {
                v2_display_rect(x, y, w, h, c); applied++;
            }
            continue;
        }
        if (strcmp(op, "dash") == 0) {
            int x, y, w, dash, gap; char cs[32]; v2_color_t c;
            if (sscanf(p, "%d %d %d %d %d %31s", &x, &y, &w, &dash, &gap, cs) == 6 &&
                parse_color(cs, &c)) {
                v2_display_dashed_hline(x, y, w, dash, gap, c);
                applied++;
            }
            continue;
        }
        if (strcmp(op, "pixel") == 0) {
            int x, y; char cs[32]; v2_color_t c;
            if (sscanf(p, "%d %d %31s", &x, &y, cs) == 3 && parse_color(cs, &c)) {
                v2_display_pixel(x, y, c); applied++;
            }
            continue;
        }
        if (strcmp(op, "text") == 0) {
            char s[MAX_LINE];
            const char *rest = parse_string(p, s, sizeof(s));
            int x, y, sc; char cs[32]; v2_color_t c;
            if (rest && sscanf(rest, "%d %d %d %31s", &x, &y, &sc, cs) == 4 &&
                parse_color(cs, &c)) {
                v2_display_text(x, y, s, sc, c); applied++;
            }
            continue;
        }
        if (strcmp(op, "textright") == 0) {
            char s[MAX_LINE];
            const char *rest = parse_string(p, s, sizeof(s));
            int xr, y, sc; char cs[32]; v2_color_t c;
            if (rest && sscanf(rest, "%d %d %d %31s", &xr, &y, &sc, cs) == 4 &&
                parse_color(cs, &c)) {
                v2_display_text_right(xr, y, s, sc, c); applied++;
            }
            continue;
        }
        if (strcmp(op, "textcenter") == 0) {
            char s[MAX_LINE];
            const char *rest = parse_string(p, s, sizeof(s));
            int y, sc; char cs[32]; v2_color_t c;
            if (rest && sscanf(rest, "%d %d %31s", &y, &sc, cs) == 3 &&
                parse_color(cs, &c)) {
                v2_display_text_center(y, s, sc, c); applied++;
            }
            continue;
        }
        fprintf(stderr, "unknown op: %s\n", op);
    }
    fclose(in);

    FILE *out = fopen(argv[2], "wb");
    if (!out) {
        perror(argv[2]);
        return 2;
    }
    const v2_color_t *fb = v2_display_golden_fb();
    if (fb == NULL) {
        fprintf(stderr, "framebuffer accessor missing (build with -DV2_GOLDEN_TEST)\n");
        fclose(out);
        return 3;
    }
    size_t want = 240u * 135u;
    size_t n = fwrite(fb, sizeof(v2_color_t), want, out);
    fclose(out);
    printf("applied %d ops, wrote %zu/%zu pixels\n", applied, n, want);
    return n == want ? 0 : 1;
}

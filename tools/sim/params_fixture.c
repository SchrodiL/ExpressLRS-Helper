/*
 * A hand-written ELRS 3.x parameter tree, injected through the real CRSF
 * parameter cache so the UI's own name matching works exactly as it does on
 * hardware.
 *
 * The names below are not invented: they are the ones v2_ui.c matches on, taken
 * from the quick-page definition tables (s_qk_page0..5) and from
 * dashboard_scan()/refresh_rf_info(). If a name here does not match, that row
 * shows "--" - which is exactly the failure the fixture exists to prevent, so
 * every name is asserted by a test rather than trusted.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "crsf_params.h"

#define MODULE_ID 0xEE

/* Field ids are arbitrary but stable; only the names and types matter. */
typedef struct {
    uint8_t id;
    uint8_t type;
    const char *name;
    uint32_t value;
    int32_t min;
    int32_t max;
    const char *values;   /* ';'-separated for SELECT */
    const char *unit;
} sim_field_t;

/*
 * Values chosen to look like a live 2.4 GHz link at full power, so the screens
 * show something recognisable instead of placeholder text.
 */
static const sim_field_t s_fields[] = {
    /* --- page 0: RF link ------------------------------------------------- */
    { 1, PARAM_FIELD_SELECT, "TELEM RATIO", 0, 0, 0,
      "Off;1:128;1:64;1:32;1:16;1:8;1:4;1:2;Race", NULL },
    { 2, PARAM_FIELD_SELECT, "SWITCH MODE", 1, 0, 0,
      "Off;Wide;Hybrid", NULL },
    { 3, PARAM_FIELD_SELECT, "LINK MODE", 0, 0, 0,
      "Normal;MAVLink;Sport", NULL },

    /* --- page 1: RF power ------------------------------------------------ */
    { 4, PARAM_FIELD_SELECT, "MAX POWER", 4, 0, 0,
      "10;25;50;100;250;500;1000;2000", "mW" },
    { 5, PARAM_FIELD_SELECT, "DYNAMIC", 1, 0, 0,
      "Off;On;AUX9;AUX10", NULL },
    { 6, PARAM_FIELD_SELECT, "FAN THRESH", 45, 0, 0,
      "10;20;30;40;45;50;60;70", "C" },

    /* --- page 2: RF mode ------------------------------------------------- */
    /*
     * No "RF BAND" row here on purpose. refresh_rf_info() treats the presence of
     * that parameter as proof of a dual-band module and prints "D.B."; a 2.4 GHz
     * fixture should instead let it infer the band from PACKET RATE, which is
     * what the real module does.
     */
    { 8, PARAM_FIELD_SELECT, "PACKET RATE", 7, 0, 0,
      "25Hz;50Hz;100Hz;150Hz;200Hz;250Hz;500Hz;F500Hz;F1000Hz", NULL },
    { 9, PARAM_FIELD_SELECT, "ANTENNA MODE", 0, 0, 0,
      "Single;Ant Div;True Div;Gemini", NULL },

    /* --- page 3: VTX ----------------------------------------------------- */
    { 10, PARAM_FIELD_SELECT, "BAND/ENABLE", 0, 0, 0,
      "Off;A;B;E;F;R;LowRace", NULL },
    { 11, PARAM_FIELD_UINT8,  "CHANNEL", 1, 1, 8, NULL, NULL },
    { 12, PARAM_FIELD_SELECT, "PWR LVL", 2, 0, 0,
      "0;1;2;3", NULL },
    { 13, PARAM_FIELD_SELECT, "PITMODE", 0, 0, 0,
      "Off;On;AUX1", NULL },

    /* --- page 4: WiFi / BLE (all COMMAND, as the firmware expects) -------- */
    { 14, PARAM_FIELD_COMMAND, "ENABLE WIFI", 0, 0, 0, NULL, NULL },
    { 15, PARAM_FIELD_COMMAND, "ENABLE RX WIFI", 0, 0, 0, NULL, NULL },
    { 16, PARAM_FIELD_COMMAND, "ENABLE BACKPACK WIFI", 0, 0, 0, NULL, NULL },
    { 17, PARAM_FIELD_COMMAND, "ENABLE VRX WIFI", 0, 0, 0, NULL, NULL },
    { 18, PARAM_FIELD_COMMAND, "BLE JOYSTICK", 0, 0, 0, NULL, NULL },

    /* --- page 5: backpack ------------------------------------------------ */
    { 19, PARAM_FIELD_SELECT, "BACKPACK", 0, 0, 0, "Off;On", NULL },
    { 20, PARAM_FIELD_SELECT, "DVR REC", 0, 0, 0, "Off;On", NULL },
    { 21, PARAM_FIELD_SELECT, "DVR SRT DLY", 0, 0, 0, "0s;5s;10s;15s;20s", NULL },
    { 22, PARAM_FIELD_SELECT, "DVR STP DLY", 0, 0, 0, "0s;5s;10s;15s;20s", NULL },
    { 23, PARAM_FIELD_SELECT, "HT ENABLE", 0, 0, 0, "Off;On", NULL },
    { 24, PARAM_FIELD_SELECT, "HT START CHANNEL", 0, 0, 0,
      "1;2;3;4;5;6;7;8", NULL },
    { 25, PARAM_FIELD_SELECT, "TELEMETRY", 0, 0, 0,
      "Off;ESPNow;MAVLink;Sport", NULL },
    { 26, PARAM_FIELD_INFO,   "VERSION", 0, 0, 0, NULL, NULL },
    /* The Binding page's BIND action looks this command up by name. Keep id
     * 27 (the highest id) last: the CRSF cache marks the load complete as soon
     * as it sees field_id >= fields_count, so an earlier id 27 frame ended the
     * load before these Backpack fields were parsed and hid quick page 5. */
    { 27, PARAM_FIELD_COMMAND, "BIND", 0, 0, 0, NULL, NULL },
};

#define FIELD_COUNT ((uint8_t)(sizeof(s_fields) / sizeof(s_fields[0])))

/*
 * Build one 0x2B parameter-response frame, exactly as the module would send it,
 * and push it through crsf_params_handle_response(). Going through the real
 * parser is what makes this a fixture of the wire format rather than a
 * back-door write into the cache.
 *
 * Layout: [sync][len][type][dest][device_id][field_id][chunks_remain][parent]
 *         [type][name]\0 ... [tail]
 * The tail is type-dependent; only the fields the UI reads are filled in.
 */
static size_t build_field_frame(const sim_field_t *f, uint8_t *out)
{
    uint8_t *p = out;
    *p++ = 0xC8;          /* sync */
    uint8_t *len_at = p++;
    *p++ = CRSF_FRAMETYPE_PARAM_RESPONSE;
    *p++ = 0xC8;          /* dest: handset */
    *p++ = MODULE_ID;
    *p++ = f->id;
    *p++ = 0;             /* chunks_remain */
    *p++ = 0;             /* parent: root */

    const uint8_t type_byte = f->type & 0x7F;
    *p++ = type_byte;

    const size_t name_len = strlen(f->name);
    memcpy(p, f->name, name_len);
    p += name_len;
    *p++ = 0;

    switch (f->type) {
    case PARAM_FIELD_SELECT: {
        /* ELRS sends the option list as a NUL-terminated string, then the
         * current index as one byte. */
        const size_t vlen = f->values ? strlen(f->values) : 0;
        if (vlen) {
            memcpy(p, f->values, vlen);
            p += vlen;
        }
        *p++ = 0;
        *p++ = (uint8_t)f->value;
        break;
    }
    case PARAM_FIELD_UINT8:
        *p++ = (uint8_t)f->min;
        *p++ = (uint8_t)f->max;
        *p++ = (uint8_t)f->value;
        break;
    case PARAM_FIELD_COMMAND:
        *p++ = 0;         /* status: ready */
        *p++ = 0;         /* timeout */
        break;
    case PARAM_FIELD_INFO: {
        const char *info = "3.5.0";
        const size_t ilen = strlen(info);
        memcpy(p, info, ilen);
        p += ilen;
        *p++ = 0;
        break;
    }
    default:
        break;
    }

    const size_t body = (size_t)(p - out) - 2;   /* everything after sync+len */
    *len_at = (uint8_t)(body + 1);               /* + CRC */
    uint8_t crc = 0;
    for (size_t i = 2; i < (size_t)(p - out); i++) {
        crc = (uint8_t)(crc ^ out[i]);
    }
    *p++ = crc;
    return (size_t)(p - out);
}

/*
 * Load the fixture through the real parser. Returns the number of fields the
 * cache accepted, so a test can assert all of them landed.
 *
 * Two callers: sim_boot(), which must run this after v2_ui_start (that function
 * memsets the UI state), and the exported sim_load_params for tests.
 */
int load_params_fixture(void)
{
    crsf_params_init();
    /* field_count is the highest field id (inclusive), not the entry count:
     * ids skip 7 and BIND is id 27. Passing 26 ended the load at VERSION and
     * dropped BIND. */
    crsf_params_start_load(MODULE_ID, 27);

    uint8_t frame[128];
    for (uint8_t i = 0; i < FIELD_COUNT; i++) {
        const size_t n = build_field_frame(&s_fields[i], frame);
        crsf_params_handle_response(frame, n);
    }
    crsf_params_end_load();
    return (int)crsf_params_get_count(MODULE_ID);
}

__attribute__((export_name("sim_load_params")))
int sim_load_params(void)
{
    return load_params_fixture();
}

__attribute__((export_name("sim_params_loaded")))
int sim_params_loaded(void)
{
    return crsf_params_is_loaded(MODULE_ID) ? 1 : 0;
}

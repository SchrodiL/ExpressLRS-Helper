#include <string.h>

#include "crsf_device_info.h"
#include "crsf_params.h"
#include "test_harness.h"

#define MODULE 0xEE

static size_t frame_begin(uint8_t *f, uint8_t field)
{
    f[0] = 0xC8;
    f[2] = 0x2B;
    f[3] = 0xEA;
    f[4] = MODULE;
    f[5] = field;
    f[6] = 0;
    return 7;
}

static size_t frame_end(uint8_t *f, size_t n)
{
    f[1] = (uint8_t)(n - 2);
    f[n] = 0;
    return n + 1;
}

static size_t put_str(uint8_t *f, size_t n, const char *s)
{
    const size_t len = strlen(s) + 1;
    memcpy(&f[n], s, len);
    return n + len;
}

static size_t put_be32(uint8_t *f, size_t n, int32_t v)
{
    const uint32_t u = (uint32_t)v;
    f[n++] = (uint8_t)(u >> 24);
    f[n++] = (uint8_t)(u >> 16);
    f[n++] = (uint8_t)(u >> 8);
    f[n++] = (uint8_t)u;
    return n;
}

static void feed(uint8_t *f, size_t n)
{
    n = frame_end(f, n);
    crsf_params_handle_response(f, n);
}

void test_crsf_params(void)
{
    uint8_t f[128];
    size_t n = 0;
    crsf_param_field_t out;

    TEST_ASSERT(crsf_param_type_from_raw(0x09) == PARAM_FIELD_SELECT);
    TEST_ASSERT(crsf_param_type_from_raw(0x49) == PARAM_FIELD_SELECT);
    TEST_ASSERT(crsf_param_type_from_raw(0x89) == PARAM_FIELD_SELECT);
    TEST_ASSERT(crsf_param_type_from_raw(0x7F) == PARAM_FIELD_OUT_OF_RANGE);
    TEST_ASSERT(crsf_param_type_from_raw(0xFF) == PARAM_FIELD_OUT_OF_RANGE);

    crsf_params_init();
    crsf_params_start_load(MODULE, 5);

    /* 1: TEXT_SELECTION. */
    n = frame_begin(f, 1);
    f[n++] = 0;
    f[n++] = PARAM_FIELD_SELECT;
    n = put_str(f, n, "Power");
    n = put_str(f, n, "10;25;100");
    f[n++] = 1;
    f[n++] = 0;
    f[n++] = 2;
    f[n++] = 0;
    n = put_str(f, n, "mW");
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 1, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_SELECT);
    TEST_ASSERT(out.parent == 0);
    TEST_ASSERT(out.value == 1);
    TEST_ASSERT(strcmp(out.values, "10;25;100") == 0);
    TEST_ASSERT(strcmp(out.unit, "mW") == 0);

    /* 2: FLOAT. */
    n = frame_begin(f, 2);
    f[n++] = 0;
    f[n++] = PARAM_FIELD_FLOAT;
    n = put_str(f, n, "Pwr");
    n = put_be32(f, n, 250);
    n = put_be32(f, n, 10);
    n = put_be32(f, n, 1000);
    n = put_be32(f, n, 500);
    f[n++] = 0;
    n = put_be32(f, n, 10);
    n = put_str(f, n, "mW");
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 2, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_FLOAT);
    TEST_ASSERT(out.float_value == 250.0f);
    TEST_ASSERT(out.float_min == 10.0f);
    TEST_ASSERT(out.float_max == 1000.0f);
    TEST_ASSERT(out.float_default == 500.0f);
    TEST_ASSERT(out.step == 10);

    /* 3: legacy FOLDER without child list. */
    n = frame_begin(f, 3);
    f[n++] = 0;
    f[n++] = PARAM_FIELD_FOLDER;
    n = put_str(f, n, "RF");
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 3, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_FOLDER);
    TEST_ASSERT(strcmp(out.name, "RF") == 0);

    /* 4: OUT_OF_RANGE: stored as 127 and hidden so no UI lists it. */
    n = frame_begin(f, 4);
    f[n++] = 0;
    f[n++] = 0x7F;
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 4, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_OUT_OF_RANGE);
    TEST_ASSERT(out.hidden);

    /* Raw 0xFF is the same out-of-range type with the hidden bit set. */
    n = frame_begin(f, 1);
    f[n++] = 0;
    f[n++] = 0xFF;
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 1, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_OUT_OF_RANGE);
    TEST_ASSERT(out.hidden);

    /* 5: hidden SELECT. */
    n = frame_begin(f, 5);
    f[n++] = 0;
    f[n++] = (uint8_t)(0x80 | PARAM_FIELD_SELECT);
    n = put_str(f, n, "Hidden");
    n = put_str(f, n, "a;b");
    f[n++] = 0;
    f[n++] = 0;
    f[n++] = 1;
    f[n++] = 0;
    n = put_str(f, n, "");
    feed(f, n);
    TEST_ASSERT(crsf_params_get_field_snapshot(MODULE, 5, &out));
    TEST_ASSERT(out.type == PARAM_FIELD_SELECT);
    TEST_ASSERT(out.hidden);

    TEST_ASSERT(crsf_params_is_loaded(MODULE));

    /* 0x29 device-info name length: the name's own NUL wins over the payload
       size, so a module with a longer trailer still parses its name. */
    uint8_t di[64];
    memset(di, 'X', sizeof(di));
    di[5 + 10] = 0;                       /* 11-byte name starting at frame[5] */
    TEST_ASSERT(crsf_device_info_name_size(di, 40) == 11);
    memset(di, 'X', sizeof(di));
    TEST_ASSERT(crsf_device_info_name_size(di, 40) == 22);  /* fallback: 40 - 18 */
    memset(di, 'X', sizeof(di));
    di[5 + 21] = 0;                       /* NUL at the ELRS region's last byte */
    TEST_ASSERT(crsf_device_info_name_size(di, 40) == 22);
    TEST_ASSERT(crsf_device_info_name_size(di, 18) == 0);   /* empty region */
    TEST_ASSERT(crsf_device_info_name_size(di, 17) == 0);   /* too short */
}

/*
 * Host test harness entry point.
 *
 * Each firmware logic module gets its own tools/tests/test_<module>.c file that
 * defines test_<module>(void) and uses TEST_ASSERT() from test_harness.h.
 * Adding a module means adding a forward declaration and one call below.
 */
#include <stdio.h>

#include "host_stubs.h"
#include "test_harness.h"

/* Provided by the per-module test files. */
void test_assets(void);
void test_image(void);
void test_font(void);
void test_theme(void);
void test_anim(void);
void test_ble_protocol(void);
void test_fc_msp(void);
void test_module_family(void);
void test_module_link(void);
void test_module_command(void);
void test_crsf_params(void);
void test_crsf2_wire(void);
void test_ota_upload(void);

/* Shared with every test translation unit through test_harness.h. */
int g_pass;
int g_fail;

int test_run_all(void)
{
    test_assets();
    test_image();
    test_font();
    test_theme();
    test_anim();
    test_ble_protocol();
    test_fc_msp();
    test_module_family();
    test_module_link();
    test_module_command();
    test_crsf_params();
    test_crsf2_wire();
    test_ota_upload();
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

int main(void)
{
    return test_run_all();
}

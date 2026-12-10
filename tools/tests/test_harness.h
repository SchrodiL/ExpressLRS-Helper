#pragma once
/*
 * Minimal host-side assertion harness shared by every test translation unit.
 *
 * Test files include this header, declare nothing else, and use TEST_ASSERT().
 * The pass/fail counters live in test_main.c so that the summary printed at the
 * end covers every module, not just one file.
 */
#include <stdio.h>

/* Defined in test_main.c. Non-static so all test files accumulate into them. */
extern int g_pass;
extern int g_fail;

#define TEST_ASSERT(cond)                                                      \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);             \
            g_fail++;                                                          \
        } else {                                                               \
            g_pass++;                                                          \
        }                                                                      \
    } while (0)

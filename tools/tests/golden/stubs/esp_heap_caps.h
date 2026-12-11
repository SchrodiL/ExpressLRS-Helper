#pragma once
#include <stdlib.h>
#define heap_caps_malloc(sz, caps) malloc(sz)
#define heap_caps_free(p) free(p)
#define MALLOC_CAP_8BIT 0

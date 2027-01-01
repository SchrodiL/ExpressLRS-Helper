#include "module_family.h"

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>

static char lower_ascii(char c)
{
    return (char)tolower((unsigned char)c);
}

static bool contains_ci(const char *haystack, const char *needle)
{
    if (!haystack || !needle || needle[0] == '\0') {
        return false;
    }
    for (const char *h = haystack; *h; h++) {
        const char *a = h;
        const char *b = needle;
        while (*a && *b && lower_ascii(*a) == lower_ascii(*b)) {
            a++;
            b++;
        }
        if (*b == '\0') {
            return true;
        }
    }
    return false;
}

crsf_module_family_t crsf_module_family_from_name(const char *name)
{
    if (!name || name[0] == '\0') {
        return CRSF_MODULE_FAMILY_UNKNOWN;
    }

    if (contains_ci(name, "elrs") || contains_ci(name, "expresslrs")) {
        return CRSF_MODULE_FAMILY_ELRS;
    }
    if (contains_ci(name, "tbs") || contains_ci(name, "crossfire") ||
        contains_ci(name, "tango") || contains_ci(name, "tracer")) {
        return CRSF_MODULE_FAMILY_TBS;
    }
    return CRSF_MODULE_FAMILY_UNKNOWN;
}

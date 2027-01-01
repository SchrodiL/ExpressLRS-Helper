#pragma once

typedef enum {
    CRSF_MODULE_FAMILY_UNKNOWN = 0,
    CRSF_MODULE_FAMILY_ELRS,
    CRSF_MODULE_FAMILY_TBS,
} crsf_module_family_t;

/* Map a CRSF 0x29 device name to the module family. */
crsf_module_family_t crsf_module_family_from_name(const char *name);

#include "module_family.h"
#include "test_harness.h"

void test_module_family(void)
{
    TEST_ASSERT(crsf_module_family_from_name("ExpressLRS TX") == CRSF_MODULE_FAMILY_ELRS);
    TEST_ASSERT(crsf_module_family_from_name("ELRS 2.4GHz") == CRSF_MODULE_FAMILY_ELRS);
    TEST_ASSERT(crsf_module_family_from_name("elrs") == CRSF_MODULE_FAMILY_ELRS);
    TEST_ASSERT(crsf_module_family_from_name("TBS CROSSFIRE TX") == CRSF_MODULE_FAMILY_TBS);
    TEST_ASSERT(crsf_module_family_from_name("Tango 2") == CRSF_MODULE_FAMILY_TBS);
    TEST_ASSERT(crsf_module_family_from_name("TBS TRACER") == CRSF_MODULE_FAMILY_TBS);
    TEST_ASSERT(crsf_module_family_from_name("Unknown Module") == CRSF_MODULE_FAMILY_UNKNOWN);
    TEST_ASSERT(crsf_module_family_from_name("") == CRSF_MODULE_FAMILY_UNKNOWN);
    TEST_ASSERT(crsf_module_family_from_name(NULL) == CRSF_MODULE_FAMILY_UNKNOWN);
}

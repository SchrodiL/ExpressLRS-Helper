#pragma once

#if defined(__has_include)
#  if __has_include("sdkconfig.h")
#    include "sdkconfig.h"
#  endif
#endif

#if defined(CONFIG_ELRS_HELPER_MODULE_SUPPORT_TBS)
#  define ELRS_HELPER_ENABLE_ELRS 0
#  define ELRS_HELPER_ENABLE_TBS 1
#elif defined(CONFIG_ELRS_HELPER_MODULE_SUPPORT_ELRS)
#  define ELRS_HELPER_ENABLE_ELRS 1
#  define ELRS_HELPER_ENABLE_TBS 0
#else
#  define ELRS_HELPER_ENABLE_ELRS 1
#  define ELRS_HELPER_ENABLE_TBS 1
#endif

#if !ELRS_HELPER_ENABLE_ELRS && !ELRS_HELPER_ENABLE_TBS
#  error "at least one TX module family must be enabled"
#endif

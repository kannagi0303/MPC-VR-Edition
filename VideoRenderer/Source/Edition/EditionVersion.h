#pragma once
#include "../../_bin/EditionVersion.h"

#define MPCVR_UPSTREAM_RELEASE_VERSION "0.11.3.2674"
#define MPCVR_EDITION_VERSION EDITION_VERSION

// Only VERSIONINFO uses Edition numbering. Keep native C++ revision checks intact.
#ifdef RC_INVOKED
#undef VERSION_NUM
#undef VERSION_STR
#define VERSION_NUM EDITION_VERSION_NUM
#define VERSION_STR EDITION_VERSION
#endif

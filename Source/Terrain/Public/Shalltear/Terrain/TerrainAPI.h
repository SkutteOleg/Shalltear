#pragma once

#include "Shalltear/Core/Export.h"

#ifdef SHALLTEAR_SHARED
#ifdef SHALLTEAR_TERRAIN_BUILD
#define SHALLTEAR_TERRAIN_API SLT_API_EXPORT
#else
#define SHALLTEAR_TERRAIN_API SLT_API_IMPORT
#endif
#else
#define SHALLTEAR_TERRAIN_API
#endif

/*
	Copyright (c) 2022 Apple Inc. All rights reserved.
*/

#include "od_debug.h"

#ifndef DARLING
#include <os/variant_private.h>
#include <stdlib.h>
#endif

bool
od_debug_enabled(void)
{
	bool enabled = false;
#ifndef DARLING // there is no opendirectoryd to debug
	if (os_variant_allows_internal_security_policies("com.apple.libinfo") && getenv("OD_DEBUG_MODE")) {
		enabled = true;
	}
#endif
	return enabled;
}

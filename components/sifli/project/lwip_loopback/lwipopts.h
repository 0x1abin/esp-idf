// SPDX-License-Identifier: Apache-2.0
#pragma once
#include_next "lwipopts.h"
// The SDK normally exposes loopif only for a different radio. HTTPD's
// private control socket needs 127.0.0.1 even with no physical interface.
#undef LWIP_HAVE_LOOPIF
#define LWIP_HAVE_LOOPIF 1

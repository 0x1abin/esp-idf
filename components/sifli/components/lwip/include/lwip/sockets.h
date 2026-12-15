// SPDX-License-Identifier: Apache-2.0
#pragma once
// POSIX I/O goes through newlib or the descriptor dispatcher, not lwIP macros.
#include <unistd.h>
#include_next <lwip/sockets.h>

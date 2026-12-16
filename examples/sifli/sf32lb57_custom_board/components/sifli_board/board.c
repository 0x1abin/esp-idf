// SPDX-License-Identifier: Apache-2.0
#include <stddef.h>
#include "sifli_board.h"

static const sifli_board_t board = {
    .name = "My GYD7N6",
    // Reserve pins owned by your PCB here, e.g. 1ULL << 20 for PA20.
    .reserved = 0,
    .wifi = NULL,
    .sd = NULL,
};

const sifli_board_t *sifli_board(void)
{
    return &board;
}

void sifli_board_init(void)
{
    // Called once before app_main. Keep external rails off until requested.
}

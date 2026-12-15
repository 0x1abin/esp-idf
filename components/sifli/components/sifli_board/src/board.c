// SPDX-License-Identifier: Apache-2.0
#include "sifli_board.h"
void sifli_board_init(void) { /* No external devices on the generic profile. */ }
const sifli_board_t *sifli_board(void)
{
    static const sifli_board_t board = {.name = "GYD7N6"};
    return &board;
}

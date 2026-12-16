// SPDX-License-Identifier: Apache-2.0
#include <stdio.h>
#include "sifli_board.h"

void app_main(void)
{
    const sifli_board_t *board = sifli_board();
    printf("Board: %s, Wi-Fi slot: %s, SD slot: %s\n", board->name,
           board->wifi ? "declared" : "absent", board->sd ? "declared" : "absent");
}

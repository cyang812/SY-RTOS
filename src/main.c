#include <stdint.h>
#include "board.h"
#include "os.h"

int main(void);

static void task_a(uint32_t period_ms)
{
    uint32_t previous = os_time_ms();

    for (;;) {
        const uint32_t now = os_time_ms();
        if ((uint32_t)(now - previous) >= period_ms) {
            previous = now;
            board_shield_led3_toggle();
        }
        os_yield();
    }
}

static void task_b(uint32_t period_ms)
{
    uint32_t previous = os_time_ms();

    for (;;) {
        const uint32_t now = os_time_ms();
        if ((uint32_t)(now - previous) >= period_ms) {
            previous = now;
            board_shield_led2_toggle();
        }
        os_yield();
    }
}

int main(void)
{
    board_init();
    os_init();

    os_create_task(task_a, 800U);
    os_create_task(task_b, 300U);

    os_start();
}

#include <stdint.h>
#include "board.h"
#include "os.h"

int main(void);

typedef struct {
    uint32_t period_ms;
    void (*toggle_led)(void);
} LedTaskArguments;

static LedTaskArguments led3_arguments = {800U, board_shield_led3_toggle};
static LedTaskArguments led2_arguments = {300U, board_shield_led2_toggle};

static void led_task(void *argument)
{
    const LedTaskArguments * const arguments = argument;
    uint32_t previous = os_time_ms();

    for (;;) {
        const uint32_t now = os_time_ms();
        if ((uint32_t)(now - previous) >= arguments->period_ms) {
            previous = now;
            arguments->toggle_led();
        }
        os_yield();
    }
}

int main(void)
{
    board_init();
    os_init();

    if (!os_create_task(led_task, "led3", &led3_arguments) ||
        !os_create_task(led_task, "led2", &led2_arguments)) {
        return 1;
    }

    os_start();
}

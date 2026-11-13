#include <stdint.h>
#include "board.h"
#include "os.h"

int main(void);

typedef struct {
    uint32_t period_ms;
    void (*update_led)(void);
} LedTaskArguments;

static LedTaskArguments led3_arguments = {500U, board_shield_led3_toggle};
static LedTaskArguments led2_arguments = {1000U, board_shield_led2_toggle};
static LedTaskArguments rgb_arguments = {1000U, board_shield_rgb_cycle};

static void led_task(void *argument)
{
    const LedTaskArguments * const arguments = argument;
    uint32_t previous = os_time_ms();

    /* No yield or delay: equal-priority peers rely on tick-driven slicing. */
    for (;;) {
        const uint32_t now = os_time_ms();
        if ((uint32_t)(now - previous) >= arguments->period_ms) {
            previous = now;
            arguments->update_led();
        }
    }
}

static void delayed_led_task(void *argument)
{
    const LedTaskArguments * const arguments = argument;
    const uint32_t hold_ms = 3000U;
    const uint32_t hold_start = os_time_ms();
    uint32_t previous = hold_start;

    /* Yield keeps this priority-0 task READY during the one-time startup hold. */
    while ((uint32_t)(os_time_ms() - hold_start) < hold_ms) {
        const uint32_t now = os_time_ms();
        if ((uint32_t)(now - previous) >= arguments->period_ms) {
            previous = now;
            arguments->update_led();
        }
        os_yield();
    }

    for (;;) {
        os_delay_ms(arguments->period_ms);
        arguments->update_led();
    }
}

int main(void)
{
    board_init();
    os_init();

    if (!os_create_task(delayed_led_task, "rgb", &rgb_arguments, 0U) ||
        !os_create_task(led_task, "led3", &led3_arguments, 1U) ||
        !os_create_task(led_task, "led2", &led2_arguments, 1U)) {
        return 1;
    }

    os_start();
}

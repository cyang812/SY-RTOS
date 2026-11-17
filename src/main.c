#include <stdint.h>
#include "board.h"
#include "os.h"

int main(void);

typedef struct {
    uint32_t timeout_ms;
    void (*update_led)(void);
    volatile uint32_t acquired;
    volatile uint32_t timed_out;
} ConsumerArguments;

static OsSemaphore signals = OS_SEMAPHORE_INITIALIZER(10U, 10U);
static ConsumerArguments led2_arguments = {200U, board_shield_led2_toggle, 0U, 0U};
static ConsumerArguments led3_arguments = {200U, board_shield_led3_toggle, 0U, 0U};
static ConsumerArguments rgb_arguments = {1000U, board_shield_rgb_cycle, 0U, 0U};
static volatile OsResult demo_error = OS_SUCCESS;

static void demo_fail(OsResult result)
{
    demo_error = result;
    for (;;) {
        os_delay_ms(1000U);
    }
}

static void consumer_task(void *argument)
{
    ConsumerArguments * const arguments = argument;
    for (;;) {
        const OsResult result = os_semaphore_take(&signals, arguments->timeout_ms);
        if (result == OS_SUCCESS) {
            ++arguments->acquired;
            arguments->update_led();
            os_delay_ms(1000U);
        } else if (result == OS_TIMEOUT) {
            ++arguments->timed_out;
        } else {
            demo_fail(result);
        }
    }
}

static void producer_task(void *argument)
{
    (void)argument;
    for (;;) {
        os_delay_ms(1000U);
        board_shield_rgb_cycle();
        for (uint32_t token = 0U; token < 1U; ++token) {
            const OsResult result = os_semaphore_give(&signals);
            if (result != OS_SUCCESS) {
                demo_fail(result);
            }
        }
    }
}

int main(void)
{
    board_init();
    os_init();

    if (!os_create_task(consumer_task, "led3", &led3_arguments, 0U) ||
        !os_create_task(consumer_task, "led2", &led2_arguments, 0U) ||
        !os_create_task(producer_task, "rgb", &rgb_arguments, 1U)) {
        return 1;
    }

    os_start();
}

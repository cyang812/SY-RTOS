#include <stdint.h>
#include "board.h"
#include "os.h"

int main(void);

static OsMutex shared_mutex = OS_MUTEX_INITIALIZER;
static OsSemaphore high_start = OS_SEMAPHORE_INITIALIZER(0U, 1U);
static OsSemaphore medium_start = OS_SEMAPHORE_INITIALIZER(0U, 1U);
static volatile uint32_t shared_value;
static volatile uint32_t high_timed_out;
static volatile uint32_t high_wait_ms;
static volatile OsResult demo_error = OS_SUCCESS;

static void demo_fail(OsResult result)
{
    demo_error = result;
    for (;;) {
        os_delay_ms(1000U);
    }
}

static void check_result(OsResult result)
{
    if (result != OS_SUCCESS) {
        demo_fail(result);
    }
}

static void low_task(void *argument)
{
    (void)argument;
    for (;;) {
        check_result(os_mutex_lock(&shared_mutex, OS_WAIT_FOREVER));
        ++shared_value;
        check_result(os_semaphore_give(&high_start));
        check_result(os_semaphore_give(&medium_start));
        os_busy_wait_ms(200U);
        ++shared_value;
        board_shield_led3_toggle();
        check_result(os_mutex_unlock(&shared_mutex));
        os_delay_ms(2000U);
    }
}

static void high_task(void *argument)
{
    (void)argument;
    for (;;) {
        check_result(os_semaphore_take(&high_start, OS_WAIT_FOREVER));
        os_delay_ms(100U);
        const uint32_t start = os_time_ms();
        const OsResult result = os_mutex_lock(&shared_mutex, 500U);
        high_wait_ms = os_time_ms() - start;
        if (result == OS_SUCCESS) {
            if ((shared_value & 1U) != 0U) {
                demo_fail(OS_INVALID);
            }
            board_shield_led2_toggle();
            check_result(os_mutex_unlock(&shared_mutex));
        } else if (result == OS_TIMEOUT) {
            ++high_timed_out;
        } else {
            demo_fail(result);
        }
    }
}

static void medium_task(void *argument)
{
    (void)argument;
    for (;;) {
        check_result(os_semaphore_take(&medium_start, OS_WAIT_FOREVER));
        os_delay_ms(150U);
        os_busy_wait_ms(300U);
        board_shield_rgb_cycle();
    }
}

int main(void)
{
    board_init();
    os_init();

    if (!os_create_task(high_task, "high", NULL, 0U) ||
        !os_create_task(medium_task, "medium", NULL, 1U) ||
        !os_create_task(low_task, "low", NULL, 2U)) {
        return 1;
    }

    os_start();
}

#include "board.h"
#include "os.h"

uint32_t os_register_probe(uint32_t tag);
int main(void);

static void task_step(OsTask *task)
{
    os_checkpoint(task);
    ++task->iterations;
    const uint32_t work = task->work;
    task->work = (work << 5) ^ (work >> 3) ^ (task->id + 1U);

    /* The probe explicitly calls os_yield with r4-r11 live. */
    const uint32_t failed_register = os_register_probe(task->register_tag);
    ++task->register_checks;
    task->register_failure = failed_register;
    if (failed_register != 0U) {
        os_panic(OS_FAULT_REGISTER);
    }
}

static void task_a(OsTask *task)
{
    for (;;) {
        task_step(task);
        if ((task->iterations & 0x3FFFU) == 0U) {
            board_shield_led3_toggle();
        }
    }
}

static void task_b(OsTask *task)
{
    for (;;) {
        task_step(task);
        if ((task->iterations & 0x7FFFU) == 0U) {
            board_shield_led2_toggle();
        }
    }
}

int main(void)
{
    board_init();
    os_init(task_a, task_b);
    os_start();
}

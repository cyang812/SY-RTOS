#include "stm32f7xx.h"
#include "os.h"

#define OS_TASK_COUNT        2U
#define OS_STACK_SIZE        256U
#define OS_TICK_HZ           1000U

typedef struct {
    /* Must remain first: the exception handlers access this at offset zero. */
    uint32_t * volatile saved_sp;
    uint32_t *stack_base;
    uint32_t stack_size;
} OsTaskControlBlock;

OsTaskControlBlock os_tasks[OS_TASK_COUNT];
__ALIGNED(8) uint32_t os_task_stacks[OS_TASK_COUNT][OS_STACK_SIZE];
OsTaskControlBlock * volatile os_current_task;
static uint32_t os_task_count;
static volatile uint32_t os_ticks_ms;

void SysTick_Handler(void);
uint32_t *os_select_next(void);

/**
 * Initialize the stack for a new task.
 *
 * @param sp The initial stack pointer (top of the stack).
 * @param entry The task entry function.
 * @param parameter The parameter to pass to the task.
 * @return The updated stack pointer after initializing the stack.
 */
static uint32_t *initialize_stack(uint32_t *sp, OsTaskEntry entry, uint32_t parameter)
{
    /* Build the hardware exception frame from high to low addresses. */
    *--sp = 1U << 24;                          /* xPSR: Thumb state */
    *--sp = (uint32_t)(uintptr_t)entry & ~1U;  /* PC, & with 0xFFFFFFFE */
    *--sp = 0U;                                /* LR: tasks must not return */
    *--sp = 0U;                                /* R12 */
    *--sp = 0U;                                /* R3 */
    *--sp = 0U;                                /* R2 */
    *--sp = 0U;                                /* R1 */
    *--sp = parameter;                         /* R0: task argument */

    /* PendSV's software frame: R11 down to R4 as the pointer descends. */
    for (uint32_t i = 0U; i < 8U; ++i) {
        *--sp = 0U;
    }

    // Return the updated stack pointer, which is the new top of the stack after reserving
    // (8 registers for software frame + 8 registers for hardware frame)
    return sp;
}

void os_create_task(OsTaskEntry entry, uint32_t parameter)
{
    const uint32_t id = os_task_count++;
    OsTaskControlBlock * const task = &os_tasks[id];

    task->stack_base = os_task_stacks[id];
    task->stack_size = OS_STACK_SIZE;

    // stack grows downwards, so initialize saved_sp to the top of the stack.
    task->saved_sp = initialize_stack(task->stack_base + task->stack_size,
                                      entry, parameter);
}

void os_init(void)
{
    __disable_irq();
    SysTick->CTRL = 0U;
    SysTick->VAL = 0U;
    SCB->ICSR = SCB_ICSR_PENDSVCLR_Msk | SCB_ICSR_PENDSTCLR_Msk;
    SCB->CCR |= SCB_CCR_STKALIGN_Msk;
    NVIC_SetPriorityGrouping(0U);

    // Set the top priority of system exceptions.
    NVIC_SetPriority(SVCall_IRQn, 0U);

    NVIC_SetPriority(SysTick_IRQn, (1U << __NVIC_PRIO_BITS) - 2U);

    // Set the lowest priority for PendSV exception.
    NVIC_SetPriority(PendSV_IRQn, (1U << __NVIC_PRIO_BITS) - 1U);

    SystemCoreClockUpdate();
    SysTick->LOAD = SystemCoreClock / OS_TICK_HZ - 1U;
    os_ticks_ms = 0U;
    os_task_count = 0U;
    os_current_task = &os_tasks[0];
}

void os_start(void)
{
    SysTick->VAL = 0U;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk |
                    SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
    __set_BASEPRI(0U);
    __set_FAULTMASK(0U);
    __enable_irq();

    // Trigger a context switch to start the first task.
    __ASM("SVC 0");
}

void os_yield(void)
{
    // Trigger a PendSV exception to perform a context switch.
    SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;
    __DSB();
    __ISB();
}

void SysTick_Handler(void)
{
    ++os_ticks_ms;
}

uint32_t os_time_ms(void)
{
    return os_ticks_ms;
}

uint32_t *os_select_next(void)
{
    os_current_task = os_current_task == &os_tasks[0] ? &os_tasks[1] : &os_tasks[0];
    return os_current_task->saved_sp;
}

#include <stddef.h>
#include "stm32f7xx.h"
#include "os.h"

// ---------------------------------------------------------------------------
// file-local definitions and constants
// ---------------------------------------------------------------------------
#define OS_TICK_HZ           1000U
#define OS_IDLE_PRIORITY     UINT32_MAX

typedef enum {
    OS_TASK_READY,
    OS_TASK_BLOCKED
} OsTaskState;

typedef enum {
    OS_WAIT_NONE,
    OS_WAIT_DELAY,
    OS_WAIT_SEMAPHORE
} OsWaitReason;

typedef struct OsTaskControlBlock {
    /* Must remain first: the exception handlers access this at offset zero. */
    uint32_t * volatile saved_sp;
    uint32_t *stack_base;
    uint32_t stack_size;
    const char *name;
    uint32_t priority;
    volatile uint32_t wake_tick;
    volatile OsTaskState state;
    OsWaitReason wait_reason;
    bool wait_finite;
    OsSemaphore *wait_semaphore;
    struct OsTaskControlBlock *wait_next;
    volatile OsResult wait_result;
} OsTaskControlBlock;

// ---------------------------------------------------------------------------
// static variables
// ---------------------------------------------------------------------------
static uint32_t os_task_count;
static OsTaskControlBlock *os_task_order[OS_MAX_TASKS];
static volatile uint32_t os_ticks_ms;
static OsTaskControlBlock os_idle_task;
__ALIGNED(8) static uint32_t os_idle_stack[OS_TASK_STACK_WORDS];
static OsTaskControlBlock os_tasks[OS_MAX_TASKS];
__ALIGNED(8) static uint32_t os_task_stacks[OS_MAX_TASKS][OS_TASK_STACK_WORDS];

// ---------------------------------------------------------------------------
// global variables,  shared with assembly code
// ---------------------------------------------------------------------------
OsTaskControlBlock * volatile os_current_task;

// ---------------------------------------------------------------------------
// function prototypes for global functions, shared with assembly code
// ---------------------------------------------------------------------------
void SysTick_Handler(void);
uint32_t *os_select_next(void);

// ---------------------------------------------------------------------------
// static function region: functions that are only used within this file
// ---------------------------------------------------------------------------
/* Call with interrupts masked; finding a candidate does not select it yet. */
static OsTaskControlBlock *find_next_ready_task(void)
{
    OsTaskControlBlock *next = &os_idle_task;

    for (uint32_t id = 0U; id < os_task_count; ++id) {
        OsTaskControlBlock * const task = os_task_order[id];
        if (task->state == OS_TASK_READY && task->priority < next->priority) {
            next = task;
        }
    }
    return next;
}

static void request_context_switch(void)
{
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    OsTaskControlBlock * const current = os_current_task;
    if (find_next_ready_task() != current) {
        // Set the PendSV bit to request a context switch.
        SCB->ICSR = SCB_ICSR_PENDSVSET_Msk;
        __DSB();
        __ISB();
    }
    __set_PRIMASK(primask);
}

static void idle_entry(void *argument)
{
    (void)argument;
    for (;;) {
        __WFI();
    }
}

static bool semaphore_valid(const OsSemaphore *semaphore)
{
    return semaphore != NULL && semaphore->max_count != 0U &&
           semaphore->count <= semaphore->max_count;
}

/*
 * Add a task onto the semaphore's wait list in priority order.
 * Wait-list order is independent of the scheduler's rotating ready order(os_task_order).
 * @param semaphore The semaphore to wait on.
 * @param task The task to enqueue.
 */
static void enqueue_waiter(OsSemaphore *semaphore, OsTaskControlBlock *task)
{
    OsTaskControlBlock **link = &semaphore->waiters;
    while (*link != NULL && (*link)->priority <= task->priority) {
        link = &(*link)->wait_next;
    }
    task->wait_next = *link;
    *link = task;
}

/**
 * Complete a task's wait on a semaphore.
 * This function removes the task from the semaphore's wait list and updates its state.
 * Must be called with interrupts masked to ensure atomicity.
 * Two scenarios can trigger this, it will set the task's state to ready in both cases.
 *  but the return value (result) will indicate the reason for unblocking.
 *  giving the semaphore -> the task is unblocked because the semaphore was given.
 *  timeout occurring -> the task is unblocked because its wait timed out.
 * @param task The task whose wait is to be completed.
 * @param result The result to set for the task's wait operation.
 */
static void complete_semaphore_wait(OsTaskControlBlock *task, OsResult result)
{
    OsTaskControlBlock **link = &task->wait_semaphore->waiters;
    while (*link != task) {
        link = &(*link)->wait_next;
    }
    *link = task->wait_next;
    task->wait_next = NULL;
    task->wait_semaphore = NULL;
    task->wait_reason = OS_WAIT_NONE;
    task->wait_finite = false;
    task->wait_result = result;
    task->state = OS_TASK_READY;
}

/**
 * Initialize the stack for a new task.
 *
 * @param sp The initial stack pointer (top of the stack).
 * @param entry The task entry function.
 * @param argument Pointer to the task's application-defined arguments.
 * @return The updated stack pointer after initializing the stack.
 */
static uint32_t *initialize_stack(uint32_t *sp, OsTaskEntry entry, void *argument)
{
    /* Build the hardware exception frame from high to low addresses. */
    *--sp = 1U << 24;                          /* xPSR: Thumb state */
    *--sp = (uint32_t)(uintptr_t)entry & ~1U;  /* PC, & with 0xFFFFFFFE */
    *--sp = 0U;                                /* LR: tasks must not return */
    *--sp = 0U;                                /* R12 */
    *--sp = 0U;                                /* R3 */
    *--sp = 0U;                                /* R2 */
    *--sp = 0U;                                /* R1 */
    *--sp = (uint32_t)(uintptr_t)argument;     /* R0: argument pointer */

    /* PendSV's software frame: R11 down to R4 as the pointer descends. */
    for (uint32_t i = 0U; i < 8U; ++i) {
        *--sp = 0U;
    }

    // Return the updated stack pointer, which is the new top of the stack after reserving
    // (8 registers for software frame + 8 registers for hardware frame)
    return sp;
}

static void initialize_task(OsTaskControlBlock *task, uint32_t *stack,
                            OsTaskEntry entry, const char *name, void *argument,
                            uint32_t priority)
{
    // initialize the task control block fields
    task->stack_base = stack;
    task->stack_size = OS_TASK_STACK_WORDS;
    task->name = name;
    task->priority = priority;
    task->wake_tick = 0U;
    task->state = OS_TASK_READY;
    task->wait_reason = OS_WAIT_NONE;
    task->wait_finite = false;
    task->wait_semaphore = NULL;
    task->wait_next = NULL;
    task->wait_result = OS_SUCCESS;

    // initialize the task's stack pointer with the initial context
    task->saved_sp = initialize_stack(stack + task->stack_size, entry, argument);
}

// ---------------------------------------------------------------------------
// Public API region: functions that are exposed for use outside this file
// ---------------------------------------------------------------------------

bool os_create_task(OsTaskEntry entry, const char *name, void *argument, uint32_t priority)
{
    if (os_task_count >= OS_MAX_TASKS || entry == NULL || name == NULL ||
        priority == OS_IDLE_PRIORITY) {
        return false;
    }

    const uint32_t id = os_task_count;
    initialize_task(&os_tasks[id], os_task_stacks[id], entry, name, argument, priority);
    os_task_order[id] = &os_tasks[id];
    ++os_task_count;
    return true;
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

    // create and initialize the idle task
    initialize_task(&os_idle_task, os_idle_stack, idle_entry, "idle", NULL, OS_IDLE_PRIORITY);
    os_current_task = &os_idle_task;
}

void os_start(void)
{
    __disable_irq();
    os_select_next();
    /* Allow priority-0 SVC, but defer scheduling until it installs the first PSP. */
    __set_BASEPRI(1U << (8U - __NVIC_PRIO_BITS));
    SysTick->VAL = 0U;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk |
                    SysTick_CTRL_TICKINT_Msk | SysTick_CTRL_ENABLE_Msk;
    __set_FAULTMASK(0U);
    __enable_irq();

    // Trigger a context switch to start the first task.
    __ASM("SVC 0");
}

void os_yield(void)
{
    request_context_switch();
}

void os_delay_ms(uint32_t milliseconds)
{
    if (milliseconds == 0U) {
        os_yield();
        return;
    }

    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    OsTaskControlBlock * const task = os_current_task;
    const uint32_t now = os_ticks_ms;
    task->wake_tick = now + milliseconds;
    task->wait_reason = OS_WAIT_DELAY;
    task->state = OS_TASK_BLOCKED;
    
    request_context_switch();
    __set_PRIMASK(primask);
}

void os_busy_wait_ms(uint32_t milliseconds)
{
    const uint32_t start = os_time_ms();
    while ((uint32_t)(os_time_ms() - start) < milliseconds) {
    }
}

void SysTick_Handler(void)
{
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    const uint32_t now = ++os_ticks_ms;

    for (uint32_t id = 0U; id < os_task_count; ++id) {
        OsTaskControlBlock * const task = &os_tasks[id];
        if (task->state == OS_TASK_BLOCKED &&
            (task->wait_reason == OS_WAIT_DELAY || task->wait_finite) &&
            (uint32_t)(now - task->wake_tick) < 0x80000000U) {
            if (task->wait_reason == OS_WAIT_SEMAPHORE) {
                complete_semaphore_wait(task, OS_TIMEOUT);
            } else {
                task->wait_reason = OS_WAIT_NONE;
                task->state = OS_TASK_READY;
            }
        }
    }
    request_context_switch();
    __set_PRIMASK(primask);
}

uint32_t os_time_ms(void)
{
    return os_ticks_ms;
}

OsResult os_semaphore_init(OsSemaphore *semaphore, uint32_t initial, uint32_t maximum)
{
    /*
     * get_IPSR() != 0U indicates an exception context, handle mode.
     * This function must be called from thread context only.
     */
    if (__get_IPSR() != 0U || semaphore == NULL || maximum == 0U || initial > maximum) {
        return OS_INVALID;
    }
    semaphore->count = initial;
    semaphore->max_count = maximum;
    semaphore->waiters = NULL;
    return OS_SUCCESS;
}

OsResult os_semaphore_take(OsSemaphore *semaphore, uint32_t timeout_ms)
{
    if (__get_IPSR() != 0U || !semaphore_valid(semaphore) ||
        (timeout_ms > OS_WAIT_MAX_MS && timeout_ms != OS_WAIT_FOREVER)) {
        return OS_INVALID;
    }

    // Enter critical section to safely manipulate semaphore and task state.
    const uint32_t primask = __get_PRIMASK(); // Save current interrupt state.
    __disable_irq(); // set PRIMASK to 1 to disable interrupts to enter critical section.

    // At this point, interrupts are disabled and we can safely manipulate the semaphore and task state.
    OsTaskControlBlock * const task = os_current_task;
    OsResult result;

    // Validate the current task context before attempting to take the semaphore.
    if (task == NULL || task == &os_idle_task || task->state != OS_TASK_READY) {
        result = OS_INVALID;
    } else if (semaphore->count != 0U) {
        // Semaphore is available, decrement the count and proceed.
        --semaphore->count;
        result = OS_SUCCESS;
    } else if (timeout_ms == 0U) {
        result = OS_TIMEOUT;
    } else if (primask != 0U || __get_BASEPRI() != 0U || __get_FAULTMASK() != 0U) {
        // Ensure that PRIMASK, BASEPRI, and FAULTMASK are clear before blocking.
        result = OS_INVALID;
    } else {
        // Prepare the task to block on the semaphore and set up its wait parameters.
        task->wait_reason = OS_WAIT_SEMAPHORE;
        task->wait_finite = timeout_ms != OS_WAIT_FOREVER;
        task->wake_tick = os_ticks_ms + timeout_ms;
        task->wait_semaphore = semaphore;
        task->wait_result = OS_TIMEOUT;
        enqueue_waiter(semaphore, task);
        task->state = OS_TASK_BLOCKED;
        request_context_switch(); // PendSV pending but masked
        __set_PRIMASK(primask);   // Restore previous interrupt state, PendSV can now execute.
        __ISB();                  // Synchronize the instruction stream after changing PRIMASK.

        // PendSV postpones the return from this function until the task is resumed.
        return task->wait_result;
    }

    __set_PRIMASK(primask);
    return result;
}

OsResult os_semaphore_give(OsSemaphore *semaphore)
{
    if (__get_IPSR() != 0U || !semaphore_valid(semaphore)) {
        return OS_INVALID;
    }

    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    OsTaskControlBlock * const task = os_current_task;
    OsResult result = OS_SUCCESS;
    if (task == NULL || task == &os_idle_task || task->state != OS_TASK_READY) {
        result = OS_INVALID;
    } else if (semaphore->waiters != NULL) {
        // There are tasks waiting on the semaphore, complete the wait for the first waiter.
        complete_semaphore_wait(semaphore->waiters, OS_SUCCESS);
        request_context_switch();
    } else if (semaphore->count == semaphore->max_count) {
        result = OS_OVERFLOW;
    } else {
        ++semaphore->count;
    }
    __set_PRIMASK(primask);
    return result;
}

uint32_t *os_select_next(void)
{
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();

    OsTaskControlBlock * const next = find_next_ready_task();

    /* Only a committed selection consumes a turn; other priorities keep their order. */
    for (uint32_t id = 0U; id < os_task_count; ++id) {
        if (os_task_order[id] == next) {
            for (uint32_t following = id + 1U; following < os_task_count; ++following) {
                os_task_order[following - 1U] = os_task_order[following];
            }
            os_task_order[os_task_count - 1U] = next;
            break;
        }
    }

    os_current_task = next;
    uint32_t * const saved_sp = next->saved_sp;
    __set_PRIMASK(primask);
    return saved_sp;
}

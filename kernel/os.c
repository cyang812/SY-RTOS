#include <stddef.h>
#include "stm32f7xx.h"
#include "os.h"

#if OS_ENABLE_FPU
#if defined(__ICCARM__) && !defined(__ARMVFP__)
#error "OS_ENABLE_FPU=1 requires enabling FPU code generation in IAR (VFPv5 single precision)."
#endif
#else
#if defined(__ICCARM__) && defined(__ARMVFP__)
#error "FPU code generation is enabled in IAR, but OS_ENABLE_FPU is 0. Define OS_ENABLE_FPU=1 for both C and assembly."
#endif
#endif

// ---------------------------------------------------------------------------
// file-local definitions and constants
// ---------------------------------------------------------------------------
#define OS_TICK_HZ           1000U
#define OS_IDLE_PRIORITY     UINT32_MAX
#define OS_STACK_PATTERN     0xA5A5A5A5UL

typedef enum {
    OS_TASK_READY,
    OS_TASK_BLOCKED
} OsTaskState;

typedef enum {
    OS_WAIT_NONE,
    OS_WAIT_DELAY,
    OS_WAIT_SEMAPHORE,
    OS_WAIT_MUTEX,
    OS_WAIT_EVENT
} OsWaitReason;

typedef struct OsTaskControlBlock {
    /* Must remain first: the exception handlers access this at offset zero. */
    uint32_t * volatile saved_sp;
    uint32_t *stack_base;
    uint32_t stack_size;
    const char *name;
    uint32_t priority;
    uint32_t effective_priority;
    volatile uint32_t wake_tick;
    volatile OsTaskState state;
    OsWaitReason wait_reason;
    bool wait_finite;
    OsSemaphore *wait_semaphore;
    OsMutex *wait_mutex;
    OsEventFlags *wait_events;
    uint32_t wait_event_mask;
    OsEventMode wait_event_mode;
    bool wait_event_clear;
    volatile uint32_t wait_event_bits;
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
        if (task->state == OS_TASK_READY &&
            task->effective_priority < next->effective_priority) {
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

static bool mutex_valid(const OsMutex *mutex)
{
    return mutex != NULL &&
           (mutex->type == OS_MUTEX_NORMAL || mutex->type == OS_MUTEX_RECURSIVE) &&
           ((mutex->owner == NULL && mutex->depth == 0U && mutex->waiters == NULL) ||
            (mutex->owner != NULL && mutex->depth != 0U &&
             (mutex->type == OS_MUTEX_RECURSIVE || mutex->depth == 1U)));
}

static bool application_task_ready(const OsTaskControlBlock *task)
{
    return task != NULL && task != &os_idle_task && task->state == OS_TASK_READY;
}

static bool signaling_isr(void)
{
    /* IPSR numbers: SysTick is 15; external IRQs start at 16. */
    const uint32_t exception = __get_IPSR();
    return exception == 15U || exception >= 16U;
}

/* Keep enqueue order stable even when donation changes a waiter's priority. */
static void enqueue_waiter(OsTaskControlBlock **link, OsTaskControlBlock *task)
{
    while (*link != NULL) {
        link = &(*link)->wait_next;
    }
    task->wait_next = *link;
    *link = task;
}

static OsTaskControlBlock *highest_priority_waiter(OsTaskControlBlock *head)
{
    OsTaskControlBlock *next = head;
    for (OsTaskControlBlock *task = head; task != NULL; task = task->wait_next) {
        if (task->effective_priority < next->effective_priority) {
            next = task;
        }
    }
    return next;
}

static void unlink_waiter(OsTaskControlBlock **link, OsTaskControlBlock *task)
{
    while (*link != task) {
        link = &(*link)->wait_next;
    }
    *link = task->wait_next;
    task->wait_next = NULL;
}

static void finish_wait(OsTaskControlBlock *task, OsResult result)
{
    task->wait_semaphore = NULL;
    task->wait_mutex = NULL;
    task->wait_events = NULL;
    task->wait_reason = OS_WAIT_NONE;
    task->wait_finite = false;
    task->wait_result = result;
    task->state = OS_TASK_READY;
}

/* Rebuild from assigned priorities so withdrawn donations cannot sustain each
 * other. Each pass propagates one edge; at most task_count edges can matter.
 * Scanning waiting tasks accounts for all owned mutexes without an object registry. */
static void recompute_priorities(void)
{
    for (uint32_t id = 0U; id < os_task_count; ++id) {
        os_tasks[id].effective_priority = os_tasks[id].priority;
    }
    for (uint32_t pass = 0U; pass < os_task_count; ++pass) {
        bool changed = false;
        for (uint32_t id = 0U; id < os_task_count; ++id) {
            OsTaskControlBlock * const task = &os_tasks[id];
            if (task->state == OS_TASK_BLOCKED && task->wait_reason == OS_WAIT_MUTEX) {
                OsTaskControlBlock * const owner = task->wait_mutex->owner;
                if (task->effective_priority < owner->effective_priority) {
                    owner->effective_priority = task->effective_priority;
                    changed = true;
                }
            }
        }
        if (!changed) {
            break;
        }
    }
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
    unlink_waiter(&task->wait_semaphore->waiters, task);
    finish_wait(task, result);
}

/* Call with interrupts masked; task and ISR entry points share completion. */
static OsResult give_semaphore(OsSemaphore *semaphore)
{
    if (!semaphore_valid(semaphore)) {
        return OS_INVALID;
    }
    if (semaphore->waiters != NULL) {
        complete_semaphore_wait(highest_priority_waiter(semaphore->waiters), OS_SUCCESS);
        request_context_switch();
    } else if (semaphore->count == semaphore->max_count) {
        return OS_OVERFLOW;
    } else {
        ++semaphore->count;
    }
    return OS_SUCCESS;
}

static uint32_t matching_events(uint32_t bits, uint32_t mask, OsEventMode mode)
{
    const uint32_t matched = bits & mask;
    return mode == OS_EVENT_ANY || matched == mask ? matched : 0U;
}

/* All waiters see the same set, including those consuming overlapping bits. */
static void set_events(OsEventFlags *events, uint32_t mask)
{
    const uint32_t snapshot = events->bits | mask;
    uint32_t consumed = 0U;
    OsTaskControlBlock **link = &events->waiters;
    bool awakened = false;
    while (*link != NULL) {
        OsTaskControlBlock * const task = *link;
        const uint32_t matched = matching_events(snapshot, task->wait_event_mask,
                                                task->wait_event_mode);
        if (matched == 0U) {
            link = &task->wait_next;
        } else {
            if (task->wait_event_clear) {
                consumed |= matched;
            }
            *link = task->wait_next;
            task->wait_next = NULL;
            task->wait_event_bits = matched;
            finish_wait(task, OS_SUCCESS);
            awakened = true;
        }
    }
    events->bits = snapshot & ~consumed;
    if (awakened) {
        request_context_switch();
    }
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

#if OS_ENABLE_FPU
    /* Initial EXC_RETURN: Thread mode, PSP, basic integer frame (no FP context yet). */
    *--sp = 0xFFFFFFFDU;
#endif

    /* PendSV's software frame: R11 down to R4 as the pointer descends. */
    for (uint32_t i = 0U; i < 8U; ++i) {
        *--sp = 0U;
    }

    // Return the updated stack pointer, which is the new top of the stack after reserving
    // the software frame (R4-R11, plus EXC_RETURN when FPU is enabled) and hardware frame.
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
    task->effective_priority = priority;
    task->wake_tick = 0U;
    task->state = OS_TASK_READY;
    task->wait_reason = OS_WAIT_NONE;
    task->wait_finite = false;
    task->wait_semaphore = NULL;
    task->wait_mutex = NULL;
    task->wait_events = NULL;
    task->wait_event_mask = 0U;
    task->wait_event_mode = OS_EVENT_ANY;
    task->wait_event_clear = false;
    task->wait_event_bits = 0U;
    task->wait_next = NULL;
    task->wait_result = OS_SUCCESS;

    for (uint32_t word = 0U; word < task->stack_size; ++word) {
        stack[word] = OS_STACK_PATTERN;
    }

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
#if OS_ENABLE_FPU
    /* Enable CP10/CP11 full access and automatic lazy FP state preservation. */
    SCB->CPACR |= (0xFU << 20);
    FPU->FPCCR |= FPU_FPCCR_ASPEN_Msk | FPU_FPCCR_LSPEN_Msk;
    __DSB();
    __ISB();
#endif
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
#if OS_ENABLE_FPU
    /* Discard any boot-time FP context so SVC 0 does not arm lazy stacking on boot MSP. */
    __set_CONTROL(__get_CONTROL() & ~CONTROL_FPCA_Msk);
    __ISB();
#endif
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
    bool priorities_changed = false;

    for (uint32_t id = 0U; id < os_task_count; ++id) {
        OsTaskControlBlock * const task = &os_tasks[id];
        if (task->state == OS_TASK_BLOCKED &&
            (task->wait_reason == OS_WAIT_DELAY || task->wait_finite) &&
            (uint32_t)(now - task->wake_tick) < 0x80000000U) {
            if (task->wait_reason == OS_WAIT_SEMAPHORE) {
                complete_semaphore_wait(task, OS_TIMEOUT);
            } else if (task->wait_reason == OS_WAIT_MUTEX) {
                unlink_waiter(&task->wait_mutex->waiters, task);
                finish_wait(task, OS_TIMEOUT);
                priorities_changed = true;
            } else if (task->wait_reason == OS_WAIT_EVENT) {
                unlink_waiter(&task->wait_events->waiters, task);
                task->wait_event_bits = 0U;
                finish_wait(task, OS_TIMEOUT);
            } else {
                task->wait_reason = OS_WAIT_NONE;
                task->state = OS_TASK_READY;
            }
        }
    }
    if (priorities_changed) {
        recompute_priorities();
    }
    request_context_switch();
    __set_PRIMASK(primask);
}

uint32_t os_time_ms(void)
{
    return os_ticks_ms;
}

uint32_t os_stack_count(void)
{
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    const uint32_t count = os_idle_task.stack_base == NULL ? 0U : os_task_count + 1U;
    __set_PRIMASK(primask);
    return count;
}

bool os_stack_usage(uint32_t index, OsStackUsage *usage)
{
    if (usage == NULL) {
        return false;
    }

    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    const uint32_t task_count = os_task_count;
    const bool ready = os_idle_task.stack_base != NULL;
    const OsTaskControlBlock *task = NULL;
    if (ready && index <= task_count) {
        task = index < task_count ? &os_tasks[index] : &os_idle_task;
    }
    const volatile uint32_t * const stack_base = task != NULL ? task->stack_base : NULL;
    const uint32_t stack_words = task != NULL ? task->stack_size : 0U;
    const char * const name = task != NULL ? task->name : NULL;
    __set_PRIMASK(primask);

    if (stack_base == NULL || stack_words == 0U) {
        return false;
    }

    uint32_t free_words = 0U;
    while (free_words < stack_words && stack_base[free_words] == OS_STACK_PATTERN) {
        ++free_words;
    }

    const uint32_t stack_bytes = stack_words * (uint32_t)sizeof(uint32_t);
    const uint32_t free_bytes = free_words * (uint32_t)sizeof(uint32_t);
    usage->name = name;
    usage->stack_bytes = stack_bytes;
    usage->used_bytes = stack_bytes - free_bytes;
    usage->free_bytes = free_bytes;
    return true;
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
    if (__get_IPSR() != 0U ||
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
    if (!application_task_ready(task) || !semaphore_valid(semaphore)) {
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
        enqueue_waiter(&semaphore->waiters, task);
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
    if (__get_IPSR() != 0U) {
        return OS_INVALID;
    }

    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    const OsResult result = application_task_ready(os_current_task) ?
                            give_semaphore(semaphore) : OS_INVALID;
    __set_PRIMASK(primask);
    return result;
}

OsResult os_semaphore_give_from_isr(OsSemaphore *semaphore)
{
    if (!signaling_isr()) {
        return OS_INVALID;
    }
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    const OsResult result = give_semaphore(semaphore);
    __set_PRIMASK(primask);
    return result;
}

OsResult os_mutex_init(OsMutex *mutex, OsMutexType type)
{
    if (__get_IPSR() != 0U || mutex == NULL ||
        (type != OS_MUTEX_NORMAL && type != OS_MUTEX_RECURSIVE)) {
        return OS_INVALID;
    }
    mutex->owner = NULL;
    mutex->waiters = NULL;
    mutex->depth = 0U;
    mutex->type = type;
    return OS_SUCCESS;
}

OsResult os_mutex_lock(OsMutex *mutex, uint32_t timeout_ms)
{
    // same as os_semaphore_take, ensure is not from an interrupt context and validate timeout
    if (__get_IPSR() != 0U || !(mutex_valid(mutex)) ||
        (timeout_ms > OS_WAIT_MAX_MS && timeout_ms != OS_WAIT_FOREVER)) {
        return OS_INVALID;
    }

    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    OsTaskControlBlock * const task = os_current_task;
    OsResult result = OS_SUCCESS;
    if (task == NULL || task == &os_idle_task ||
        task->state != OS_TASK_READY) {
        result = OS_INVALID;
    } else if (mutex->owner == NULL) {
        mutex->owner = task;
        mutex->depth = 1U;
    } else if (mutex->owner == task) {
        if (mutex->type != OS_MUTEX_RECURSIVE) {
            result = OS_INVALID;
        } else if (mutex->depth == UINT32_MAX) {
            result = OS_OVERFLOW;
        } else {
            ++mutex->depth;
        }
    } else if (timeout_ms == 0U) {
        result = OS_TIMEOUT;
    } else if (primask != 0U || __get_BASEPRI() != 0U || __get_FAULTMASK() != 0U) {
        result = OS_INVALID;
    } else {
        task->wait_reason = OS_WAIT_MUTEX;
        task->wait_finite = timeout_ms != OS_WAIT_FOREVER;
        task->wake_tick = os_ticks_ms + timeout_ms;
        task->wait_mutex = mutex;
        task->wait_result = OS_TIMEOUT;
        enqueue_waiter(&mutex->waiters, task);
        task->state = OS_TASK_BLOCKED;
        recompute_priorities();
        request_context_switch();
        __set_PRIMASK(primask);
        __ISB();
        return task->wait_result;
    }
    __set_PRIMASK(primask);
    return result;
}

OsResult os_mutex_unlock(OsMutex *mutex)
{
    if (__get_IPSR() != 0U) {
        return OS_INVALID;
    }
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    OsTaskControlBlock * const task = os_current_task;
    OsResult result = OS_SUCCESS;
    if (!mutex_valid(mutex) || task == NULL || task == &os_idle_task ||
        task->state != OS_TASK_READY || mutex->owner != task) {
        result = OS_INVALID;
    } else if (mutex->depth > 1U) {
        --mutex->depth;
    } else {
        OsTaskControlBlock * const next = highest_priority_waiter(mutex->waiters);
        mutex->owner = next;
        mutex->depth = next == NULL ? 0U : 1U;
        if (next != NULL) {
            unlink_waiter(&mutex->waiters, next);
            finish_wait(next, OS_SUCCESS);
        }
        recompute_priorities();
        request_context_switch();
    }
    __set_PRIMASK(primask);
    return result;
}

OsResult os_event_init(OsEventFlags *events, uint32_t initial)
{
    if (__get_IPSR() != 0U || events == NULL) {
        return OS_INVALID;
    }
    events->bits = initial;
    events->waiters = NULL;
    return OS_SUCCESS;
}

OsResult os_event_wait(OsEventFlags *events, uint32_t mask, OsEventMode mode,
                       bool clear_on_success, uint32_t timeout_ms, uint32_t *matched)
{
    if (__get_IPSR() != 0U || events == NULL || matched == NULL || mask == 0U ||
        (mode != OS_EVENT_ANY && mode != OS_EVENT_ALL) ||
        (timeout_ms > OS_WAIT_MAX_MS && timeout_ms != OS_WAIT_FOREVER)) {
        return OS_INVALID;
    }
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    OsTaskControlBlock * const task = os_current_task;
    OsResult result = OS_SUCCESS;
    if (!application_task_ready(task)) {
        result = OS_INVALID;
    } else {
        const uint32_t bits = matching_events(events->bits, mask, mode);
        if (bits != 0U) {
            if (clear_on_success) {
                events->bits &= ~bits;
            }
            *matched = bits;
        } else if (timeout_ms == 0U) {
            *matched = 0U;
            result = OS_TIMEOUT;
        } else if (primask != 0U || __get_BASEPRI() != 0U || __get_FAULTMASK() != 0U) {
            result = OS_INVALID;
        } else {
            task->wait_reason = OS_WAIT_EVENT;
            task->wait_finite = timeout_ms != OS_WAIT_FOREVER;
            task->wake_tick = os_ticks_ms + timeout_ms;
            task->wait_events = events;
            task->wait_event_mask = mask;
            task->wait_event_mode = mode;
            task->wait_event_clear = clear_on_success;
            task->wait_event_bits = 0U;
            task->wait_result = OS_TIMEOUT;
            enqueue_waiter(&events->waiters, task);
            task->state = OS_TASK_BLOCKED;
            request_context_switch();
            __set_PRIMASK(primask);
            __ISB();
            *matched = task->wait_event_bits;
            return task->wait_result;
        }
    }
    __set_PRIMASK(primask);
    return result;
}

OsResult os_event_set(OsEventFlags *events, uint32_t mask)
{
    if (__get_IPSR() != 0U || events == NULL || mask == 0U) {
        return OS_INVALID;
    }
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    const OsResult result = application_task_ready(os_current_task) ? OS_SUCCESS : OS_INVALID;
    if (result == OS_SUCCESS) {
        set_events(events, mask);
    }
    __set_PRIMASK(primask);
    return result;
}

OsResult os_event_clear(OsEventFlags *events, uint32_t mask)
{
    if (__get_IPSR() != 0U || events == NULL || mask == 0U) {
        return OS_INVALID;
    }
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    const OsResult result = application_task_ready(os_current_task) ? OS_SUCCESS : OS_INVALID;
    if (result == OS_SUCCESS) {
        events->bits &= ~mask;
    }
    __set_PRIMASK(primask);
    return result;
}

OsResult os_event_set_from_isr(OsEventFlags *events, uint32_t mask)
{
    if (!signaling_isr() || events == NULL || mask == 0U) {
        return OS_INVALID;
    }
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    set_events(events, mask);
    __set_PRIMASK(primask);
    return OS_SUCCESS;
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

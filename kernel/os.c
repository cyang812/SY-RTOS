#include <stddef.h>
#include "stm32f7xx.h"
#include "os.h"

#if __FPU_USED != 0U
#error "Only basic integer exception frames are supported."
#endif

_Static_assert(sizeof(uint32_t) == 4U, "Context words must be 32 bits.");
_Static_assert(sizeof(void *) == 4U, "This port requires 32-bit pointers.");
_Static_assert(offsetof(OsTask, saved_sp) == 0U, "Assembly stores saved_sp at offset 0.");
_Static_assert(sizeof(OsContext) == 64U, "A basic saved context is 16 words.");
_Static_assert(offsetof(OsContext, r0) == 32U, "Hardware frame follows r4-r11.");
_Static_assert(offsetof(OsContext, pc) == 56U, "Stacked PC offset must match Arm.");
_Static_assert(offsetof(OsContext, xpsr) == 60U, "Stacked xPSR offset must match Arm.");
_Static_assert((OS_STACK_WORDS * sizeof(uint32_t)) % 8U == 0U,
               "Every task stack top must be 8-byte aligned.");
_Static_assert(OS_STACK_WORDS >= OS_STACK_GUARD_WORDS + 16U,
               "A stack must fit its guard and initial basic context.");

OsTask os_tasks[OS_TASK_COUNT];
__ALIGNED(8) uint32_t os_task_stacks[OS_TASK_COUNT][OS_STACK_WORDS];
OsTask * volatile os_current_task;
OsDebug os_debug;
OsFault os_fault;

/* These entry points are called only by the assembly port. */
uint32_t *os_start_first(uint32_t exc_return, uint32_t handler_msp);
uint32_t *os_select_next(uint32_t exc_return, uint32_t handler_msp);
__NO_RETURN void os_bad_context(void);
__NO_RETURN void os_task_returned(void);
__NO_RETURN void os_port_start(void);

static void validate_guard(const OsTask *task)
{
    for (uint32_t i = 0U; i < OS_STACK_GUARD_WORDS; ++i) {
        if (task->stack_bottom[i] != OS_STACK_GUARD) {
            os_panic(OS_FAULT_STACK);
        }
    }
}

static void validate_frame(const OsTask *task)
{
    const uintptr_t sp = (uintptr_t)task->saved_sp;
    const uintptr_t bottom = (uintptr_t)(task->stack_bottom + OS_STACK_GUARD_WORDS);
    const uintptr_t top = (uintptr_t)task->stack_top;

    validate_guard(task);
    if ((sp & 7U) != 0U || sp < bottom || sp > top - sizeof(OsContext)) {
        os_panic(OS_FAULT_STACK);
    }

    const OsContext * const frame = (const OsContext *)sp;
    const uint32_t padding = (frame->xpsr & (1U << 9)) != 0U ? 4U : 0U;

    if ((frame->xpsr & (1U << 24)) == 0U ||
        (frame->xpsr & 0x1FFU) != 0U ||
        frame->pc < FLASH_BASE || frame->pc > FLASH_END ||
        sp + sizeof(OsContext) + padding > top) {
        os_panic(OS_FAULT_FRAME);
    }
}

static void create_task(uint32_t id, OsTaskEntry entry)
{
    OsTask * const task = &os_tasks[id];
    uint32_t * const stack = os_task_stacks[id];

    task->stack_bottom = stack;
    task->stack_top = stack + OS_STACK_WORDS;
    task->id = id;
    task->register_tag = id == 0U ? 0xA0000000U : 0xB0000000U;
    task->state = OS_TASK_READY;
    task->yield_count = 0U;
    task->dispatch_count = 0U;
    task->iterations = 0U;
    task->register_checks = 0U;
    task->register_failure = 0U;
    task->work = task->register_tag | 1U;

    for (uint32_t i = 0U; i < OS_STACK_WORDS; ++i) {
        stack[i] = i < OS_STACK_GUARD_WORDS ? OS_STACK_GUARD : OS_STACK_FILL;
    }

    OsContext * const frame = (OsContext *)(task->stack_top - 16U);
    frame->r4 = task->register_tag + 4U;
    frame->r5 = task->register_tag + 5U;
    frame->r6 = task->register_tag + 6U;
    frame->r7 = task->register_tag + 7U;
    frame->r8 = task->register_tag + 8U;
    frame->r9 = task->register_tag + 9U;
    frame->r10 = task->register_tag + 10U;
    frame->r11 = task->register_tag + 11U;
    frame->r0 = (uint32_t)(uintptr_t)task;
    frame->r1 = 0x11111111U;
    frame->r2 = 0x22222222U;
    frame->r3 = 0x33333333U;
    frame->r12 = 0x12121212U;
    frame->lr = (uint32_t)(uintptr_t)os_task_returned;
    frame->pc = (uint32_t)(uintptr_t)entry & ~1U;
    frame->xpsr = 1U << 24;
    task->saved_sp = (uint32_t *)frame;
    validate_frame(task);
}

void os_init(OsTaskEntry first, OsTaskEntry second)
{
    if (__get_IPSR() != 0U || __get_CONTROL() != 0U ||
        os_debug.started != 0U || first == NULL || second == NULL) {
        os_panic(OS_FAULT_CONTEXT);
    }

    __disable_irq();
    SysTick->CTRL = 0U;
    SysTick->LOAD = 0U;
    SysTick->VAL = 0U;
    SCB->ICSR = SCB_ICSR_PENDSVCLR_Msk | SCB_ICSR_PENDSTCLR_Msk;
    SCB->CCR |= SCB_CCR_STKALIGN_Msk;
    NVIC_SetPriorityGrouping(0U);
    NVIC_SetPriority(SVCall_IRQn, 0U);
    NVIC_SetPriority(PendSV_IRQn, (1U << __NVIC_PRIO_BITS) - 1U);

    create_task(0U, first);
    create_task(1U, second);
    os_current_task = &os_tasks[0];
}

__NO_RETURN void os_start(void)
{
    if (os_current_task != &os_tasks[0] || os_debug.started != 0U ||
        __get_IPSR() != 0U || __get_CONTROL() != 0U) {
        os_panic(OS_FAULT_CONTEXT);
    }

    __set_BASEPRI(0U);
    __set_FAULTMASK(0U);
    __enable_irq();
    os_port_start();
}

uint32_t *os_start_first(uint32_t exc_return, uint32_t handler_msp)
{
    if (exc_return != 0xFFFFFFF9U || __get_IPSR() != 11U ||
        os_debug.started != 0U || os_current_task != &os_tasks[0]) {
        os_panic(OS_FAULT_CONTEXT);
    }

    validate_frame(os_current_task);
    os_debug.start_exc_return = exc_return;
    os_debug.handler_msp = handler_msp;
    os_debug.incoming_id = 0U;
    os_debug.incoming_saved_sp = os_current_task->saved_sp;
    os_debug.started = 1U;
    os_current_task->state = OS_TASK_RUNNING;
    os_current_task->dispatch_count = 1U;
    return os_current_task->saved_sp;
}

uint32_t *os_select_next(uint32_t exc_return, uint32_t handler_msp)
{
    if (exc_return != 0xFFFFFFFDU || __get_IPSR() != 14U ||
        os_debug.started != 1U ||
        (os_current_task != &os_tasks[0] && os_current_task != &os_tasks[1])) {
        os_panic(OS_FAULT_CONTEXT);
    }

    OsTask * const outgoing = os_current_task;
    OsTask * const incoming = outgoing == &os_tasks[0] ? &os_tasks[1] : &os_tasks[0];
    if (outgoing->state != OS_TASK_RUNNING || incoming->state != OS_TASK_READY) {
        os_panic(OS_FAULT_CONTEXT);
    }
    validate_frame(outgoing);
    validate_frame(incoming);

    ++outgoing->yield_count;
    outgoing->state = OS_TASK_READY;
    incoming->state = OS_TASK_RUNNING;
    ++incoming->dispatch_count;
    ++os_debug.switches;
    os_debug.last_exc_return = exc_return;
    os_debug.handler_msp = handler_msp;
    os_debug.outgoing_id = outgoing->id;
    os_debug.incoming_id = incoming->id;
    os_debug.outgoing_saved_sp = outgoing->saved_sp;
    os_debug.incoming_saved_sp = incoming->saved_sp;
    os_current_task = incoming;
    return incoming->saved_sp;
}

void os_checkpoint(OsTask *task)
{
    const uint32_t control = __get_CONTROL();
    const uint32_t psp = __get_PSP();
    const uint32_t msp = __get_MSP();
    const uint32_t ipsr = __get_IPSR();
    const uint32_t primask = __get_PRIMASK();
    const uint32_t basepri = __get_BASEPRI();
    const uint32_t faultmask = __get_FAULTMASK();

    os_debug.last_thread_control = control;
    os_debug.last_thread_psp = psp;
    os_debug.last_thread_msp = msp;
    os_debug.last_thread_ipsr = ipsr;
    os_debug.last_thread_primask = primask;
    os_debug.last_thread_basepri = basepri;
    os_debug.last_thread_faultmask = faultmask;

    if (os_debug.started != 1U || task != os_current_task ||
        task->state != OS_TASK_RUNNING || control != 2U || ipsr != 0U ||
        primask != 0U || basepri != 0U || faultmask != 0U) {
        os_panic(OS_FAULT_CONTEXT);
    }
    if ((psp & 7U) != 0U ||
        psp < (uintptr_t)(task->stack_bottom + OS_STACK_GUARD_WORDS) ||
        psp > (uintptr_t)task->stack_top) {
        os_panic(OS_FAULT_STACK);
    }
    validate_guard(task);
}

__NO_RETURN void os_panic(OsFaultCode code)
{
    __disable_irq();
    os_fault.code = (uint32_t)code;
    os_fault.ipsr = __get_IPSR();
    os_fault.control = __get_CONTROL();
    os_fault.psp = __get_PSP();
    os_fault.msp = __get_MSP();
    os_fault.cfsr = SCB->CFSR;
    os_fault.hfsr = SCB->HFSR;
    os_fault.mmfar = SCB->MMFAR;
    os_fault.bfar = SCB->BFAR;
    for (;;) {
        __NOP();
    }
}

__NO_RETURN void os_bad_context(void)
{
    os_panic(OS_FAULT_CONTEXT);
}

__NO_RETURN void os_task_returned(void)
{
    os_panic(OS_FAULT_TASK_RETURNED);
}

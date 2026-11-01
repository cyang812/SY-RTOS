#ifndef OS_H
#define OS_H

#include <stdint.h>
#include "cmsis_compiler.h"

#define OS_TASK_COUNT       2U
#define OS_STACK_WORDS      256U
#define OS_STACK_GUARD_WORDS 8U
#define OS_STACK_FILL       0xA5A5A5A5U
#define OS_STACK_GUARD      0xDEADBEEFU

enum {
    OS_TASK_READY = 0U,
    OS_TASK_RUNNING = 1U
};

typedef enum {
    OS_FAULT_NONE = 0,
    OS_FAULT_CONTEXT,
    OS_FAULT_STACK,
    OS_FAULT_FRAME,
    OS_FAULT_TASK_RETURNED,
    OS_FAULT_REGISTER,
    OS_FAULT_EXCEPTION,
    OS_FAULT_BOARD
} OsFaultCode;

typedef struct {
    uint32_t r4;
    uint32_t r5;
    uint32_t r6;
    uint32_t r7;
    uint32_t r8;
    uint32_t r9;
    uint32_t r10;
    uint32_t r11;
    uint32_t r0;
    uint32_t r1;
    uint32_t r2;
    uint32_t r3;
    uint32_t r12;
    uint32_t lr;
    uint32_t pc;
    uint32_t xpsr;
} OsContext;

typedef struct OsTask {
    uint32_t * volatile saved_sp;
    uint32_t *stack_bottom;
    uint32_t *stack_top;
    uint32_t id;
    uint32_t register_tag;
    volatile uint32_t state;
    volatile uint32_t yield_count;
    volatile uint32_t dispatch_count;
    volatile uint32_t iterations;
    volatile uint32_t register_checks;
    volatile uint32_t register_failure;
    volatile uint32_t work;
} OsTask;

typedef void (*OsTaskEntry)(OsTask *task);

typedef struct {
    volatile uint32_t started;
    volatile uint32_t switches;
    volatile uint32_t start_exc_return;
    volatile uint32_t last_exc_return;
    volatile uint32_t handler_msp;
    volatile uint32_t outgoing_id;
    volatile uint32_t incoming_id;
    uint32_t * volatile outgoing_saved_sp;
    uint32_t * volatile incoming_saved_sp;
    volatile uint32_t last_thread_control;
    volatile uint32_t last_thread_psp;
    volatile uint32_t last_thread_msp;
    volatile uint32_t last_thread_ipsr;
    volatile uint32_t last_thread_primask;
    volatile uint32_t last_thread_basepri;
    volatile uint32_t last_thread_faultmask;
} OsDebug;

typedef struct {
    volatile uint32_t code;
    volatile uint32_t ipsr;
    volatile uint32_t control;
    volatile uint32_t psp;
    volatile uint32_t msp;
    volatile uint32_t cfsr;
    volatile uint32_t hfsr;
    volatile uint32_t mmfar;
    volatile uint32_t bfar;
} OsFault;

extern OsTask os_tasks[OS_TASK_COUNT];
extern uint32_t os_task_stacks[OS_TASK_COUNT][OS_STACK_WORDS];
extern OsTask * volatile os_current_task;
extern OsDebug os_debug;
extern OsFault os_fault;

void os_init(OsTaskEntry first, OsTaskEntry second);
__NO_RETURN void os_start(void);
void os_yield(void);
void os_checkpoint(OsTask *task);
__NO_RETURN void os_panic(OsFaultCode code);

#endif

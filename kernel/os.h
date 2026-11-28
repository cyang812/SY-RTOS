#ifndef OS_H
#define OS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "os_config.h"

typedef void (*OsTaskEntry)(void *argument);

#define OS_WAIT_FOREVER UINT32_MAX
#define OS_WAIT_MAX_MS  0x7FFFFFFFU

typedef enum {
    OS_SUCCESS,
    OS_TIMEOUT,
    OS_INVALID,
    OS_OVERFLOW
} OsResult;

struct OsTaskControlBlock;
typedef struct {
    uint32_t count;
    uint32_t max_count;
    struct OsTaskControlBlock *waiters;
} OsSemaphore;

#define OS_SEMAPHORE_INITIALIZER(initial, maximum) { (initial), (maximum), NULL }

typedef enum {
    OS_MUTEX_NORMAL,
    OS_MUTEX_RECURSIVE
} OsMutexType;

typedef struct {
    struct OsTaskControlBlock *owner;
    struct OsTaskControlBlock *waiters;
    uint32_t depth;
    OsMutexType type;
} OsMutex;

#define OS_MUTEX_INITIALIZER { NULL, NULL, 0U, OS_MUTEX_NORMAL }
#define OS_RECURSIVE_MUTEX_INITIALIZER { NULL, NULL, 0U, OS_MUTEX_RECURSIVE }

typedef enum {
    OS_EVENT_ANY,
    OS_EVENT_ALL
} OsEventMode;

typedef struct {
    uint32_t bits;
    struct OsTaskControlBlock *waiters;
} OsEventFlags;

#define OS_EVENT_FLAGS_INITIALIZER(initial) { (initial), NULL }

typedef struct {
    const char *name;
    uint32_t stack_bytes;
    uint32_t used_bytes;
    uint32_t free_bytes;
} OsStackUsage;

void os_init(void);
uint32_t os_time_ms(void);

/* Read-only stack high-water marks; index 0..os_task_count-1 are application
 * tasks and index os_task_count is idle. Returns 0/false before os_init. */
uint32_t os_stack_count(void);
bool os_stack_usage(uint32_t index, OsStackUsage *usage);

/* Smaller numbers run first; mutex inheritance may temporarily boost this
 * assigned priority. UINT32_MAX is reserved for the internal idle task. */
bool os_create_task(OsTaskEntry entry, const char *name, void *argument, uint32_t priority);
void os_start(void);
/* PendSV is requested only if another ready task (or idle) would be selected. */
void os_yield(void);
/* Zero yields; nonzero delays must be less than 0x80000000 milliseconds. */
void os_delay_ms(uint32_t milliseconds);
/* Task-only elapsed-tick polling; SysTick must run. Same duration bound as delay. */
void os_busy_wait_ms(uint32_t milliseconds);

/* Caller-owned, initialized once before use; maximum 1 makes a binary semaphore.
 * Keep the object alive and do not copy, reinitialize, or modify it while in use.
 * Init is permitted before os_start. Init, take, and give are Thread-only. */
OsResult os_semaphore_init(OsSemaphore *semaphore, uint32_t initial, uint32_t maximum);
/* Zero attempts immediately; finite waits are at most OS_WAIT_MAX_MS.
 * Empty immediate attempts and expired waits return OS_TIMEOUT.
 * Blocking requires PRIMASK, BASEPRI, and FAULTMASK to be clear. */
OsResult os_semaphore_take(OsSemaphore *semaphore, uint32_t timeout_ms);
/* Task-only; transfers a token to the highest-effective-priority waiter (FIFO ties),
 * otherwise retains it. A full semaphore returns OS_OVERFLOW unchanged. */
OsResult os_semaphore_give(OsSemaphore *semaphore);
/* Nonblocking ISR-only give: external interrupts or SysTick, after os_start.
 * Not callable from NMI, faults, SVC, or PendSV. Preserves incoming masks;
 * requests PendSV if needed, without switching task context in the handler. */
OsResult os_semaphore_give_from_isr(OsSemaphore *semaphore);

/* Caller-owned storage with the same lifetime rules as semaphores. Thread-only;
 * initialization may precede os_start. Mutexes provide priority inheritance. */
OsResult os_mutex_init(OsMutex *mutex, OsMutexType type);
/* Same timeout/masking rules as semaphore take. Normal self-lock is OS_INVALID;
 * recursive self-lock increments depth, or returns OS_OVERFLOW at UINT32_MAX. */
OsResult os_mutex_lock(OsMutex *mutex, uint32_t timeout_ms);
/* Only the owner may unlock. Final release transfers ownership directly to the
 * highest-effective-priority waiter, FIFO among ties, before making it READY. */
OsResult os_mutex_unlock(OsMutex *mutex);

/* Caller-owned storage and lifetime rules as above; init is Thread-only. */
OsResult os_event_init(OsEventFlags *events, uint32_t initial);
/* Task-only. Nonzero mask; same timeout/masking rules as semaphore take.
 * Caller supplies writable matched storage, valid through return. Success
 * writes all matched requested bits; timeout writes 0. Invalid leaves it
 * unchanged. clear_on_success clears the matched bits in the flag group.
 * Repeated sets coalesce; event flags carry neither counts nor payloads. */
OsResult os_event_wait(OsEventFlags *events, uint32_t mask, OsEventMode mode,
                       bool clear_on_success, uint32_t timeout_ms, uint32_t *matched);
/* Task-only set/clear, nonzero mask. Set evaluates all waiters against one
 * snapshot before clearing the union consumed by successful clear-on-success
 * waits. Several waiters may wake from one set. Clear never completes waits. */
OsResult os_event_set(OsEventFlags *events, uint32_t mask);
OsResult os_event_clear(OsEventFlags *events, uint32_t mask);
/* Same ISR context/masking rules as os_semaphore_give_from_isr. */
OsResult os_event_set_from_isr(OsEventFlags *events, uint32_t mask);

#endif

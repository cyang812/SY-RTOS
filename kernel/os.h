#ifndef OS_H
#define OS_H

#include <stdbool.h>
#include <stdint.h>
#include "os_config.h"

typedef void (*OsTaskEntry)(void *argument);

void os_init(void);
/* Smaller numbers run first; UINT32_MAX is reserved for the internal idle task. */
bool os_create_task(OsTaskEntry entry, const char *name, void *argument, uint32_t priority);
void os_start(void);
/* PendSV is requested only if another ready task (or idle) would be selected. */
void os_yield(void);
/* Zero yields; nonzero delays must be less than 0x80000000 milliseconds. */
void os_delay_ms(uint32_t milliseconds);
/* Task-only elapsed-tick polling; SysTick must run. Same duration bound as delay. */
void os_busy_wait_ms(uint32_t milliseconds);
uint32_t os_time_ms(void);

#endif

#ifndef OS_H
#define OS_H

#include <stdbool.h>
#include <stdint.h>
#include "os_config.h"

typedef void (*OsTaskEntry)(void *argument);

void os_init(void);
bool os_create_task(OsTaskEntry entry, const char *name, void *argument);
void os_start(void);
void os_yield(void);
uint32_t os_time_ms(void);

#endif

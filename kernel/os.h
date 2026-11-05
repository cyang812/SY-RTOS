#ifndef OS_H
#define OS_H

#include <stdint.h>

typedef void (*OsTaskEntry)(uint32_t parameter);

void os_init(void);
void os_create_task(OsTaskEntry entry, uint32_t parameter);
void os_start(void);
void os_yield(void);
uint32_t os_time_ms(void);

#endif

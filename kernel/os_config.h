#ifndef OS_CONFIG_H
#define OS_CONFIG_H

#define OS_MAX_TASKS        10U
#define OS_TASK_STACK_WORDS 256U

#if OS_MAX_TASKS == 0U
#error "OS_MAX_TASKS must be at least one."
#endif

#if OS_TASK_STACK_WORDS < 16U || (OS_TASK_STACK_WORDS % 2U) != 0U
#error "Task stacks must fit the initial frame and keep an 8-byte-aligned top."
#endif

#endif

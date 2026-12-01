#ifndef OS_CONFIG_H
#define OS_CONFIG_H

#ifndef OS_ENABLE_FPU
#define OS_ENABLE_FPU       0
#endif

#if (OS_ENABLE_FPU != 0) && (OS_ENABLE_FPU != 1)
#error "OS_ENABLE_FPU must be 0 or 1."
#endif

/* Keep U-suffixed C configuration checks out of IAR assembler preprocessing. */
#ifndef __IASMARM__

#ifndef OS_MAX_TASKS
#define OS_MAX_TASKS        10U
#endif

#ifndef OS_TASK_STACK_WORDS
#define OS_TASK_STACK_WORDS 256U
#endif

#if OS_MAX_TASKS == 0U
#error "OS_MAX_TASKS must be at least one."
#endif

#if OS_ENABLE_FPU
#if OS_TASK_STACK_WORDS < 52U || (OS_TASK_STACK_WORDS % 2U) != 0U
#error "Task stacks with FPU enabled must fit a full FP frame (52 words) and keep an 8-byte-aligned top."
#endif
#else
#if OS_TASK_STACK_WORDS < 16U || (OS_TASK_STACK_WORDS % 2U) != 0U
#error "Task stacks must fit the initial frame and keep an 8-byte-aligned top."
#endif
#endif

#endif

#endif

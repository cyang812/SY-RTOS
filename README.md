# SY-RTOS: Cortex-M learning kernel

Milestone 1 targets the **STM32F746G-DISCO** (STM32F746NG, Cortex-M7)
with **IAR Embedded Workbench for Arm** and **ST-LINK over SWD**.

It supports up to ten static, privileged tasks by default. Each has its own stack.
An SVC starts the first task; explicit cooperative yields request PendSV,
which saves one task's context and restores the next registered task in
round-robin order. Tasks use PSP and handlers use MSP.

The application-facing interface is `os_init`, `os_create_task`, `os_start`,
`os_yield`, and `os_time_ms`. Register one or more tasks before starting.
Each receives a `void *` argument pointer in its initial R0 register.
Each kernel task control block records its saved SP, stack base, size, and name.
There is no always-on register probe, per-iteration snapshot, task-state
flag, scheduling-statistics collection, stack guards, or panic/fault record.
Only SVC and PendSV are implemented in the assembly file; start and yield
requests are ordinary C functions.

```c
os_init();
if (!os_create_task(led_task, "led3", &led3_arguments) ||
    !os_create_task(led_task, "led2", &led2_arguments)) {
    return 1;
}
os_start();
```

SysTick provides a **1 ms timebase only**. Its handler increments time; it
does not select tasks or request PendSV. A task that never yields still
prevents the other registered tasks from running, even though time keeps advancing.
The 32-bit millisecond counter starts in `os_start` and wraps after about
49.7 days; it does not persist across reset.

There is no tick scheduler, heap, blocking API, IPC, task deletion, MPU
isolation, floating-point context support, or external-memory setup.
Cortex-M7 instruction/data caches stay disabled. The board uses the reset
16 MHz HSI clock. Neither CubeMX nor HAL is required.

The shield LED demo registers the same task function twice: **led3 on
D13/PI1** and **led2 on D12/PB14**. The first toggles every **800 ms** and the
second every **300 ms** (full blink cycles: 1.6 and 0.6 seconds).
Both tasks poll time and explicitly yield while waiting; no blocking delay
is introduced. Cooperative scheduling can delay a toggle if another task
does not yield. PI1 also drives onboard LD1.
Shield power is assumed available; the firmware does not manage VCC or
initialize sensors. The working conditional D-cache shutdown fix is retained.

## Task configuration and arguments

`kernel\os_config.h` defines:

| Setting | Default | Meaning |
|---|---|---|
| `OS_MAX_TASKS` | 10 | Maximum registered tasks |
| `OS_TASK_STACK_WORDS` | 256 | Stack size for every task, in 32-bit words |

The kernel reserves all task stacks statically: the defaults use
10 x 256 x 4 = 10,240 bytes for stack storage, even if fewer tasks are created.
Stack sizes must fit the initial 16-word context and keep each stack top
8-byte aligned. The header checks these configuration requirements at build
time. Changing the header requires rebuilding; there is no heap allocation.

The task interface is:

```c
typedef void (*OsTaskEntry)(void *argument);
bool os_create_task(OsTaskEntry entry, const char *name, void *argument);
```

`os_create_task` returns `false` without adding a task when capacity is
exhausted or `entry`/`name` is null. The application must check the result.
An argument pointer may be null if its task does not need parameters.

To pass multiple values, define an application structure rather than a
variadic parameter list. The LED demo passes both a period and a function:

```c
typedef struct {
    uint32_t period_ms;
    void (*toggle_led)(void);
} LedTaskArguments;

static LedTaskArguments led3_arguments = {800U, board_shield_led3_toggle};
static LedTaskArguments led2_arguments = {300U, board_shield_led2_toggle};
```

Inside `led_task`, the pointer becomes a `const LedTaskArguments *`.
Each registration creates an independent stack/context, even though both
use the same entry function.

Names and arguments are **referenced, not copied**. Use string literals for
names and static/global argument structures that remain alive for the task's
lifetime. Do not pass pointers to startup-local variables: the SVC startup
reclaims the boot MSP stack. No automatic synchronization is provided for
application data shared between tasks.

## Task control blocks and stacks

`OsTaskControlBlock` in `kernel\os.c` describes one task's stack:

- `saved_sp`: the suspended register context's address; it must be the first
  field because SVC/PendSV access it at byte offset zero.
- `stack_base`: the lowest address of the task's stack allocation.
- `stack_size`: the allocation size in 32-bit words, not current usage.
- `name`: a pointer to the supplied persistent task name.

Task creation passes `stack_base + stack_size` to `initialize_stack`.
That helper builds the hardware frame by decrementing SP for xPSR, PC, LR,
R12, R3, R2, R1, and the R0 argument pointer, then reserves and initializes the
eight software-saved register words. It returns SP pointing at saved R4.
The TCB stores that returned pointer; there is no separate register block
or copy inside the TCB.

This follows the Cortex-M arrangement used by FreeRTOS: a
[saved top-of-stack field and stack allocation metadata](https://github.com/FreeRTOS/FreeRTOS-Kernel/blob/V11.1.0/tasks.c)
in the TCB, with registers saved on the stack by the
[processor port](https://github.com/FreeRTOS/FreeRTOS-Kernel/blob/V11.1.0/portable/IAR/ARM_CM7/r0p1/portasm.s).
We omit priorities, ready/event lists, and other metadata until their
mechanisms exist here.

The selector advances through the TCBs actually registered and wraps at
`os_task_count`, not at the configured maximum. With one task, yielding
restores that same task; with N tasks, order is 0, 1, ..., N-1, 0.

The CPU's PSP is the live pointer while a task runs. `saved_sp` is updated
when PendSV switches that task out; it is not a live PSP mirror. The stack
base and size remain fixed across switches.

## Teaching-version preconditions

Apart from registration capacity/null checks, this version omits runtime
validation:

- Call `board_init` and `os_init` once after a full chip reset, before task
  registration. The board clock is the reset 16 MHz HSI.
- Register between one and `OS_MAX_TASKS` valid, non-returning tasks before
  `os_start`; do not start an empty scheduler. No task creation or
  reinitialization is allowed after starting.
- Call `os_yield` only from a running privileged task using PSP, with
  interrupt masks clear. The time-only SysTick handler must not yield.
- Keep each task within its configured stack (1 KiB by default) and use
  integer-only execution.

These are caller responsibilities, not checked conditions. Task entry LR
is zero; returning from a task faults instead of entering a custom trap.
Stack corruption and invalid setup are not diagnosed. Unhandled CPU faults
use the unmodified vendor startup's default looping handlers.
The FPU=None build setting remains required; floating-point context is unsupported.

## Open and build

Open `iar\SY-RTOS.eww` in IAR and select `Debug`.
The project is `iar\SY-RTOS.ewp`.

From PowerShell, using the installation available when this milestone was
prepared:

```powershell
& 'C:\Program Files\IAR Systems\Embedded Workbench 9.1\common\bin\IarBuild.exe' `
    '.\iar\SY-RTOS.ewp' -build Debug -log all
```

The executable is `iar\Debug\Exe\SY-RTOS.out`; the map and instruction
listings are under `iar\Debug\List`. Vendor dependencies are checked in,
so building does not download anything.

**Downloading and debugging the physical board are your steps, not
automated steps.** The [milestone walkthrough](docs/milestone-1.md) describes
the current configurable kernel, stack layout, and optional debugger exercises.

## Reading order

1. `src\main.c`: the two tasks and the explicit yield exercise.
2. `kernel\os.h`: initialization, task registration, start, yield, and time.
3. `kernel\os_config.h`: task capacity and per-task stack size.
4. `kernel\os.c`: named task control blocks, stack initialization, and round-robin selection.
5. `kernel\os_port_iar.s`: SVC, annotated PendSV stack layout, and exception return.
6. `iar\stm32f746ng.icf`: internal flash/DTCM and the separate MSP stack.

The vendor startup and CMSIS files are unmodified upstream support,
not kernel code. See [vendor provenance and licenses](vendor/README.md).
This is a learning checkpoint, not a production RTOS. No next milestone
is implemented until the checkpoint is explicitly approved.
Configurable task capacity does not add preemption, priorities, blocking
primitives, IPC, or memory isolation.

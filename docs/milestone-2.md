# Milestone 2: fixed-priority preemptive scheduling

**Target:** the same STM32F746G-DISCO, IAR Arm toolchain, and ST-LINK/SWD.
**Branch:** `milestone2`, based on the completed `milestone1` checkpoint
`d3989c0`.

**Status:** implemented; the user confirmed the default LED preemption demo
works on the board. The additional debugger acceptance exercises remain
unverified. No firmware download, reset, or physical debugging is performed
automatically.

## 1. Target and scope

Milestone 1 switched only when a task yielded. Milestone 2 adds this rule:

**The highest-priority ready task runs, even if a lower-priority task never
yields.**

Included:

- Fixed priorities assigned during static task registration.
- READY/BLOCKED task state and a minimal `os_delay_ms`.
- SysTick wakeups and priority-driven PendSV requests.
- An internal idle task for the all-delayed case.
- Short critical sections protecting scheduler updates.

Not included: equal-priority tick time slicing, general event waits, IPC,
mutexes, queues, priority inheritance, dynamic priorities, task deletion,
heap allocation, FPU context support, or MPU isolation.

The [milestone 1 guide](milestone-1.md) describes the earlier cooperative
checkpoint and the shared exception-frame fundamentals. It is not rewritten
to describe this branch's new scheduling policy.

## 2. Scheduling contract

### Priorities and readiness

Smaller numbers mean higher priority: **0 is the highest application priority**.
Application priorities range from 0 through `UINT32_MAX - 1`;
`UINT32_MAX` is reserved for idle. This numbering is a kernel convention,
not a requirement imposed by the CPU.

The TCB in [os.c](../kernel/os.c) retains saved SP, stack base, stack size,
and name, and adds:

| Field | Role |
| --- | --- |
| `priority` | Fixed task priority |
| `wake_tick` | Millisecond deadline for a task blocked by a delay |
| `state` | `OS_TASK_READY` or `OS_TASK_BLOCKED` |

The running task is also READY; `os_current_task` identifies it. There is
no redundant RUNNING flag or separate set of runtime statistics.

BLOCKED means the task is not eligible to run while waiting for a condition.
In this milestone, the only blocking condition is an unexpired delay.
Event or IPC waits are not implemented; adding them later will require
distinguishing their wakeup conditions from timer deadlines.

At startup, the selector chooses the highest-priority ready task, not
necessarily the first registration.

### Equal-priority tasks and yield

`os_yield` requests PendSV without changing readiness.

The selector scans application slots in circular order after the outgoing
task and chooses the first ready task at the highest priority encountered.
This lets equal-priority peers rotate at scheduling points. If the current
task is the only ready task at its priority and no higher priority is ready,
yield selects it again.

**Yield does not donate CPU time to lower-priority tasks while a higher
priority remains ready.** A permanently ready high-priority task may starve
all lower priorities.

There is no timer-driven rotation between equal-priority peers. Waking a
task at the current priority makes it ready but does not itself request a
switch; it waits for a later scheduling point. Selection may also occur
because a higher-priority task becomes ready or another task delays.

### Idle

The internal `"idle"` task has priority `UINT32_MAX` (lowest) and remains ready. It executes
`WFI` in a loop and is preempted when an application task wakes.

It has its own TCB and `OS_TASK_STACK_WORDS` stack, outside the
`OS_MAX_TASKS` application slots. The default configuration still supports
10 application tasks; idle adds one more 1 KiB stack.

The selector uses a linear scan of the registered tasks. There are no
priority lists or bitmap queues in this learning version.

## 3. Application interface

[os.h](../kernel/os.h) now declares:

```c
void os_init(void);
bool os_create_task(OsTaskEntry entry, const char *name,
                    void *argument, uint32_t priority);
void os_start(void);
void os_yield(void);
void os_delay_ms(uint32_t milliseconds);
uint32_t os_time_ms(void);
```

`OsTaskEntry` remains `void (*)(void *argument)`. Names and arguments are
referenced, not copied: they must remain alive while the task runs.

Registration returns `false` for exhausted application capacity, a null
entry/name, or reserved priority `UINT32_MAX`. Check registration results. Priorities
cannot change at runtime.

As in the lean milestone 1 code, the caller must initialize once after a
full chip reset, register valid non-returning tasks before starting, remain
within each stack, and use integer-only execution. These are not general
runtime-checked conditions. Kernel task operations are not ISR services.

### Delay semantics

- `os_delay_ms(0)` is equivalent to yield.
- A nonzero delay must be less than `0x80000000` ms.
- The task becomes BLOCKED until its wake tick, then READY.
- Readiness does not guarantee immediate execution if a higher-priority task
  remains ready.
- Timing has 1 ms tick resolution. A one-tick wait can be shorter than one
  full millisecond depending on where the call falls between tick edges.

The deadline is computed as `os_ticks_ms + milliseconds`, using unsigned
32-bit arithmetic. SysTick considers it due when:

```c
(uint32_t)(now - task->wake_tick) < 0x80000000U
```

With the bounded-delay precondition, this comparison works across counter
rollover. The clock still wraps after about 49.7 days and does not survive
reset. Long interrupt masking, debugger halts, or core-clock changes can
invalidate wall-clock expectations; missed SysTicks can coalesce.

This is a relative delay, not an absolute periodic-release function.
Application execution and scheduling latency can extend a repeating period.

## 4. Who does what

### What requests PendSV

| Source | When it requests a switch |
| --- | --- |
| `os_yield()` | Always; the task remains ready. |
| `os_delay_ms(n)` | For nonzero `n`, after marking the task delayed. Zero calls yield instead. |
| `SysTick_Handler()` | Only when a due task becomes ready with a smaller priority number than the current task. |

A PendSV request does not guarantee that a different task will be selected:
yield may select the same task again. Repeated requests can coalesce into
one pending exception. Startup is separate: `os_start` selects the initial
task and uses SVC.

### SysTick: time, wakeup, scheduling request

At each 1 ms tick, the handler:

1. Advances `os_ticks_ms`.
2. Finds delayed tasks whose deadlines are due and marks them ready.
3. Requests PendSV if a newly ready task has higher priority than the
   currently selected task.

It does **not** change `os_current_task` or save/restore a different task.
The switch occurs when pending PendSV can execute, after higher-priority
handlers finish and interrupt masks permit it.

SVC has exception priority 0, SysTick 14, and PendSV 15 on this device.
Exception priority numbers are distinct from application task priorities.

### PendSV: the same context mechanism, a new policy

The assembly save/restore instructions are unchanged. Hardware saves the
basic frame on the interrupted task's PSP; software saves R4-R11 and the
outgoing saved SP. The handler calls `os_select_next`, restores the selected
software frame, sets PSP, and returns through EXC_RETURN.

`os_select_next` now chooses the highest-priority ready task, or idle if
none is ready. Hardware exception return does not know task priorities;
it restores whichever frame software selected.

### Critical sections

`os_delay_ms` must publish a deadline and BLOCKED state consistently with
SysTick. The selector must scan readiness and update `os_current_task`
consistently with wakeups.

Both operations save PRIMASK, disable maskable interrupts briefly, update
their shared scheduler data, and restore the previous PRIMASK. Delay also
pends the switch before restoring the mask. They do not blindly enable
interrupts if the caller had them disabled.

The public task operations still require unmasked interrupts: calling a
blocking delay while holding an interrupt mask prevents the requested
scheduling from progressing.

SysTick may interrupt PendSV outside these short sections. If a higher
priority wakes after selection but before exception return, it can pend a
further PendSV; it does not mutate the selected frame or perform a switch
inside SysTick.

## 5. LED preemption demonstration

The [application](../src/main.c) keeps the same GPIOs and intervals:

| Task | Priority | Behavior |
| --- | --- | --- |
| `led3` | 0 (highest) | Delay 800 ms, toggle shield LED3 on PI1/D13, repeat |
| `led2` | 1 | Delay 300 ms, toggle shield LED2 on PB14/D12, repeat |
| `rgb` | 2 | Busy-poll time and cycle RGB channels every 1,000 ms; never yield or delay |
| `idle` | `UINT32_MAX` (lowest) | Wait for interrupts when no application task is ready |

The two higher-priority tasks use the same delaying entry function:

```c
for (;;) {
    os_delay_ms(arguments->period_ms);
    arguments->update_led();
}
```

The lowest-priority RGB task deliberately retains a non-yielding polling
loop. If the single-color LEDs keep blinking while RGB runs, their wakeups
are taking CPU time without cooperation from that loop.

The default RGB task is always ready, so idle is not expected to run during
normal steady-state demonstration. This is intentional, not an idle fault.

## 6. Build and verification limits

Open [SY-RTOS.eww](../iar/SY-RTOS.eww) and build `Debug`. The IAR installation
used here provides compiler, assembler, and linker version **9.32.1.338**:

```powershell
& 'C:\Program Files\IAR Systems\Embedded Workbench 9.1\common\bin\IarBuild.exe' `
    '.\iar\SY-RTOS.ewp' -build Debug -log all
```

Output is `iar\Debug\Exe\SY-RTOS.out`; memory placement and usage are in
`iar\Debug\List\SY-RTOS.map`. FPU=None, 8-byte stack alignment, internal
memory placement, and the hardware-confirmed conditional D-cache shutdown
remain required.

The first build of this implementation completed with zero errors and
warnings. Source and emitted-instruction checks are not a physical
preemption demonstration. No smoke-test suite was added or restored and
the agent has not accessed the physical board.

The user downloaded the firmware and confirmed all three LED tasks run.
This confirms the default demonstration operates while the lower-priority
RGB loop contains no yield or delay. It does not by itself establish the
idle, equal-priority, or detailed register-restoration checks below.

## 7. User-owned acceptance exercises

Download and Debug (`Ctrl+D`), then Go (`F5`) with exercise breakpoints
disabled when observing LED timing. Pause without resetting to inspect state.

### A. Higher-priority wakeup preempts a non-yielding task

1. Confirm LED3/LED2 blink and RGB cycles.
2. Break in `background_led_task`. It has no call to yield or delay.
3. Disable that breakpoint and break in a single-color LED callback.
4. Go: the callback should be reached after its delayed task wakes.
5. In PendSV, inspect the RGB saved frame and the selected higher-priority
   TCB; compare saved/restored registers as in milestone 1.
6. After the higher-priority task delays again, RGB should resume its prior
   execution, not restart its entry function.

Blinking alone does not establish exact register restoration or timing.

### B. Observe idle when every application task delays

For this focused manual exercise, temporarily register the RGB arguments
with `led_task` instead of `background_led_task`, preserving priority 2.
Rebuild/download that change. All three tasks now delay:

- `os_current_task->name` should become `"idle"` between wakeups.
- The selected idle PC is in `idle_entry`, executing `WFI`.
- A tick wakeup should request PendSV and select an application task.

Restore the non-yielding RGB registration afterward if you want the default
preemption demonstration.

### C. Equal priorities and yield

In a separate manual experiment, give two simple task loops the same priority.
They must yield or delay for their peer to run; ticks alone do not rotate them.
A highest-priority ready task yielding without an equal ready peer must not
give the CPU to a lower-priority ready task.

## Acceptance status

- [x] Default LED demonstration runs with higher-priority delayed tasks and
  the non-yielding RGB task (user confirmation).
- [ ] Delay/wakeup preserves task registers, local data, and PSP.
- [ ] Startup selects the highest ready priority.
- [ ] Idle runs when all application tasks are delayed.
- [ ] Equal-priority behavior matches the no-time-slicing contract.
- [ ] SysTick never directly selects or restores a different task.

Do not treat this implementation as a production RTOS. Further event
blocking, synchronization, IPC, protection, and runtime robustness need
their own agreed designs.

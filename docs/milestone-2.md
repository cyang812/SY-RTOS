# Milestone 2: fixed-priority preemptive scheduling

**Target:** the same STM32F746G-DISCO, IAR Arm toolchain, and ST-LINK/SWD.
**Branch:** `milestone2`, based on the completed `milestone1` checkpoint
`d3989c0`.

The version before equal-priority time slicing is saved in commit `8a3cf18`.

**Status:** complete as a user-approved learning checkpoint. The user confirmed
the earlier priority-preemption and equal-priority time-slicing demos, plus the
optimized startup hold/yield experiment on the board. The fairness and startup
fixes have off-board validation; additional physical debugger exercises remain
unverified.
No firmware download, reset, or physical debugging is performed automatically.

## 1. Target and scope

Milestone 1 switched only when a task yielded. Milestone 2 adds this rule:

**The highest-priority ready task runs, even if a lower-priority task never
yields.**

Included:

- Fixed priorities assigned during static task registration.
- READY/BLOCKED task state and a minimal `os_delay_ms`.
- SysTick wakeups and priority-driven PendSV requests.
- One-tick (1 ms) round-robin time slicing between ready tasks of equal priority.
- An internal idle task for the all-delayed case.
- Short critical sections protecting scheduler updates.

Not included: configurable or per-task quantum lengths, general event waits, IPC,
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

### Equal-priority time slicing and yield

`os_yield` leaves the task READY and asks the scheduler to reconsider.
If the current task still wins, yield returns without requesting PendSV.

The selector scans a small array of application TCB pointers, initially in
registration order, and chooses the first ready task at the highest priority.
Only when `os_select_next` commits that selection does it move the chosen
pointer to the end of the array. Blocked tasks stay in the array but are
skipped; idle is not in it. The TCBs and stacks themselves never move.

Moving a higher-priority task does not change the relative order of its
lower-priority peers. For example, with H at priority 0 and A/B at priority 1,
H can wake every tick without repeatedly restarting the peer scan at A:

```text
H blocks -> A runs -> tick wakes H -> H blocks -> B runs -> ...
```

The request precheck never changes this order or consumes a turn. If the
current task is the only ready task at its priority and no higher priority
is ready, yield is a scheduling no-op.

On every SysTick, another ready task with the same priority causes a PendSV
request even if the current task never yields or blocks. That is the new
time-slicing policy. A blocked peer does not qualify, but a peer whose delay
expires on this tick can qualify after it is marked ready.

**Yield does not donate CPU time to lower-priority tasks while a higher
priority remains ready.** A permanently ready high-priority task may starve
all lower priorities.

Time slicing does not weaken this rule: only the highest-priority ready group
shares CPU turns. A newly ready task with a smaller numeric priority still
preempts without waiting for equal-priority rotation.

The quantum is one existing 1 ms tick interval, not a configurable CPU-time
budget. A turn starts whenever a task is selected and can end at the next
tick; its first interval can therefore be less than a full millisecond.
There is no remaining-slice counter to save in the TCB. Explicit yield or
delay may end a turn earlier. Interrupt service and interrupt masking can
delay PendSV, so this is not a guaranteed 1 ms execution-time allowance.

If no other ready task has equal or higher priority, SysTick advances time
and checks wakeups without requesting an unnecessary context switch.

### Idle

The internal `"idle"` task has priority `UINT32_MAX` (lowest) and remains ready. It executes
`WFI` in a loop and is preempted when an application task wakes.

It has its own TCB and `OS_TASK_STACK_WORDS` stack, outside the
`OS_MAX_TASKS` application slots. The default configuration still supports
10 application tasks; idle adds one more 1 KiB stack.

The selector uses a linear scan of the registered tasks. Its scan-order array
costs `OS_MAX_TASKS` pointers (40 bytes with the default Cortex-M configuration).
There are no per-priority lists or bitmap queues in this learning version.

## 3. Application interface

[os.h](../kernel/os.h) now declares:

```c
void os_init(void);
bool os_create_task(OsTaskEntry entry, const char *name,
                    void *argument, uint32_t priority);
void os_start(void);
void os_yield(void);
void os_delay_ms(uint32_t milliseconds);
void os_busy_wait_ms(uint32_t milliseconds);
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

### Busy-wait delay (`milestone2-1`)

`os_busy_wait_ms(milliseconds)` polls elapsed ticks without calling yield,
blocking the task, changing interrupt masks, or requesting PendSV. Its caller
stays READY. Use it only from a running task after `os_start`, with SysTick
able to execute; calling it before startup or with the tick masked can hang.
As with `os_delay_ms`, nonzero durations must be less than `0x80000000` ms.
Zero returns immediately without yielding.

| Call | State while waiting | CPU behavior |
| --- | --- | --- |
| `os_delay_ms(500U)` | BLOCKED | Other ready tasks, or idle, can run |
| `os_busy_wait_ms(500U)` | READY | Polls whenever scheduled; uses CPU instead of sleeping |

A busy-wait does not lock the CPU: higher-priority tasks can preempt it,
and equal-priority peers still time-slice. A highest-priority busy-waiter
prevents lower-priority tasks from running until it finishes or blocks.
Elapsed ticks include time spent preempted; this is not 500 ms of CPU work.
Resolution is one tick, so it is not a precise minimum wall-clock delay.
Unsigned elapsed-time subtraction handles tick rollover.

To compare the two behaviors, temporarily use either call in an application
LED loop before toggling. In the debugger, observe that only the blocking
delay sets BLOCKED; the busy-wait stays READY while ticks and peer slicing
continue. The existing LED experiment is left unchanged.

Validation: the IAR Debug build passed with zero errors and warnings.
Focused host checks of the actual function with scripted ticks passed zero
delay, repeated ticks, rollover, and time spent preempted. Emitted IAR object
instructions show tick polling without scheduler calls or interrupt-mask
changes. The temporary checks were removed; physical observation remains
user-owned.

## 4. Who does what

### Architecture: request, select, switch

The responsibilities are separate:

- **Triggers:** when should scheduling be reconsidered, and what state changes first?
- **Scheduler policy:** which ready task should run?
- **PendSV:** how is the selected task's CPU context restored?

```text
os_yield() / os_delay_ms() / SysTick_Handler()
                         |
                         v
               request_context_switch()
                 find_next_ready_task()
                 compare candidate with current
                         |
                 +-------+-------+
                 |               |
                Same          Different
                 |               |
              Return        Set PendSV pending
          (no new request)        |
                                 v
                         PendSV_Handler
                           Hardware frame on PSP (*)
                           Save R4-R11 and saved_sp
                                 |
                                 v
                         os_select_next()
                           Re-evaluate selection
                           Move selected task to end of scan order
                           Update os_current_task
                                 |
                                 v
                         Restore selected R4-R11 and PSP
                         Hardware exception return
```

`(*)` Hardware stacks the task's basic frame on exception entry, before
handler instructions execute. If SysTick requests PendSV, that frame may
already be on PSP from SysTick entry; exception tail-chaining can reuse it
rather than unstacking and stacking the task again.

### What requests PendSV

| Source | When it requests a switch |
| --- | --- |
| `os_yield()` | Only if the shared scheduler policy would choose another task; the caller remains READY. |
| `os_delay_ms(n)` | For nonzero `n`, after marking the task BLOCKED: another ready task or idle must run. Zero uses the yield policy. |
| `SysTick_Handler()` | After processing deadline wakeups, the same policy requests PendSV only if another task would be chosen. Equal-priority peers still rotate each tick; higher priorities still preempt. |

`find_next_ready_task` is the single highest-ready selection policy.
`request_context_switch` uses it to check whether a switch is useful, without
changing `os_current_task` or caching an incoming TCB. If the candidate differs,
it sets `PENDSVSET`. Otherwise it leaves ICSR alone, including any switch
request that was already pending.

PendSV calls `os_select_next`, which uses the same policy again against the
latest state and then updates `os_current_task`. Repeated requests can
coalesce into one pending exception, and intervening wakeups can change the
candidate; the precheck is not a guarantee about which task later runs.
The assembly save/restore path stays unconditional once PendSV is entered.
Startup is separate: `os_start` selects the initial task and uses SVC,
with scheduling interrupts masked until the first context is installed.

### Why evaluate selection twice?

The request precheck answers **"Would a switch be useful?"** It does not
commit the candidate. Selection inside PendSV answers **"Who should run now?"**

For example:

1. Task A yields; the precheck finds ready peer B and pends PendSV.
2. Before PendSV runs, SysTick wakes task C with higher priority than B.
3. PendSV calls `os_select_next`, which re-evaluates the latest ready tasks
   and selects C rather than the earlier candidate B.

Calling `os_select_next` does not request another PendSV; it commits the
incoming task for the handler already executing. Each scan is protected
against concurrent scheduler updates, but state can change between scans.
If a higher-priority task wakes after selection, its wakeup can pend a
further PendSV.

This is deliberately different from always entering PendSV and checking
for an unchanged task there. Our precheck can avoid exception entry
entirely. Once PendSV runs, hardware stacking and the software R4-R11 save
precede `os_select_next`; there is no same-task fast path inside this handler.

### SysTick: time, wakeup, scheduling request

At each 1 ms tick, the handler:

1. Advances `os_ticks_ms`.
2. Finds delayed tasks whose deadlines are due and marks them ready.
3. Calls the shared request helper, which scans the ready tasks and requests
   PendSV only if the selected candidate would differ from current.

This includes already-ready peers, not just newly unblocked tasks. Comparing
only newly awakened tasks would leave a continuous equal-priority loop able
to starve its peer, as in the saved no-time-slicing experiment.

It does **not** change `os_current_task` or save/restore a different task.
The switch occurs when pending PendSV can execute, after higher-priority
handlers finish and interrupt masks permit it.

SVC has exception priority 0, SysTick 14, and PendSV 15 on this device.
Exception priority numbers are distinct from application task priorities.

### First-task startup: protect the first PSP

`os_start` selects the first task with PRIMASK set. It then sets BASEPRI
to encoded exception priority 1 (`0x10` on this device), starts SysTick,
and clears PRIMASK so the priority-0 SVC can execute. BASEPRI still masks
SysTick and PendSV, even if a tick becomes pending before the SVC instruction.

SVC restores the first task's R4-R11, installs PSP and CONTROL, reclaims the
boot MSP, and prepares EXC_RETURN. Only then does it clear BASEPRI. While
SVC is active at priority 0, SysTick and PendSV still cannot preempt it.
A pending tick can run on exception return, when the selected task frame
and PSP are already valid.

This startup-only BASEPRI mask is separate from the short PRIMASK critical
sections used by the running scheduler. Task execution begins with both
masks cleared.

### PendSV: the same context mechanism, a new policy

The assembly save/restore instructions are unchanged. Hardware saves the
basic frame on the interrupted task's PSP; software saves R4-R11 and the
outgoing saved SP. The handler calls `os_select_next`, restores the selected
software frame, sets PSP, and returns through EXC_RETURN.

`os_select_next` commits the highest-ready candidate returned by
`find_next_ready_task`, or idle if no application task is ready.
It advances scan order only for the selected application task, preserving
equal-priority rotation across interruptions by other priority groups.
Hardware exception return does not know task priorities; it restores
whichever frame software selected.

### Critical sections

`os_delay_ms` must publish a deadline and BLOCKED state consistently with
SysTick. Both the request precheck and actual selection must inspect
readiness consistently with wakeups.

The delay operation, request helper, and selector each save PRIMASK, disable
maskable interrupts briefly, perform their scheduler operation, and restore
the previous PRIMASK. The read-only candidate helper is called only while
interrupts are masked. Delay calls the request helper inside its own critical
section; restoring the nested mask keeps interrupts disabled until the outer
operation finishes. They do not blindly enable interrupts if the caller had
them disabled.

The shared linear scan now runs once for the precheck and again if PendSV
executes; it avoids redundant exception entry, not all scheduler work.
Moving the selected pointer to the end is also linear and happens only
inside the selector's critical section.

The public task operations still require unmasked interrupts: calling a
blocking delay while holding an interrupt mask prevents the requested
scheduling from progressing.

SysTick may interrupt PendSV outside these short sections. If a higher
priority wakes after selection but before exception return, it can pend a
further PendSV; it does not mutate the selected frame or perform a switch
inside SysTick.

## 5. Combined priority, yield, and time-slicing demonstration

The [application](../src/main.c) keeps two equal-priority polling LED tasks
and raises the RGB task to priority 0 for a startup yield experiment:

| Task | Priority | Behavior |
| --- | --- | --- |
| `rgb` | 0 (highest) | Remain READY and yield for a one-time 3,000 ms hold; afterward delay 1,000 ms between channel changes |
| `led3` | 1 | Busy-poll time and toggle shield LED3 on PI1/D13 every 500 ms; no yield or delay |
| `led2` | 1 | Busy-poll time and toggle shield LED2 on PB14/D12 every 1,000 ms; no yield or delay |
| `idle` | `UINT32_MAX` (lowest) | Wait for interrupts when no application task is ready |

The two single-color tasks share the `led_task` entry:

```c
uint32_t previous = os_time_ms();
for (;;) {
    const uint32_t now = os_time_ms();
    if ((uint32_t)(now - previous) >= arguments->period_ms) {
        previous = now;
        arguments->update_led();
    }
}
```

Neither loop calls yield or delay. Their elapsed-time checks make the
blinking visible without voluntarily releasing the CPU. The first LED task
would occupy the CPU forever in the saved no-time-slicing experiment.
With slicing, both run because SysTick requests peer rotation.

RGB uses the separate `delayed_led_task` entry. It leaves the ready group
while blocked and preempts the polling tasks when its deadline expires.

Before that normal loop, RGB performs a one-time startup hold:

```c
const uint32_t hold_ms = 3000U;
const uint32_t hold_start = os_time_ms();
while ((uint32_t)(os_time_ms() - hold_start) < hold_ms) {
    /* Application RGB update, when its own period is due. */
    os_yield();
}
```

RGB remains READY at priority 0. The request precheck finds that RGB would
still win, so each yield returns without entering PendSV. Neither priority-1
task starts during the hold. SysTick and other eligible interrupts still
execute; the experiment does not disable interrupts or freeze the clock.

The hold ends when elapsed time reaches 3,000 ms. RGB then enters its
existing nonzero-delay loop and becomes BLOCKED, allowing the two polling
LED tasks to start and time-slice. The startup hold is not repeated on
each RGB wakeup. Change `hold_ms` in the application to adjust this phase.

Counting `while (counter--)` measures iterations, not elapsed milliseconds.
In particular, `os_yield()` is neither a sleep nor a one-tick wait. Before
request filtering, this path repeatedly saved and restored the same task;
now it simply scans and returns when no handoff is needed.

LED2 and RGB share GPIOB. LED2 uses a BSRR set/reset write for PB14 only,
rather than writing back the whole output register: otherwise a preempted
read-modify-write could overwrite RGB's newer PB15 state. Each pin still
has a single task owner.

The two polling LED tasks remain ready, so idle is not expected to run in
the default demonstration. Lowering RGB's priority would intentionally let
those ready higher-priority peers starve it; time slicing is not global
round-robin across priorities.

### LED-state flags and IAR waveforms (`milestone2-1`)

The [board callbacks](../src/board.c) maintain three file-local
`volatile uint32_t` flags for debugger observation. All contain 0 or 1 and
start at 0. LED3/LED2 flags mirror their active-high output states; the RGB
flag toggles on each channel update to indicate activity.
They do not control the LEDs or participate in scheduler policy.

| Flag | Meaning | Timeline source |
| --- | --- | --- |
| `debug_led3_on` | LED3 on/off, D13/PI1 | Data Log breakpoint on writes |
| `debug_led2_on` | LED2 on/off, D12/PB14 | Data Log breakpoint on writes |
| `debug_rgb_on` | RGB channel-update activity, not physical on/off or color | Optional Data Log breakpoint on writes |

Use LED3/LED2 for the simple two-waveform exercise below. The RGB activity
flag can be viewed in Live Watch or substituted for either Data Log signal.
The RGB LEDs still cycle normally, without event emission.
There is no application ITM code, Event Log setup, or trace-drop counter.
These are output/activity signals, not waveforms of which task owns the CPU.

IAR supports up to four Data Log signals; this exercise uses only two.
Use **Data Log** breakpoints, not ordinary data breakpoints that halt execution.
IAR configures the hardware capture; firmware only updates memory flags.

User-owned setup in IAR:

1. Build `Debug`, then start the ST-LINK debug session yourself. Configure
   capture before continuing from `main` so the initial zero values are logged.
2. Open **SWO Configuration** from the **ST-LINK** debugger menu. Use the actual
   CPU clock: **16 MHz** for the unchanged reset-clock setup, and automatic
   SWO clock selection (or a supported rate such as 2 MHz). The board/probe
   must provide the SWO connection. Data Log waveforms still require this
   debugger-side capture setup, but no ITM programming is needed.
3. In the **Breakpoints** window, add a **Data Log** breakpoint for each flag,
   with location `debug_led3_on` or `debug_led2_on` and access **Write**.
   This records a flag's value when the CPU writes it, without stopping the task.
4. Open **ST-LINK > Timeline**. Use **Select Graphs** to show the two
   **Data Log** signals. Enable their graphs,
   select **Levels** style, and set a viewing range of 0 through 1.
5. Optionally add the LED flags and `debug_rgb_on` to **Live Watch** for numeric values. If a
   file-local name does not resolve, locate it through the board file's
   **Statics** or **Symbols** view and add that symbol.
6. Run without stopping breakpoints and compare the two traces with LED3/LED2.
   The unchanged priority-0 startup hold keeps LED2/LED3 off for about three
   seconds. Once they run, LED3 changes state every 500 ms and LED2 every
   1,000 ms, giving full waveform periods of about 1 and 2 seconds.

See the installed **C-SPY Debugging Guide**, pages 256-257 and 276-279,
for Data Log setup and Timeline controls. If graphs are empty, check SWO
routing, the clock configuration, and Data Log capture settings before
changing the scheduler. Red overflow indications mean the waveform is incomplete.

Flag updates follow the GPIO writes in separate instructions; the waveform
is not an electrical logic-analyzer capture or a timing proof.
Interrupts and debugger traffic can add latency. No download or physical
capture is performed automatically.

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

The final milestone 2 Debug build completed with zero errors and
warnings. Source and emitted-instruction checks are not a physical
preemption demonstration. No smoke-test suite was added or restored and
the agent has not accessed the physical board.

The user previously confirmed the higher-priority wakeup demonstration,
before changing task priorities and removing delays. The user then downloaded
the equal-priority time-slicing build and confirmed both polling LEDs blink
and RGB continues cycling. That confirmation predates the new priority-0
startup hold. It does not establish the hold interval or all idle,
priority-ordering, or register-restoration cases below.
No new smoke tests were added or run. For the request optimization, the user
confirmed that PendSV is first reached after the startup hold when RGB blocks,
not on its same-task yields, and that normal LED operation then continues.

During the fairness and startup fixes, a temporary host regression harness
compiled the actual kernel C with mocked CMSIS registers and interrupt masks.
It reproduced A/B starvation across H's one-tick delays and an injected tick
requesting PendSV before first-PSP setup in the checkpoint version. Both
targeted checks passed after the fixes. The temporary harness was removed after
validation; no test suite was added. The final IAR build's emitted instructions
were checked separately for startup masking and SVC's unmask-after-PSP order. These checks
do not execute the ARM exception-return sequence or establish physical timing;
the board exercises below remain user-owned.

For the simplified `milestone2-1` LED monitoring, the IAR Debug build completed
with zero errors and warnings. Emitted instructions were checked for the two
LED-state stores and the RGB activity toggle. Linker symbols confirmed all
three flags are retained, with no ITM trace helper or drop counter.
No new host checks were run for the flag-only instrumentation.
Build and instruction checks do not validate SWO transport or physical waveform
capture; the two-signal IAR exercise above remains user-owned.

## 7. User-owned acceptance exercises

Download and Debug (`Ctrl+D`), then Go (`F5`) with exercise breakpoints
disabled when observing LED timing. Pause without resetting to inspect state.

### A. Equal-priority peers rotate without yielding

1. Let the three-second startup hold finish, then confirm LED3/LED2 blink and RGB cycles.
2. Break in `led_task`. Both polling instances have no yield or delay.
3. Use `os_current_task->name` to distinguish `"led3"` and `"led2"`.
4. Break in `request_context_switch` during the tick: observe the candidate
   differ from current because an equal-priority peer is READY, even when
   no delay expires.
5. In PendSV, compare outgoing/incoming stacks and registers as in milestone 1.
6. Observe priority-0 RGB becoming BLOCKED, then READY at its deadline and
   preempting the priority-1 polling tasks.

Blinking alone does not establish exact register restoration or timing.
Disable the tick breakpoint when observing LED timing.

### B. Higher priorities still preempt

After the startup hold, RGB is the priority-0 delayed task. It must run when
its deadline expires, even while the priority-1 polling tasks never yield.
Its next nonzero delay lets a lower-priority ready task continue.

### C. Observe idle when every application task delays

For this focused manual exercise, temporarily register both single-color LED
arguments with `delayed_led_task` too. Rebuild/download that change.
All three tasks now delay:

- `os_current_task->name` should become `"idle"` between wakeups.
- The selected idle PC is in `idle_entry`, executing `WFI`.
- A tick wakeup should request PendSV and select an application task.

Restore the polling LED registrations afterward to return to the default
time-slicing demonstration.

### D. Explicit yield and strict priority

An explicit yield can rotate between the highest-priority ready peers before
the next tick. A highest-priority ready task yielding without an equal ready
peer must not give the CPU to a lower-priority ready task.

For the startup hold, break on the `os_yield` call in `delayed_led_task`.
RGB should still be READY. Step through the request precheck: it must return
without writing `PENDSVSET` because the candidate is RGB itself. PendSV should
not be reached from these yields. After the hold, nonzero delay must still
pend a handoff, even if all other application tasks are blocked and idle
is the only candidate. Compare `os_time_ms() - hold_start` with `hold_ms`;
loop iteration count is irrelevant.
Do not use stepping time as elapsed-running time: let the target run normally
to observe the phase and pause afterward.

### E. Peer fairness across frequent higher-priority wakeups

Temporarily set RGB's period to 1 ms, keeping RGB at priority 0 and both
polling LEDs at priority 1. After the startup hold, RGB must block, wake on
the next tick, and block again after its short update. Both polling tasks
must still be selected in turn between RGB activations; repeatedly selecting
only `led3` is the old scan-origin bug.

Inspect `os_task_order` in the debugger: selecting RGB must not reset the
relative order of the two polling tasks. Repeated request prechecks must
not move any pointer. Restore RGB's 1,000 ms period afterward.

### F. Pending tick during first-task startup

For this focused exercise, temporarily give two tasks the same highest
priority so a tick can request peer rotation. Break immediately before
`os_start` clears PRIMASK, after SysTick has been enabled. Use the debugger
to set `PENDSTSET` by writing `0x04000000` to SCB ICSR.

Observe BASEPRI `0x10`: after PRIMASK clears, the tick must remain pending
until SVC has installed the first PSP. In SVC, check that PSP, CONTROL and
EXC_RETURN are prepared before BASEPRI becomes zero. A pending tick may then
tail-chain on exception return; PendSV must never save through an
uninitialized PSP. Restore the normal task priorities afterward.

## Acceptance status

The user approved closing milestone 2 as a learning checkpoint. The checklist
records verification evidence, not assumed completion of every physical exercise.

- [x] Earlier higher-priority wakeup demonstration ran on the board (user confirmation).
- [x] Earlier equal-priority polling LED tasks both ran without yield/delay,
  while RGB continued cycling (user confirmation).
- [x] Priority-0 RGB stayed READY during the earlier ten-second startup hold without
  redundant PendSV requests; then blocking hands off to the priority-1 LEDs
  (user confirmed the PendSV breakpoint behavior).
- [ ] Delay/wakeup preserves task registers, local data, and PSP.
- [ ] Startup selects the highest ready priority.
- [ ] Idle runs when all application tasks are delayed.
- [ ] Tick-based slicing skips blocked peers and does not give turns to lower priorities.
- [ ] SysTick never directly selects or restores a different task.
- [ ] Equal-priority peers still alternate across one-tick higher-priority wakeups.
- [ ] A pending startup tick cannot enter PendSV before first-PSP setup.

Do not treat this implementation as a production RTOS. Further event
blocking, synchronization, IPC, protection, and runtime robustness need
their own agreed designs.

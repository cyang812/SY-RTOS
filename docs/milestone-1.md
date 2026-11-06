# Milestone 1: cooperative Cortex-M task switching

**Target:** STM32F746G-DISCO, STM32F746NG Cortex-M7, C and IAR assembly,
ST-LINK/SWD.

**Status:** accepted as the completed milestone 1 learning checkpoint.

The initial two-task demonstration has been extended to configurable static
tasks. This document describes the current lean implementation: named task
control blocks, independent stacks, structure-pointer arguments, cooperative
round-robin switching, and a time-only SysTick clock.

| Deliverable | Repository-relative path |
| --- | --- |
| This walkthrough | `docs\milestone-1.md` |
| IAR workspace to open | `iar\SY-RTOS.eww` |
| IAR project | `iar\SY-RTOS.ewp` |
| Task configuration | `kernel\os_config.h` |
| Built executable | `iar\Debug\Exe\SY-RTOS.out` |
| Linker map | `iar\Debug\List\SY-RTOS.map` |

Generated build outputs are ignored by Git.

## Reading guide

1. [main.c](../src/main.c): task registration, argument structures, and the LED loop.
2. [os.h](../kernel/os.h): initialization, registration, start, yield, and time.
3. [os_config.h](../kernel/os_config.h): task capacity and per-task stack size.
4. [os.c](../kernel/os.c): named TCBs, initial stacks, and round-robin selection.
5. [os_port_iar.s](../kernel/os_port_iar.s): SVC, annotated PendSV, and exception return.
6. [stm32f746ng.icf](../iar/stm32f746ng.icf): internal flash/DTCM and the MSP stack.

## Verification status

The task-capacity update previously built with IAR Arm **9.32.1.338**:
**0 errors, 0 warnings**. Earlier one-off C-SPY software-simulator checks
covered registration counts 1 through 10, capacity rejection, initial frames,
and actual SVC/PendSV execution with 1, 2, 3, and 10 tasks. Each task completed
512 turns with its argument structure and local state preserved.
The user confirmed the earlier two-LED application works on the board and
accepted the current three-task version as the completed milestone 1
checkpoint. The optional exercises below are additional learning checks,
not claims that every register or physical condition has been verified.

Those are historical results, not a maintained test-suite command. The Python
tests and their requirements were intentionally removed; no additional smoke
tests were run for this documentation review. The debugger exercises below
remain optional learning checks, not a claim that every register, timing
condition, or physical configuration has been validated.

Firmware download, chip reset, and on-board debugging are user-owned actions.
This remains a teaching kernel, not a production-ready RTOS.

## 1. Current scope and interface

The default capacity is **10 privileged tasks**, each with a separate
**256-word / 1 KiB stack**. The LED application registers three of them:
`led3`, `led2`, and `rgb`.
A separate 2 KiB `CSTACK` is the boot/exception MSP stack. Code and data use
internal flash and DTCM RAM; no external memory is initialized.

The application interface is declared in [os.h](../kernel/os.h):

```c
typedef void (*OsTaskEntry)(void *argument);

void os_init(void);
bool os_create_task(OsTaskEntry entry, const char *name, void *argument);
void os_start(void);
void os_yield(void);
uint32_t os_time_ms(void);
```

The setup in [main.c](../src/main.c) is:

```c
board_init();
os_init();
if (!os_create_task(led_task, "led3", &led3_arguments) ||
    !os_create_task(led_task, "led2", &led2_arguments) ||
    !os_create_task(led_task, "rgb", &rgb_arguments)) {
    return 1;
}
os_start();
```

`os_create_task` returns `false` without adding a task if capacity is exhausted
or the entry/name is null. A null argument is allowed for a task that does not
need one. Check each registration result before starting.

Other conditions are caller responsibilities, **not runtime checks**:

- Initialize once after a full chip reset, from privileged Thread mode on MSP.
- Register between one and `OS_MAX_TASKS` valid tasks before calling `os_start`.
  Starting with no tasks, reinitializing, and creating tasks after start are
  unsupported.
- Tasks must not return. Their initial LR is zero; a return faults instead of
  entering a custom task-return trap.
- Yield only from a running privileged task using PSP, with interrupt masks
  clear. Do not yield from an interrupt handler.
- Keep each task within its allocated stack and use integer-only execution.

There are no runtime stack/frame guards, task-state flags, scheduling
statistics, register probes, panic records, or custom fault handlers.
There is no heap, task deletion, blocking, IPC, priority scheduling, timer
preemption, MPU isolation, or FPU context support.

### Task capacity and stack size

[os_config.h](../kernel/os_config.h) contains:

| Setting | Default | Meaning |
| --- | --- | --- |
| `OS_MAX_TASKS` | 10 | Number of statically reserved task slots |
| `OS_TASK_STACK_WORDS` | 256 | Size of every stack in 32-bit words |

All stacks are reserved even when some slots are unused. The defaults reserve
10 x 256 x 4 = **10,240 bytes** for task stacks, plus control blocks and MSP.
The header requires at least one slot and an even stack-word count of at
least 16, preserving an 8-byte-aligned stack top and room for the initial
context. Sixteen words fit the frame only; they are not a practical stack
budget for application execution. Rebuild after changing configuration, and
check the linker map for available RAM.

### Multiple arguments and their lifetime

The kernel passes one pointer, not a variadic argument list. Put any needed
application values into a structure:

```c
typedef struct {
    uint32_t period_ms;
    void (*update_led)(void);
} LedTaskArguments;

static LedTaskArguments led3_arguments = {800U, board_shield_led3_toggle};
static LedTaskArguments led2_arguments = {300U, board_shield_led2_toggle};
static LedTaskArguments rgb_arguments = {1000U, board_shield_rgb_cycle};
```

The same entry function runs independently for each registration:

```c
static void led_task(void *argument)
{
    const LedTaskArguments * const arguments = argument;
    uint32_t previous = os_time_ms();

    for (;;) {
        const uint32_t now = os_time_ms();
        if ((uint32_t)(now - previous) >= arguments->period_ms) {
            previous = now;
            arguments->update_led();
        }
        os_yield();
    }
}
```

Names and arguments are **referenced, not copied**. Use string literals and
static/global argument structures that remain alive throughout task execution.
Do not pass pointers into the boot call stack: SVC reclaims that MSP stack.
Local timestamps belong to each task's own stack or saved registers.
Shared application data has no automatic synchronization.

### What the TCB stores

`OsTaskControlBlock`, defined in [os.c](../kernel/os.c), contains:

| Field | Role |
| --- | --- |
| `saved_sp` | Address of the suspended register context; first field for assembly access |
| `stack_base` | Lowest address of the task's stack allocation |
| `stack_size` | Stack capacity in 32-bit words, not bytes or current usage |
| `name` | Pointer to the persistent task name |

The TCB is 16 bytes with this 32-bit IAR target. It does not contain a second
copy of the saved registers. Registers live on the task stack; the TCB points
to them. The CPU's PSP is the live pointer while that task runs.
`saved_sp` is updated when PendSV saves the task and is stale while it runs.

`os_select_next` advances through **registered tasks only**, wrapping at
`os_task_count`, not `OS_MAX_TASKS`. One registered task yields back to itself;
N registered tasks rotate 0, 1, ..., N-1, 0. No priorities or ready lists
are involved.

This TCB-plus-stack arrangement follows the Cortex-M pattern used by
[FreeRTOS task control blocks](https://github.com/FreeRTOS/FreeRTOS-Kernel/blob/V11.1.0/tasks.c)
and its [Cortex-M7 IAR port](https://github.com/FreeRTOS/FreeRTOS-Kernel/blob/V11.1.0/portable/IAR/ARM_CM7/r0p1/portasm.s).
The current kernel omits the priorities, ready/event lists, and FPU handling
used by that more capable implementation.

ST/CMSIS own the vendor reset handler, vector scaffolding, peripheral/core
definitions, and system initialization. IAR owns C runtime initialization.
Our code owns task frames and context switching. Neither HAL nor CubeMX
generation is necessary. The vendored sources and licenses are described in
[vendor documentation](../vendor/README.md).

### Shield LED demo

The supplied Easy Module Shield V1 schematic assigns its two discrete LEDs
to Arduino D12 and D13 and the common-cathode RGB LED5 to D9, D10, and D11.
All channels are active high with existing series resistors:

| Task name | Shield LED | Discovery GPIO | Toggle every |
| --- | --- | --- | --- |
| `led3` | LED3 | D13 / PI1 | 800 ms |
| `led2` | LED2 | D12 / PB14 | 300 ms |
| `rgb` | RGB LED5 | D9 / PA15, D10 / PA8, D11 / PB15 | Change channel every 1,000 ms |

`board_init` enables GPIOA/GPIOB/GPIOI and configures the five LED pins as
push-pull outputs, initially low. Each argument structure supplies its LED
update function. PI1 also drives the onboard green LD1, but the demo does not
depend on seeing it under the shield.

The `rgb` registration reuses `led_task`, with an independent timestamp and
stack. Its callback selects D9, then D10, then D11, one channel at a time.
The first channel turns on after 1,000 ms; a repeating three-channel cycle
takes three seconds. The schematic does not identify which channel is red, green,
or blue, so the code uses header-pin order rather than an assumed color order.
The GPIO mapping is defined in ST's
[Discovery pin definitions](https://github.com/ARMmbed/mbed-os/blob/master/targets/TARGET_STM/TARGET_STM32F7/TARGET_STM32F746xG/TARGET_DISCO_F746NG/PinNames.h).
RGB updates use BSRR writes limited to the RGB pins, leaving LED2's PB14
state alone, and clear the channels before selecting the next one to avoid
a brief mixed-color transition.

The tasks still yield cooperatively. Their full blink cycles are 1.6 seconds
and 0.6 seconds; a full on/off cycle requires two toggles. A late-running
task toggles once and starts its next interval from the observed time; it does
not replay missed toggles. Timing depends on the HSI clock's accuracy and how
promptly the task gets another turn. No timer scheduler is added.
**A blinking LED is not evidence of correct context restoration.**
Shield power is assumed supplied by the hardware connection; VCC handling
and sensor initialization are outside this firmware. The hardware-confirmed
cache-startup guard is unchanged.

### Time-only SysTick

`os_init` calls the vendor `SystemCoreClockUpdate` and prepares a 1 ms SysTick
period from the actual configured HCLK. At the reset 16 MHz clock, LOAD is
15,999: 16,000 core cycles per tick. The current lean version does not validate
the reload: the configured core clock must produce a valid reload and divide
by 1,000 for exact millisecond units. The supported board setup uses the
reset **16 MHz HSI** clock.
The timer remains disabled during task registration. `os_start` clears its
current value, enables the counter/interrupt/core-clock source, enables
interrupts, then issues SVC. Time starts here, not inside SVC.

The entire interrupt handler is:

```c
void SysTick_Handler(void)
{
    ++os_ticks_ms;
}
```

It does not call `os_yield`, request PendSV, or change `os_current_task`.
SysTick has higher exception priority than PendSV and lower priority than
SVC. It may interrupt a running task or PendSV, then return to what it
interrupted. **Interrupting a task to count time is not selecting a different
task.** A task that never yields can still starve every peer while ticks advance.

`os_time_ms` is one aligned 32-bit volatile read. The handler is the sole
writer while running, so neither a 64-bit read protocol nor interrupt masking
is needed for this Cortex-M7 counter.

The counter is reset by `os_init`, starts counting in `os_start`, and wraps modulo 2^32 after
about 49.7 days. It does not survive reset or power loss and is not a calendar
clock. Unsigned subtraction, `now - previous`, keeps the demo intervals correct
across rollover, provided an elapsed measurement does not span an entire
counter cycle. Long interrupt masking can lose ticks because multiple pending
SysTicks coalesce; do not treat it as an independent wall clock during masked
interrupts, debugger halts, or core-clock changes. There is no sleep/blocking
operation: the tasks keep yielding while waiting for their intervals.

## 2. Separate three ideas: mode, privilege, and stack

| Where execution is | Mode / privilege | Active stack |
| --- | --- | --- |
| Reset, runtime, `main`, `os_init`, `os_start` | Thread / privileged | MSP |
| Any running task | Thread / privileged | PSP |
| SVC, PendSV, SysTick, fault handlers | Handler / privileged | MSP |

In a task, `CONTROL = 2`: bit 1 selects PSP, bit 0 remains zero
(privileged), and bit 2 (FPCA) remains zero. `IPSR = 0` means Thread mode.
In a handler, `IPSR` identifies the exception: 11 for SVC, 14 for PendSV,
15 for SysTick.
**Handler execution always uses MSP**, regardless of the Thread stack
selection; do not use CONTROL.SPSEL alone to identify a handler's stack.

EXC_RETURN is not an ordinary function address. In the handler's LR:

| Value | Meaning for this milestone |
| --- | --- |
| `0xFFFFFFF9` | Return to Thread execution using MSP, basic frame; this is the initial SVC's incoming value |
| `0xFFFFFFFD` | Return to Thread execution using PSP, basic frame; used to enter/resume a task |
| `0xFFFFFFF1` | Return to Handler execution using MSP, basic frame; for example, SysTick returning to an interrupted PendSV |

Privilege is maintained by CONTROL, not selected by those EXC_RETURN values.
The handler's final `BX LR` tells the processor to unstack an exception frame,
not to fetch instructions from address `0xFFFFFFFD`.

## 3. Read the frame before reading the handler

`initialize_stack` in [os.c](../kernel/os.c) builds a 16-word, 64-byte saved
context by decrementing a stack pointer. There is no separate `OsContext`
structure in the current code. `saved_sp` points at saved R4:

| Byte offset from `saved_sp` | Value | Who saves/restores it |
| --- | --- | --- |
| 0, 4, 8, 12, 16, 20, 24, 28 | r4, r5, r6, r7, r8, r9, r10, r11 | Our PendSV assembly |
| 32, 36, 40, 44 | r0, r1, r2, r3 | Processor's basic exception frame |
| 48 | r12 | Processor |
| 52 | Task LR | Processor |
| 56 | Resume PC | Processor |
| 60 | xPSR | Processor |
| 64, only if stacked xPSR bit 9 is set | Alignment-padding word | Processor |

The basic hardware frame is eight words. PendSV adds eight more.
The processor does **not** automatically preserve r4-r11 on exception entry.
That is the hole our port must fill.

xPSR bit 24 must be one for Thumb execution. Its low exception-number bits
must be zero in a saved Thread frame. A hardware alignment-padding word is
possible if exception entry interrupted a temporarily 4-byte-aligned SP;
stacked xPSR bit 9 records it. It is not an FPU frame. Our artificial initial
frames are 8-byte aligned and need no padding.

For a task that has not run, `initialize_stack` constructs an artificial
version of this frame:

- R0 is the argument-structure address, not the period value itself.
- The other general-purpose registers start at zero.
- PC is its entry address with bit 0 cleared; xPSR supplies Thumb state.
- LR is zero; the task must not return.
- The task-local timestamp is initialized by its own C code after launch.

Creation passes the empty stack top, `stack_base + stack_size`, to the
initializer and stores its returned pointer in the TCB. For the initial
aligned frame, `saved_sp = stack_base + stack_size - 16` in word arithmetic.
All three LED tasks have the **same entry PC** but different argument addresses,
names, stacks, and local variables.

**TCB `saved_sp` must remain at byte offset zero.** The assembly's
`STR R0, [R1]` depends on that invariant; do not reorder the TCB fields.

**A running task's `saved_sp` is stale.** It is not its live PSP. The old
frame can already be consumed/overwritten. Inspect it as a complete frame
only while that task is suspended, or at the documented restore breakpoint.

## 4. Follow one launch and one yield

### Launch: SVC

`main` configures the board, calls `os_init`, registers its tasks with
`os_create_task`, and calls `os_start`. That C function executes `SVC 0`.
Because boot is still on MSP, this SVC's
hardware frame is initially on MSP.

The SVC handler loads `os_current_task`, then its first field (`saved_sp`).
It restores R4-R11, advances to the hardware half of that frame, and writes
PSP. It writes CONTROL = 2 for privileged Thread execution using PSP,
then executes ISB.

Boot will never resume. The handler resets MSP to the stack top from the
vector table, reclaiming the abandoned boot/SVC frames. It loads handler
LR with EXC_RETURN `0xFFFFFFFD` and executes `BX LR`.
Hardware restores the first task's artificial frame from PSP, starting its
entry function with the argument pointer in R0. No C helper or validation
runs inside this SVC handler.

### Yield: PendSV

Each task directly calls `os_yield`. That C
function writes PendSV's write-one-to-set bit in ICSR, then executes DSB/ISB.
The interface requires a started, privileged Thread task with interrupt
masks clear. There is no per-iteration checkpoint or snapshot function.

The annotated [PendSV handler](../kernel/os_port_iar.s) follows five steps:

| Step | Action |
| --- | --- |
| 0: hardware entry | The core saves R0-R3/R12/task LR/PC/xPSR on the interrupted task's PSP stack and sets handler LR to EXC_RETURN. |
| 1: software save | Read PSP, save R4-R11 below the hardware frame, and store the resulting pointer in the outgoing TCB. |
| 2: task selection | Preserve handler LR on MSP, call `os_select_next`, and recover LR. R0 receives the next task's `saved_sp`. |
| 3: software restore | Load incoming R4-R11 and set PSP to its hardware frame. |
| 4: hardware return | `BX LR` with EXC_RETURN restores the remaining registers from PSP and resumes the selected task. |

The CPU core performs stacking; the NVIC determines exception priority.
Handler execution uses MSP throughout. `STMDB R0!` updates R0, not PSP;
the outgoing pointer is recorded in its TCB. PSP is explicitly changed
when the incoming context is ready.

`PUSH {R3, LR}` saves two separate registers on MSP. R3 supplies an extra
word so the C call remains 8-byte aligned; LR carries EXC_RETURN.
`BL` replaces live LR with its normal return address, and `POP` recovers
EXC_RETURN before the final exception return.

The selector only advances/wraps the current TCB pointer. It does not
validate frames, update states, or collect statistics. Exception priorities
are not task priorities. Only an explicit yield requests peer switching.
Every task has the same basic PSP EXC_RETURN, so this port does not need a
separate per-task EXC_RETURN slot. The ordinary task LR is still preserved
in the hardware half of its frame.

## 5. Build and prepare IAR without yet downloading

Open [SY-RTOS.eww](../iar/SY-RTOS.eww), select **Debug**, and build. The sole project
configuration is intentionally unoptimized and includes debug/instruction
listings. From a repository-root PowerShell:

```powershell
& 'C:\Program Files\IAR Systems\Embedded Workbench 9.1\common\bin\IarBuild.exe' `
    '.\iar\SY-RTOS.ewp' -build Debug -log all
```

Review project options before your first download:

| Option | Required value |
| --- | --- |
| General target | ST STM32F746NG, Cortex-M7, little endian |
| FPU | **None**, not the device's available VFPv5 |
| C compiler | Debug, no optimization; STM32F746xx device definition |
| Linker | `iar\stm32f746ng.icf`; entry `Reset_Handler` |
| Debugger | ST-LINK, SWD, run to `main` |
| Download | Internal-flash loader for STM32F74xxG; verify download |
| Reset | A chip hardware/system reset that resets peripherals, not core-only reset or attach to old firmware |

The deleted `config` folder and integer-only preinclude are no longer part of
the project. **FPU=None remains a required manual build setting**; changing
the target device can change that default. The port does not save FPU state.

[stm32f746ng.icf](../iar/stm32f746ng.icf) places code at internal flash
`0x08000000` and writable data/stacks in DTCM `0x20000000..0x2000FFFF`.
It reserves 2 KiB for MSP and zero heap bytes. Consult
`iar\Debug\List\SY-RTOS.map` for actual placement and total memory use.
Do not reuse old numeric task-stack addresses after changing capacity or data.

For task index `i`, inspect:

| Expression | Meaning |
| --- | --- |
| `os_tasks[i].stack_base` | Lowest allocated stack address |
| `os_tasks[i].stack_size` | Allocation length in words |
| `os_tasks[i].stack_base + os_tasks[i].stack_size` | Empty stack top, exclusive end |
| `os_tasks[i].saved_sp` | Saved software-frame address |

There is no guard region or stack-usage monitor. Budget for application
calls, the saved exception context, and nested handlers; a successfully
blinking LED is not a worst-case stack-size proof.

## 6. Optional debugger learning exercise

These are instructions for a later user-owned session, not additional tests
performed during this documentation review.

Connect the board using its **ST-LINK USB connector**, keeping the factory
on-board SWD connection. You now choose **Download and Debug** in IAR
(`Ctrl+D`) and own the programming/reset/debug actions. The normal run-to
breakpoint should stop at `main`.

Use Registers, Watch, Memory, Disassembly, and Breakpoints. Keep only one
or two exercise breakpoints enabled at a time to avoid exhausting hardware
breakpoint comparators. Add code breakpoints by the public symbol names
below, or navigate to them in Disassembly.

### Exercise A: inspect the initial contexts

Set a breakpoint at `os_start`, then Go. All three registrations have completed,
but SVC and timer startup have not executed.

Watch `os_tasks[0]`, `os_tasks[1]`, `os_tasks[2]`, and `os_current_task`.
The names should be `"led3"`, `"led2"`, and `"rgb"`, each with a different stack base. View 16
little-endian 32-bit words starting at each `saved_sp` in Memory.

All three entry PCs point at `led_task`. The word at `saved_sp + 8` is that task's
argument-structure pointer, not its period value. Follow it to inspect `period_ms`
and `update_led`. The PC is word 14, xPSR is word 15 (`0x01000000`), and
the other initial general-purpose register words and LR are zero.
Each initial `saved_sp` is 16 words below its empty stack top.

Also verify VTOR `0x08000000`, SysTick CTRL zero and LOAD 15,999, and cache-enable bits
CCR.IC/CCR.DC clear. CPACR's CP10/CP11 fields and FPCCR's ASPEN/LSPEN bits
are clear. The active stack is still MSP; CONTROL is zero.

### Exercise B: watch SVC change the return stack

Disable the earlier breakpoint; break at `SVC_Handler`. Go into the SVC.
Observe IPSR 11, LR `0xFFFFFFF9`, and an active MSP. Its basic hardware
frame belongs to boot, not task A.

In Disassembly, set a breakpoint on the SVC handler's final `BX LR`.
Before executing it, LR should be `0xFFFFFFFD`; PSP should equal the first
TCB's `saved_sp + 8` in word arithmetic, or saved-SP address + 32 bytes.
R4-R11 contain the first frame's initial zeros. MSP has been reclaimed
to the vector-table initial stack top.

Instruction-step `BX LR` before the task's C prologue. Verify Thread mode,
IPSR zero, CONTROL 2, PSP at the first task's empty top, PC at `led_task`,
and R0 pointing at `led3_arguments`. SysTick is already enabled by `os_start`.

### Exercise C: observe the two halves of PendSV's save

Break at `PendSV_Handler` and Go. For the first yield, the outgoing task
is `"led3"`. Record R4-R11 and inspect the hardware frame at PSP.
There are no artificial register tags in firmware.

Debugger instruction stepping can temporarily mask interrupts; use **Go to
a handler breakpoint** if a pending exception does not enter while stepping.

At entry, verify IPSR 14 and LR `0xFFFFFFFD`. PSP points to the hardware
frame on the outgoing stack, while the handler's active SP is MSP. Hardware has
not saved r4-r11. The stacked PC is a continuation inside `os_yield`;
the precise resume instruction depends on exception acceptance timing and may
also be in its caller.

Step through the outgoing `STMDB` and `STR` in Disassembly. The first
eight words at the updated `saved_sp` must match recorded R4-R11.
With no padding, `saved_sp` is 32 bytes below the PSP observed on handler
entry, and 64 bytes below the task's pre-exception PSP.

### Exercise D: select and restore the next task

Break on the PendSV handler's final `BX LR`. For the first selection:
`os_current_task == &os_tasks[1]`. The `"led3"` context is now saved.
The current name is `"led2"`, R4-R11 are its initial zeros, PSP points
at its hardware frame, and LR is EXC_RETURN.

Step the return before the entry prologue. PC is the same `led_task`
function but R0 now points at `led2_arguments`, and PSP belongs to its
independent stack. CONTROL remains 2 and IPSR becomes zero.

Keep the exception-return breakpoint and Go once more. The `"led2"` task's first yield
selects `"rgb"` (`os_tasks[2]`), with R0 pointing at `rgb_arguments` on its
initial entry. The next yield selects `"led3"` again. Before that return,
compare its restored R4-R11 with the values recorded when it left.
Hardware return restores its earlier frame, and the task continues its own
loop rather than reinitializing `previous`. With more registrations, selection
visits each one before wrapping.

R0/R1 are deliberately scratch registers used by `os_yield`. Exception
return restores their **interrupted** values, not their values before calling
that function. Distinguish hardware exception preservation from the C ABI's
caller-saved versus callee-saved register contract.

### Exercise E: inspect task-local work

Disable exercise breakpoints, run for a while, then halt in Thread mode
or at PendSV's final return instruction. Use `os_current_task->name` to identify the
selected task and the Registers window for live CONTROL/IPSR/PSP/MSP.
In Thread mode, CONTROL is 2 and IPSR zero; interrupt masks are zero.
Handler execution uses MSP. There are no guards or stored CPU-state snapshots.

Set a source breakpoint in `led_task` before its yield to inspect
`arguments`, `arguments->period_ms`, `previous`, and `now`. Check the
current TCB name to distinguish instances. Resume and revisit it:
the timestamp must belong to that task and advance on its own LED interval.
LED2/LED3 blink at their configured intervals while LED5 cycles its three channels.
No firmware scheduling counter, panic record, or per-iteration register
check is expected in this version.

### Exercise F: confirm timekeeping without time slicing

Run without breakpoints for a few seconds, then pause and inspect
`os_ticks_ms` in the kernel scope. It should have advanced by roughly 1,000
per running second; the HSI oscillator is not a calibrated external clock.

Break at `SysTick_Handler`. IPSR is 15, and handler execution uses MSP.
The handler increments only `os_ticks_ms`: it must not change
`os_current_task` or request a new PendSV. If a yield had already pended
PendSV before the tick, that pending switch can legitimately run afterward.
The counter can continue while one task owns the CPU; only that task's
explicit yield lets its peers run. Disable the tick breakpoint before
observing the LED timing.

## 7. Startup and fault limitations

The custom `os_fault` record, panic implementation, and fault-handler overrides
were removed. Unhandled CPU faults enter the vendor startup's default looping
handlers. A powered LED is not proof that tasks are executing.
If execution stops, pause in IAR and inspect the live PC/call stack,
IPSR, PSP/MSP, and SCB CFSR/HFSR. BFAR/MMFAR are meaningful only when their
corresponding validity bits are set. No post-fault register snapshot is
maintained by this kernel.

### Startup HardFault in D-cache shutdown

In the earlier diagnostic version, the reported target state was IPSR `3` (HardFault),
CFSR `0x400` (IMPRECISERR), and HFSR `0x40000000` (FORCED), with
`SCB_DisableDCache` in the interrupted call stack. BFARVALID was clear,
so BFAR did not identify a faulting address.

The vendored CMSIS helper unconditionally cleans and invalidates cache RAM.
Calling it on a reset-disabled cache can attempt writeback from cache RAM
that has not been initialized. `board_init` now calls the helper only if
CCR.DC is set; otherwise it leaves the already-disabled D-cache alone.
If the cache was enabled, the existing clean-and-disable sequence is retained.
Caches remain disabled for this milestone. See the
[CMSIS cache initialization notes](https://arm-software.github.io/CMSIS_5/Core/html/group__Dcache__functions__m7.html).

The user confirmed LED operation after this startup change. The earlier
instruction model did not simulate cache writebacks, so its successful
context checks did not expose the physical failure. The cache guard is
retained for correctness even though runtime diagnostics were removed.

## 8. Completed checkpoint and optional learning exercises

- [x] User accepted milestone 1 as complete.
- [x] User confirmed the earlier two-LED application runs on the target.
- [ ] Confirm the RGB task cycles D9, D10, and D11 every 1,000 ms while
  LED2/LED3 retain their 300/800 ms blink intervals.
- [ ] Inspect each task's independent stack, argument pointer, and initial frame.
- [ ] Thread PSP/privilege and handler MSP/IPSR observed directly.
- [ ] Follow the five PendSV steps and compare saved/restored R4-R11.
- [ ] Confirm SysTick advances time without selecting a task.
- [ ] Inspect actual-count round-robin selection and wraparound.
- [ ] Check that task-local timestamps belong to the correct argument structure.

The unchecked items are optional follow-up exercises, not unfinished features.
**Stop here.** Keep one before/after register snapshot and all three stack ranges
from the demo as learning evidence. Configurable task capacity alone does not
make this a mature RTOS: there is no preemption, blocking, IPC, protection,
or runtime stack-error diagnosis. Add further mechanisms only after their
design is explicitly agreed.

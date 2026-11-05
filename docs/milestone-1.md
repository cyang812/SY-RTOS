# Milestone 1: two task stacks and cooperative context switching

**Target:** STM32F746G-DISCO, STM32F746NG Cortex-M7, C and IAR assembly,
ST-LINK/SWD. **Checkpoint:** lean milestone 1 with a time-only SysTick clock;
still exactly two cooperative tasks, not timer-driven scheduling.
The previously hardware-confirmed diagnostic version is saved in commit `d9a7fa3`.

| Deliverable | Repository-relative path |
| --- | --- |
| This walkthrough | `docs\milestone-1.md` |
| IAR workspace to open | `iar\milestone1.eww` |
| IAR project | `iar\milestone1.ewp` |
| Built executable | `iar\Debug\Exe\milestone1.out` |
| Linker map | `iar\Debug\List\milestone1.map` |
| Build evidence | `iar\Debug\List\build.log` |
| Off-board context-check evidence | `iar\Debug\List\context-validation.log` |

## What is already verified, and what is not

The installed IAR compiler, assembler, and linker **9.32.1.338** successfully
built this project using the local license: **0 errors, 0 warnings**.
The build utility itself reports **9.1.5.10207**; it is installed under
`C:\Program Files\IAR Systems\Embedded Workbench 9.1`.
The actual commands select **Cortex-M7, FPU=None** for all three build stages.

All **15 off-board test groups pass**, including parameterized task creation,
frame/register restoration, time-only SysTick, timed LEDs, cache startup,
and the FPU build guard.
They run the **actual IAR executable**
from its vendor reset handler through C initialization and task execution.
Unicorn executes the compiled C and assembly instructions; the harness supplies
the architectural exception entry/return and pending-PendSV behavior.
It does not emulate the complete STM32, real-time clock accuracy, NVIC timing,
ST-LINK, or board wiring.

Those checks cover 512 switches; all eight software-saved registers; initial
task entry R0 parameter/PC/LR/xPSR; exact PSP restoration; MSP balance and C-call
alignment; internal-memory placement; and complete decoding of executable
instruction ranges with no FPU instructions. The host harness supplies and
checks distinct r4-r11 patterns and detects corruption of each saved register;
there is no firmware register probe. Stack-guard or Thumb-frame corruption
still enters the firmware fault trap. Extended EXC_RETURN is rejected, basic-frame
alignment padding is handled, and a returning task reaches its fault trap.
The startup regression checks that an already-disabled D-cache receives no
clean-by-set/way writes, while an enabled cache is still cleaned and disabled.
It checks register operations, not physical cache RAM or bus-error behavior.
The LED regression checks GPIO configuration and executes both compiled
tasks through actual yields and controlled tick injections: toggles follow the
registered millisecond parameters, including across 32-bit counter rollover.
The test reads those arguments from the compiled registration calls, so changing
the demo periods does not require changing the kernel or test fixtures. Separate checks cover
the exact SysTick reload, task-creation limits, atomic-width time reads, and
SysTick returning to the same task or interrupted PendSV without scheduling.
The separate 512-switch test runs the compiled SVC/PendSV path with modeled
hardware exception entry/return.
The FPU-configuration check now reads C compiler options separately from
assembler options, fixing the old false failure after IAR saves the project.

**No physical board was programmed, reset, or debugged by the agent.**
The user confirmed both LEDs with the guarded cache-startup fix in the
checkpoint version. That fix and the LED GPIOs are retained here. The
parameterized, timebase-enabled firmware has not yet been tested on the board;
the debugger exercises below are still user-owned acceptance checks.
There is no known build/license blocker; hardware acceptance is still yours.
Generated outputs and local Python dependencies are ignored by Git.

## 1. The boundary of this milestone

There are exactly two statically allocated, privileged peer tasks. Each has
a control block and a 1 KiB task stack. A separate 2 KiB `CSTACK` is the
main/exception stack. Everything runs from internal flash and DTCM RAM.

The application learns just this interface from `kernel\os.h`:

```c
void os_init(void);
void os_create_task(OsTaskEntry entry, uint32_t parameter);
__NO_RETURN void os_start(void);
void os_yield(void);
uint32_t os_time_ms(void);
```

`OsTaskEntry` means `void (*)(uint32_t parameter)`. The application setup is:

```c
board_init();
os_init();
os_create_task(task_a, 800U);
os_create_task(task_b, 300U);
os_start();
```

Initialize once, register exactly two tasks, then start, all from privileged
Thread mode using MSP. Registration fills the existing static slots; there is
no heap and no task creation after start. Invalid order, a null entry, a third
task, or starting with fewer than two tasks enters `os_panic` with context fault
code 1. Start does not return.

A running task calls yield using PSP with interrupt masks clear. Every task
must remain in its loop rather than return. The parameter is application data;
the kernel does not interpret it as a delay, priority, or state.

The control block defined privately in `kernel\os.c` contains only
`saved_sp`. The two stack arrays supply the fixed bounds for stack checks.
`os_current_task` identifies the selected task; no READY/RUNNING flags are
needed because neither task can block. A private registration count and startup
flag enforce initialization order; they are not scheduling statistics.

There is no `task_step`, dummy arithmetic workload, runtime register probe,
per-iteration CPU snapshot, or scheduling-statistics collection.
Each task owns its previous toggle time and calls yield explicitly:

```c
static void task_a(uint32_t period_ms)
{
    uint32_t previous = os_time_ms();
    for (;;) {
        const uint32_t now = os_time_ms();
        if ((uint32_t)(now - previous) >= period_ms) {
            previous = now;
            board_shield_led3_toggle();
        }
        os_yield();
    }
}
```

These local variables belong to each task's call frame or saved registers,
not its control block. Task B uses the same elapsed-time pattern for LED2
with its own 300 ms parameter. Both contexts must survive yields without
application help.

There is no heap allocation, task deletion, blocking, IPC, task priority
scheduler, timer-driven RTOS scheduling, MPU isolation, FPU context support,
SDRAM, LCD, or other external-memory bring-up. Cortex-M7 instruction/data
caches stay disabled. We use the chip's reset **16 MHz HSI** clock.
There is no HAL timebase. SysTick is used solely for timekeeping, not scheduling.

ST/CMSIS own the vendor reset handler, vector scaffolding, peripheral/core
definitions, and system initialization. IAR owns C runtime initialization.
Our code owns task frames and context switching. Neither HAL nor CubeMX
generation is necessary. The vendored sources and licenses are described in
`vendor\README.md`.

### Shield LED demo

The supplied Easy Module Shield V1 schematic assigns its two discrete LEDs
to Arduino D12 and D13. Both are active high with existing series resistors:

| Task | Shield LED | Discovery GPIO | Toggle every |
| --- | --- | --- | --- |
| A | LED3 | D13 / PI1 | 800 ms |
| B | LED2 | D12 / PB14 | 300 ms |

`board_init` enables GPIOB/GPIOI and configures PB14/PI1 as push-pull outputs,
initially low. Task A calls `board_shield_led3_toggle`; task B calls
`board_shield_led2_toggle`. PI1 also drives the onboard green LD1, but the
demo does not depend on seeing it under the shield.

The tasks still yield cooperatively. A's full blink cycle is 1.6 seconds,
B's is 0.6 seconds; a full on/off cycle requires two toggles. A late-running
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
15,999: 16,000 core cycles per tick. The reload is range-checked, and a clock
that cannot divide exactly to 1,000 ticks/second is reported as fault code 8.
The timer remains disabled during task registration and starts in the
first-task SVC handler.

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
task.** A task that never yields can still starve its peer while ticks advance.

`os_time_ms` is one aligned 32-bit volatile read. The handler is the sole
writer while running, so neither a 64-bit read protocol nor interrupt masking
is needed for this Cortex-M7 counter.

The counter starts from zero at task launch and wraps modulo 2^32 after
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
| Task A or B | Thread / privileged | PSP |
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
| `0xFFFFFFF9` | Return to privileged Thread execution using MSP, basic frame; this is the initial SVC's incoming value |
| `0xFFFFFFFD` | Return to Thread execution using PSP, basic frame; used to enter/resume a task |
| `0xFFFFFFF1` | Return to Handler execution using MSP, basic frame; for example, SysTick returning to an interrupted PendSV |

Privilege is maintained by CONTROL, not selected by those EXC_RETURN values.
The handler's final `BX LR` tells the processor to unstack an exception frame,
not to fetch instructions from address `0xFFFFFFFD`.

## 3. Read the frame before reading the handler

`OsContext` in `kernel\os.c` is exactly 16 words, 64 bytes. `saved_sp`
points at its first word when a task is ready/suspended:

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

`os_create_task` constructs an artificial version of this frame:

- r0 is the supplied `uint32_t` parameter (800 for A, 300 for B in the demo).
- The other general-purpose registers start at zero.
- PC is its entry address with bit 0 cleared; xPSR supplies Thumb state.
- LR is `os_task_returned`, retaining the Thumb function-pointer bit. A task
  must never return into unrelated memory.
- The task-local timestamp is initialized by its own C code after launch.

`kernel\os.c` has compile-time assertions for word/pointer size, frame size
and offsets, stack size/alignment, and **TCB `saved_sp` at byte offset zero**.
The assembly's `STR R0, [R1]` depends on that last invariant.

**A running task's `saved_sp` is stale.** It is not its live PSP. The old
frame can already be consumed/overwritten. Inspect it as a complete frame
only while that task is suspended, or at the documented restore breakpoint.

## 4. Follow one launch and one yield

### Launch: SVC

`main` configures the board, calls `os_init`, registers the two task entries
and parameters with `os_create_task`, and calls `os_start`.
`os_port_start` executes `SVC 0`. Because boot is still on MSP, this SVC's
hardware frame is initially on MSP.

The SVC handler calls `os_start_first` on MSP, verifies this is the one
permitted startup call, starts the time-only SysTick clock, and receives
task A's `saved_sp`.
It loads r4-r11, advances to the hardware half of A's frame, and writes PSP.
It maintains privileged Thread execution and prepares EXC_RETURN
`0xFFFFFFFD`.

Boot will never resume. After its last C call has returned, the handler
resets MSP to the initial vector-table stack top, deliberately reclaiming
the abandoned boot/SVC frames. `BX LR` then unpacks A's artificial hardware
frame from PSP. Task A starts on its own stack with its registered parameter in R0.

### Yield: PendSV

Each task directly calls `os_yield`. That leaf assembly
function writes PendSV's write-one-to-set bit in ICSR, then executes DSB/ISB.
It does not touch r4-r11 or allocate a stack frame.
The interface requires a started, privileged Thread task with interrupt
masks clear. There is no per-iteration checkpoint or snapshot function.

When PendSV is taken from the task, hardware saves r0-r3/r12/LR/PC/xPSR
**on that task's PSP stack**. Handler code runs on MSP. Our assembly reads
PSP, stores r4-r11 immediately below the hardware frame, and writes the
resulting pointer into the current TCB.

`os_select_next` validates both saved frames and guards, then changes
`os_current_task` to the other peer and returns that task's saved stack pointer.
No states or statistics are updated.
The assembly loads the incoming r4-r11 and sets PSP to the incoming
hardware frame. Its `BX LR`, still using `0xFFFFFFFD`, resumes that task.

The `{R3, LR}` pushes around the handler's C calls preserve EXC_RETURN and
keep MSP 8-byte aligned at the call boundary. No task priority algorithm is
hidden in this code: SVC/PendSV **exception** priorities are not task
priorities. Only an explicit yield causes peer switching.
Every task has the same basic PSP EXC_RETURN, so this port does not need a
separate per-task EXC_RETURN slot. The ordinary task LR is still preserved
in the hardware half of its frame.

## 5. Build and prepare IAR without yet downloading

Open `iar\milestone1.eww`, select **Debug**, and build. The sole project
configuration is intentionally unoptimized and includes debug/instruction
listings. From a repository-root PowerShell:

```powershell
& 'C:\Program Files\IAR Systems\Embedded Workbench 9.1\common\bin\IarBuild.exe' `
    '.\iar\milestone1.ewp' -build Debug -log all
```

Review project options before your first download:

| Option | Required value |
| --- | --- |
| General target | ST STM32F746NG, Cortex-M7, little endian |
| FPU | **None**, not the device's available VFPv5 |
| C compiler | Debug, no optimization; preinclude `config\integer_only.h` |
| Linker | `iar\stm32f746ng.icf`; entry `Reset_Handler` |
| Debugger | ST-LINK, SWD, run to `main` |
| Download | Internal-flash loader for STM32F74xxG; verify download |
| Reset | A chip hardware/system reset that resets peripherals, not core-only reset or attach to old firmware |

The project contains the matching installed C-SPY/ST-LINK option schemas.
Changing device selection can change IAR's default FPU choice: the preinclude
guard deliberately makes such an FPU-enabled build fail.

The verified build uses 2,996 bytes of readonly code, 56 bytes of readonly
data, and 4,164 bytes of readwrite memory including both task stacks and MSP.
Each control block is four bytes (previously 48). The heap block remains
size zero. Consult `iar\Debug\List\milestone1.map` for future builds.
The current stack placement is:

| Stack | Bottom inclusive | Top exclusive / empty SP | Initial `saved_sp` |
| --- | --- | --- | --- |
| Task A, `os_task_stacks[0]`, 1 KiB | `0x20000008` | `0x20000408` | `0x200003C8` |
| Task B, `os_task_stacks[1]`, 1 KiB | `0x20000408` | `0x20000808` | `0x200007C8` |
| MSP, `CSTACK`, 2 KiB | `0x2000F800` | `0x20010000` | Not a task context |

Each task's bottom eight words are `0xDEADBEEF` guards; the rest is initialized
to zero, then the artificial frame's R0/LR/PC/xPSR fields are filled.
These guards detect sampled damage; **they do not prevent overflow or provide
MPU protection**.

In the 512-switch instruction run without injected ticks, the deepest observed
Thread PSP use was 16 bytes per task, and the deepest saved switch context
occupied 80 bytes per task. Those peaks are at different instruction boundaries.
The deepest observed handler MSP use was 104 bytes. These are observations of the
current off-board run, not a universal worst-case stack guarantee. A SysTick
that interrupts a handler also adds a hardware exception frame on MSP.

## 6. Download and inspect the lean firmware

Connect the board using its **ST-LINK USB connector**, keeping the factory
on-board SWD connection. You now choose **Download and Debug** in IAR
(`Ctrl+D`) and own the programming/reset/debug actions. The normal run-to
breakpoint should stop at `main`.

Use Registers, Watch, Memory, Disassembly, and Breakpoints. Keep only one
or two exercise breakpoints enabled at a time to avoid exhausting hardware
breakpoint comparators. Add code breakpoints by the public symbol names
below, or navigate to them in Disassembly.

### Exercise A: inspect two frames before either task runs

Set a breakpoint at `os_port_start`, then Go. At this point `os_init` has
and both `os_create_task` calls have completed, but SVC has not executed.

Watch `os_tasks[0]`, `os_tasks[1]`, `os_current_task`, and `os_fault`.
Expand `(OsContext *)os_tasks[0].saved_sp` and its task B
equivalent, or view 16 little-endian 32-bit words in Memory.

Verify the two stack ranges in the table and the two distinct entry PCs.
The initial R0 values are 800 and 300; other general-purpose registers
are zero, and xPSR is `0x01000000`. The task LR is the
Thumb address of `os_task_returned`. Each TCB has only its `saved_sp` field;
there are no task-state fields, counters, tags, or debug snapshot structure.

Also verify VTOR `0x08000000`, SysTick CTRL zero and LOAD 15,999, and cache-enable bits
CCR.IC/CCR.DC clear. CPACR's CP10/CP11 fields and FPCCR's ASPEN/LSPEN bits
are clear. The active stack is still MSP; CONTROL is zero.

### Exercise B: watch SVC change the return stack

Disable the earlier breakpoint; break at `SVC_Handler`. Go into the SVC.
Observe IPSR 11, LR `0xFFFFFFF9`, and an active MSP. Its basic hardware
frame belongs to boot, not task A.

Next break at `os_svc_exception_return`. Before its `BX LR`, verify:
LR is `0xFFFFFFFD`, PSP is A's initial `saved_sp + 32`, r4-r11 contain
A's initial values, and MSP has been reclaimed to `0x20010000`.

Instruction-step that `BX LR` in Disassembly, before executing the task
entry's C prologue. Verify Thread mode/IPSR zero, CONTROL 2, live PSP
`0x20000408` and PC at `task_a`. Hardware-restored R0 is 800, and
r1-r3/r12 are zero; LR/xPSR should match the artificial frame.
SysTick CTRL's low three bits are now set (ENABLE/TICKINT/core clock).

### Exercise C: observe the two halves of PendSV's save

Break at `os_yield` and Go. The first hit belongs to A.
Record the live PSP and **all eight** r4-r11 values as displayed, even if
several happen to be zero. There are no artificial register tags in firmware.

Then break at `PendSV_Handler` and Go through the yield. Debugger
instruction stepping can temporarily mask interrupts; use **Go to a
handler breakpoint** if the pending exception does not enter while stepping.

At entry, verify IPSR 14 and LR `0xFFFFFFFD`. PSP points to the hardware
frame on A's stack, while the handler's active SP is MSP. Hardware has
not saved r4-r11. The stacked PC is a continuation inside `os_yield`;
the precise instruction depends on exception acceptance timing.

Break at `os_pendsv_saved` and Go. The eight additional words are now
saved below the hardware words, and `os_tasks[0].saved_sp` has been updated.
Compare its `OsContext.r4_r11[0]` through `[7]` to your recorded values.
Compare the hardware half to the interrupted register/PC/LR/xPSR state.
The ordinary aligned case has `saved_sp = recorded_live_PSP - 64`.

### Exercise D: restore B, then prove A resumes unchanged

At the first `os_pendsv_exception_return`, the selector has finished:
`os_current_task == &os_tasks[1]`. A's complete context is now saved.
The restored r4-r11 are B's initial zeros. PSP points at B's
hardware frame, and MSP is back at `0x20010000`.

Step the exception-return `BX LR` before B's C prologue. Verify B's entry
PC, R0 parameter 300, live PSP `0x20000808`, CONTROL 2, and IPSR zero. The stack and entry
must not be A's.

Keep the exception-return breakpoint and Go once more. B's first yield
selects A again. Before the final `BX LR`, compare A's restored r4-r11
with your earlier values. After exception return, its live PSP must equal
your earlier recorded PSP. It resumes inside yield and returns to its own
task loop, rather than restarting the task.

R0/R1 are deliberately scratch registers used by `os_yield`. Exception
return restores their **interrupted** values, not their values before calling
that function. Distinguish hardware exception preservation from the C ABI's
caller-saved versus callee-saved register contract.

### Exercise E: inspect task-local work

Disable exercise breakpoints, run for a while, then halt in Thread mode
or at `os_pendsv_exception_return`. Use `os_current_task` to identify the
selected task and the Registers window for live CONTROL/IPSR/PSP/MSP.
In Thread mode, CONTROL is 2 and IPSR zero; interrupt masks are zero.
Handler execution uses MSP. Check both eight-word guards.

Set a source breakpoint in each task just before its yield to inspect
`period_ms`, `previous`, and `now` in the Locals window. Resume and revisit it:
the timestamp must belong to that task and advance on its own LED interval.
The two LEDs show the configured elapsed-time intervals.
`os_fault.code` must remain zero. No firmware scheduling counter or
per-iteration register check is expected in this version.

### Exercise F: confirm timekeeping without time slicing

Run without breakpoints for a few seconds, then pause and inspect
`os_ticks_ms` in the kernel scope. It should have advanced by roughly 1,000
per running second; the HSI oscillator is not a calibrated external clock.

Break at `SysTick_Handler`. IPSR is 15, and handler execution uses MSP.
The handler increments only `os_ticks_ms`: it must not change
`os_current_task` or request a new PendSV. If a yield had already pended
PendSV before the tick, that pending switch can legitimately run afterward.
The counter can continue while one task owns the CPU; only that task's
explicit yield lets its peer run. Disable the tick breakpoint before
observing the LED timing.

## 7. Fail loudly, and interpret the failure

The diagnostic declarations are separate in `kernel\os_fault.h`.
`os_panic` disables maskable interrupts, captures core fault/status registers
in `os_fault`, and loops without requiring a debugger or semihosted output.
Halt and inspect it rather than treating an unchanging LED as a diagnosis.

| `os_fault.code` | Meaning |
| --- | --- |
| 0 | No recorded fault |
| 1 | Invalid task/CPU context, startup, or unsupported EXC_RETURN |
| 2 | Stack bounds/alignment or damaged guard |
| 3 | Invalid saved Thread frame, PC/Thumb state, or padding bounds |
| 4 | A task returned instead of remaining in its loop |
| 6 | CPU exception; inspect IPSR/CFSR/HFSR and valid fault addresses |
| 7 | Board is not in the expected reset-clock/cache/FPU-disabled state |
| 8 | Core-clock frequency cannot provide the requested 1 ms SysTick reload |

Code 5 was used by the removed register probe. The remaining fault codes
retain their original numbers so existing fault reports remain meaningful.

For code 7, check the chip-reset strategy rather than adding clock/HAL
initialization to the kernel. Core-only reset/attach can leave peripheral
clock state from earlier firmware. For code 6, MMFAR/BFAR are meaningful
only when their corresponding CFSR validity bits are set.

### Startup HardFault in D-cache shutdown

The reported target state was `os_fault.code = 6`, IPSR `3` (HardFault),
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

The new binary regression failed on the old startup path and passes with
the guard. The earlier instruction model did not simulate cache writebacks,
which is why its context checks did not expose this hardware failure.
The user confirmed that the onboard LED blinks with the guarded startup.
The model alone could not establish that physical result. The remaining
debugger exercises still check fault state, timestamps, and register restoration.

## 8. Reproduce the off-board checks, if desired

Python is not a firmware build dependency. To run the optional binary checks:

```powershell
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r .\tools\requirements.txt
.\.venv\Scripts\python.exe .\tools\validate_context.py
```

The full command runs all 15 groups; no known failing test is excluded.
The project-option check reads options per tool, so the assembler's empty
`PreInclude` no longer replaces the compiler's configured preinclude.
Individual tests can also be selected:

```powershell
.\.venv\Scripts\python.exe .\tools\validate_context.py `
    ContextTests.test_512_switches_and_live_registers `
    ContextTests.test_board_only_cleans_an_enabled_dcache `
    ContextTests.test_systick_does_not_schedule_and_wraps
```

Build the IAR executable first. The validator uses its default installed-IAR
path for the negative FPU compilation check; pass `--iar` if yours differs.
The modeled padding case deliberately creates a non-AAPCS-aligned interrupted
SP solely to check hardware-frame padding restoration. It does not change
the firmware's aligned cooperative call sites.

The model does not replace the debugger exercises: hardware stacking,
exception acceptance/return, reset/download behavior, and electrical board
operation must still be confirmed on your actual target.

## Physical acceptance checkpoint: still pending

- [x] Download the cache-startup fix and confirm board initialization completes
  (user confirmed both LEDs in the diagnostic checkpoint version).
- [ ] Download the timebase-enabled version and confirm both LEDs blink
  with the configured 800/300 ms toggle intervals.
- [ ] Two separate task stack ranges, R0 parameters, and initial frames confirmed.
- [ ] Thread PSP/privilege and handler MSP/IPSR observed directly.
- [ ] SVC starts A; A's yield starts B; B's yield resumes A.
- [ ] All eight r4-r11 values and exact PSP survive each task's suspension.
- [ ] Hardware-frame fields match at exception return; guards remain intact.
- [ ] Task-local timestamps advance independently, `os_fault.code` remains zero,
  caches/FPU access remain disabled, and SysTick advances time without scheduling.
- [ ] With the shield connected and powered, LED3 follows task A and LED2
  follows task B at their registered millisecond intervals.

**Stop here.** Keep one before/after register snapshot and both stack ranges
as your learning evidence. No timer scheduling, priorities, blocking, IPC,
FPU support, or protection mechanism is added until you explicitly approve
the next design checkpoint.

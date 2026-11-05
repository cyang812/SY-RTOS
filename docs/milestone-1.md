# Milestone 1: two task stacks and cooperative context switching

**Target:** STM32F746G-DISCO, STM32F746NG Cortex-M7, C and IAR assembly,
ST-LINK/SWD. **Checkpoint:** milestone 1 only.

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

Nine selected off-board groups pass: the seven firmware/context groups,
the startup cache-state regression, and the two-shield-LED regression.
They run the **actual IAR executable**
from its vendor reset handler through C initialization and task execution.
Unicorn executes the compiled C and assembly instructions; the harness supplies
the architectural exception entry/return and pending-PendSV behavior.
It does not emulate the complete STM32, NVIC timing, ST-LINK, or board wiring.

Those checks cover 512 switches; all eight software-saved registers; initial
task arguments/PC/LR/xPSR; exact PSP restoration; MSP balance and C-call
alignment; internal-memory placement; and complete decoding of executable
instruction ranges with no FPU instructions. Corrupting each of r4-r11, a stack guard, or a
Thumb-state frame is detected. Extended EXC_RETURN is rejected, basic-frame
alignment padding is handled, and a returning task reaches its fault trap.
The startup regression checks that an already-disabled D-cache receives no
clean-by-set/way writes, while an enabled cache is still cleaned and disabled.
It checks register operations, not physical cache RAM or bus-error behavior.
The LED regression checks both GPIO configurations and toggle boundaries
at 16,384, 32,768, and 49,152 iterations, plus no early toggle at 8,192.
The full suite has ten groups. Its pre-existing FPU-configuration parser
check still fails after IAR expands the project options: an empty assembler
`PreInclude` masks the C compiler's valid one in the test's flat option lookup.
That test-parser issue is unchanged by the LED update; the current IAR build
still uses FPU=None and the C integer-only preinclude.

**No physical board was programmed, reset, or debugged by the agent.**
The user reported a startup HardFault in `SCB_DisableDCache`; the guarded
startup fix below passed the software checks, and the user confirmed that
the onboard LED blinks after downloading it. The detailed register/stack
exercises remain separate acceptance checks. The restored two-shield-LED
demo still needs user-owned physical confirmation.
There is no known build/license blocker; hardware acceptance is still yours.
Generated outputs and local Python dependencies are ignored by Git.

## 1. The boundary of this milestone

There are exactly two statically allocated, privileged peer tasks. Each has
a control block and a 1 KiB task stack. A separate 2 KiB `CSTACK` is the
main/exception stack. Everything runs from internal flash and DTCM RAM.

There is no heap allocation, task deletion, blocking, IPC, task priority
scheduler, timer-driven RTOS scheduling, MPU isolation, FPU context support,
SDRAM, LCD, or other external-memory bring-up. Cortex-M7 instruction/data
caches stay disabled. We use the chip's reset **16 MHz HSI** clock.
There is no HAL timebase: SysTick is explicitly disabled.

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
| A | LED3 | D13 / PI1 | 16,384 completed iterations |
| B | LED2 | D12 / PB14 | 32,768 completed iterations |

`board_init` enables GPIOB/GPIOI and configures PB14/PI1 as push-pull outputs,
initially low. Task A calls `board_shield_led3_toggle`; task B calls
`board_shield_led2_toggle`. PI1 also drives the onboard green LD1, but the
demo does not depend on seeing it under the shield.

The tasks still yield cooperatively. A blinks twice as fast as B while they
alternate; a full on/off cycle requires two toggles. These are workload-
dependent rates, not calibrated Hz, and no timer scheduler is added.
**A blinking LED is not evidence of correct context restoration.**
Shield power is assumed supplied by the hardware connection; VCC handling
and sensor initialization are outside this firmware. The hardware-confirmed
cache-startup guard is unchanged.

## 2. Separate three ideas: mode, privilege, and stack

| Where execution is | Mode / privilege | Active stack |
| --- | --- | --- |
| Reset, runtime, `main`, `os_init`, `os_start` | Thread / privileged | MSP |
| Task A or B | Thread / privileged | PSP |
| SVC, PendSV, fault handlers | Handler / privileged | MSP |

In a task, `CONTROL = 2`: bit 1 selects PSP, bit 0 remains zero
(privileged), and bit 2 (FPCA) remains zero. `IPSR = 0` means Thread mode.
In a handler, `IPSR` identifies the exception: 11 for SVC, 14 for PendSV.
**Handler execution always uses MSP**, regardless of the Thread stack
selection; do not use CONTROL.SPSEL alone to identify a handler's stack.

EXC_RETURN is not an ordinary function address. In the handler's LR:

| Value | Meaning for this milestone |
| --- | --- |
| `0xFFFFFFF9` | Return to privileged Thread execution using MSP, basic frame; this is the initial SVC's incoming value |
| `0xFFFFFFFD` | Return to Thread execution using PSP, basic frame; used to enter/resume a task |

Privilege is maintained by CONTROL, not selected by those EXC_RETURN values.
The handler's final `BX LR` tells the processor to unstack an exception frame,
not to fetch instructions from address `0xFFFFFFFD`.

## 3. Read the frame before reading the handler

`OsContext` in `kernel\os.h` is exactly 16 words, 64 bytes. `saved_sp`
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

`create_task` constructs an artificial version of this frame:

- r0 points at that task's own control block.
- PC is its entry address with bit 0 cleared; xPSR supplies Thumb state.
- LR is `os_task_returned`, retaining the Thumb function-pointer bit. A task
  must never return into unrelated memory.
- r4-r11 start with task-specific recognizable values.

`kernel\os.c` has compile-time assertions for word/pointer size, frame size
and offsets, stack size/alignment, and **TCB `saved_sp` at byte offset zero**.
The assembly's `STR R0, [R1]` depends on that last invariant.

**A running task's `saved_sp` is stale.** It is not its live PSP. The old
frame can already be consumed/overwritten. Inspect it as a complete frame
only while that task is suspended, or at the documented restore breakpoint.

## 4. Follow one launch and one yield

### Launch: SVC

`main` configures the board, creates the two frames, and calls `os_start`.
`os_port_start` executes `SVC 0`. Because boot is still on MSP, this SVC's
hardware frame is initially on MSP.

The SVC handler calls `os_start_first` on MSP, verifies this is the one
permitted startup call, and receives task A's `saved_sp`.
It loads r4-r11, advances to the hardware half of A's frame, and writes PSP.
It maintains privileged Thread execution and prepares EXC_RETURN
`0xFFFFFFFD`.

Boot will never resume. After its last C call has returned, the handler
resets MSP to the initial vector-table stack top, deliberately reclaiming
the abandoned boot/SVC frames. `BX LR` then unpacks A's artificial hardware
frame from PSP. Task A starts with its own argument and stack.

### Yield: PendSV

The task's register probe explicitly calls `os_yield`. That leaf assembly
function writes PendSV's write-one-to-set bit in ICSR, then executes DSB/ISB.
It does not touch r4-r11 or allocate a stack frame.
The API is for a started, privileged Thread task with interrupt masks clear;
`os_checkpoint` checks those preconditions before the demonstration's probe.

When PendSV is taken from the task, hardware saves r0-r3/r12/LR/PC/xPSR
**on that task's PSP stack**. Handler code runs on MSP. Our assembly reads
PSP, stores r4-r11 immediately below the hardware frame, and writes the
resulting pointer into the current TCB.

`os_select_next` validates both saved frames and guards, makes the outgoing
task ready, chooses the other peer, updates counters, and makes it running.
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

The build produces current flash/RAM usage in `iar\Debug\List\milestone1.map`.
The heap block remains size zero. The current stack placement is:

| Stack | Bottom inclusive | Top exclusive / empty SP | Initial `saved_sp` |
| --- | --- | --- | --- |
| Task A, `os_task_stacks[0]`, 1 KiB | `0x20000000` | `0x20000400` | `0x200003C0` |
| Task B, `os_task_stacks[1]`, 1 KiB | `0x20000400` | `0x20000800` | `0x200007C0` |
| MSP, `CSTACK`, 2 KiB | `0x2000F800` | `0x20010000` | Not a task context |

Each task's bottom eight words are `0xDEADBEEF` guards; the rest initially
uses `0xA5A5A5A5` stack paint except for the artificial frame.
These guards detect sampled damage; **they do not prevent overflow or provide
MPU protection**.

In the normal 512-switch instruction run, the deepest observed Thread PSP
use was 80 bytes per task, and the deepest saved switch context occupied
128 bytes per task. Those peaks are at different instruction boundaries.
The deepest observed MSP use was 128 bytes. These are observations of the
current off-board run, not a universal worst-case stack guarantee.

## 6. Your first download and debugger exercise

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
completed but SVC has not executed.

Watch `os_tasks[0]`, `os_tasks[1]`, `os_current_task`, `os_debug`, and
`os_fault`. Expand `(OsContext *)os_tasks[0].saved_sp` and its task B
equivalent, or view 16 little-endian 32-bit words in Memory.

Verify the two stack ranges in the table, both states READY (0),
`os_debug.started = 0`, and the two distinct task arguments/entry PCs.
The initial r4/r11 values are respectively `0xA0000004`/`0xA000000B`
and `0xB0000004`/`0xB000000B`. Both xPSRs are `0x01000000`.
The task LR is the Thumb address of `os_task_returned`.

Also verify VTOR `0x08000000`, SysTick CTRL zero, and cache-enable bits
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
`0x20000400`, PC at `task_a`, and r0 equal to `&os_tasks[0]`.
The hardware words r1-r3/r12/LR/xPSR should also match the artificial frame.

### Exercise C: observe the two halves of PendSV's save

Break at `os_probe_before_yield` and Go. The first hit belongs to A.
Record the live PSP and **all eight** r4-r11 values: A's tag plus register
numbers 4 through 11.

Then break at `PendSV_Handler` and Go through the yield. Debugger
instruction stepping can temporarily mask interrupts; use **Go to a
handler breakpoint** if the pending exception does not enter while stepping.

At entry, verify IPSR 14 and LR `0xFFFFFFFD`. PSP points to the hardware
frame on A's stack, while the handler's active SP is MSP. Hardware has
not saved r4-r11. The stacked PC is a continuation inside `os_yield`;
the precise instruction depends on exception acceptance timing.

Break at `os_pendsv_saved` and Go. The eight additional words are now
saved below the hardware words, and `os_tasks[0].saved_sp` has been updated.
Compare its `OsContext.r4` through `.r11` to your recorded register values.
Compare the hardware half to the interrupted register/PC/LR/xPSR state.
The ordinary aligned case has `saved_sp = recorded_live_PSP - 64`.

### Exercise D: restore B, then prove A resumes unchanged

At `os_pendsv_exception_return`, the C selector has finished:
B is current/RUNNING, A is READY, A's yield count and the switch count
are one. The restored r4-r11 are B's initial values. PSP points at B's
hardware frame, and MSP is back at `0x20010000`.

Step the exception-return `BX LR` before B's C prologue. Verify B's entry
PC, B's TCB argument in r0, live PSP `0x20000800`, CONTROL 2, and IPSR zero.
The stack and argument must not be A's.

Disable those breakpoints and break at `os_probe_after_yield`. Go. B first
has to yield before A can reach this label. Verify the resumed task is A,
its PSP equals your earlier recorded value, and every r4-r11 value matches.
Repeat once for B's `0xB0000000` tag.

The probe then checks the actual registers itself and restores its caller's
own callee-saved registers from that task's stack. `register_failure` must
stay zero; a failure records the first wrong register number (4 through 11)
and enters `os_panic`.

R0/R1 are deliberately scratch registers used by `os_yield`. Exception
return restores their **interrupted** values, not their values before calling
that function. Distinguish hardware exception preservation from the C ABI's
caller-saved versus callee-saved register contract.

### Exercise E: run, halt, and check stable task state

Disable exercise breakpoints, run for a while, then halt in Thread mode
or at `os_pendsv_exception_return` for a stable completed selection.
Both `iterations` and `register_checks` must have advanced.
One task is RUNNING and the other READY; their work/tag/stack data is
independent. `os_debug.switches` advances only through explicit yields.

Check both eight-word guards and the remaining stack paint. Inspect
`os_debug.last_thread_control/ipsr/psp/msp`, mask snapshots, and
`handler_msp`. The thread snapshots must report CONTROL 2, IPSR zero,
and PRIMASK/BASEPRI/FAULTMASK zero. The last handler MSP snapshot should
be the separate MSP top.

If halted inside the selector's individual C assignments, state/counters
can be transient. Resume to the final return breakpoint before checking
the stable one-running/one-ready invariant.

## 7. Fail loudly, and interpret the failure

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
| 5 | Register probe mismatch; inspect that task's `register_failure` |
| 6 | CPU exception or unexpected SysTick; inspect IPSR/CFSR/HFSR and valid fault addresses |
| 7 | Board is not in the expected reset-clock/cache/FPU-disabled state |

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
debugger exercises still check fault state, counters, and register restoration.

## 8. Reproduce the off-board checks, if desired

Python is not a firmware build dependency. To run the optional binary checks:

```powershell
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r .\tools\requirements.txt
.\.venv\Scripts\python.exe .\tools\validate_context.py
```

The full command includes the known FPU option-parser failure described
above. The firmware/context checks are independent of that project-option
lookup; the LED update does not change the parser or your IAR project settings.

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
  (user confirmed the onboard LED blinks).
- [ ] Two separate task stack ranges and correct initial arguments confirmed.
- [ ] Thread PSP/privilege and handler MSP/IPSR observed directly.
- [ ] SVC starts A; A's yield starts B; B's yield resumes A.
- [ ] All eight r4-r11 values and exact PSP survive each task's suspension.
- [ ] Hardware-frame fields match at exception return; guards remain intact.
- [ ] Both register-check counters advance, `os_fault.code` remains zero,
  and caches/FPU access/SysTick remain disabled.
- [ ] With the shield connected and powered, LED3 follows task A and LED2
  follows task B at half A's blink rate.

**Stop here.** Keep one before/after register snapshot and both stack ranges
as your learning evidence. No timer scheduling, priorities, blocking, IPC,
FPU support, or protection mechanism is added until you explicitly approve
the next design checkpoint.

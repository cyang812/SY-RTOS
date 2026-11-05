# SY-RTOS: Cortex-M learning kernel

Milestone 1 targets the **STM32F746G-DISCO** (STM32F746NG, Cortex-M7)
with **IAR Embedded Workbench for Arm** and **ST-LINK over SWD**.

It contains exactly two static, privileged tasks. Each has its own stack.
An SVC starts the first task; explicit cooperative yields request PendSV,
which saves one task's context and restores the other's. Tasks use PSP and
handlers use MSP.

The application-facing interface is `os_init`, `os_create_task`, `os_start`,
`os_yield`, and `os_time_ms`. Register exactly two tasks before starting;
each receives a `uint32_t` parameter in its initial R0 register.
Each kernel task control block records its saved SP, stack base, and size.
There is no always-on register probe, per-iteration snapshot, task-state
flag, scheduling-statistics collection, runtime guards, or panic/fault record.
Only SVC and PendSV are implemented in the assembly file; start and yield
requests are ordinary C functions.

```c
os_init();
os_create_task(task_a, 800U);
os_create_task(task_b, 300U);
os_start();
```

SysTick provides a **1 ms timebase only**. Its handler increments time; it
does not select tasks or request PendSV. A task that never yields still
prevents the other task from running, even though time keeps advancing.
The 32-bit millisecond counter starts in `os_start` and wraps after about
49.7 days; it does not persist across reset.

There is no tick scheduler, heap, blocking API, IPC, task deletion, MPU
isolation, floating-point context support, or external-memory setup.
Cortex-M7 instruction/data caches stay disabled. The board uses the reset
16 MHz HSI clock. Neither CubeMX nor HAL is required.

The shield LED demo uses **LED3 on D13/PI1** for task A and **LED2 on
D12/PB14** for task B. The parameters are elapsed-time intervals: A toggles
every **800 ms**, B every **300 ms** (full blink cycles: 1.6 and 0.6 seconds).
Both tasks poll time and explicitly yield while waiting; no blocking delay
is introduced. Cooperative scheduling can delay a toggle if another task
does not yield. PI1 also drives onboard LD1.
Shield power is assumed available; the firmware does not manage VCC or
initialize sensors. The working conditional D-cache shutdown fix is retained.

## Task control blocks and stacks

`OsTaskControlBlock` in `kernel\os.c` describes one task's stack:

- `saved_sp`: the suspended register context's address; it must be the first
  field because SVC/PendSV access it at byte offset zero.
- `stack_base`: the lowest address of the task's stack allocation.
- `stack_words`: the allocation size in 32-bit words, not current usage.

Task creation passes `stack_base + stack_words` to `initialize_stack`.
That helper builds the hardware frame by decrementing SP for xPSR, PC, LR,
R12, R3, R2, R1, and the R0 parameter, then reserves and initializes the
eight software-saved register words. It returns SP pointing at saved R4.
The TCB stores that returned pointer; there is no separate register block
or copy inside the TCB.

This follows the Cortex-M arrangement used by FreeRTOS: a
[saved top-of-stack field and stack allocation metadata](https://github.com/FreeRTOS/FreeRTOS-Kernel/blob/V11.1.0/tasks.c)
in the TCB, with registers saved on the stack by the
[processor port](https://github.com/FreeRTOS/FreeRTOS-Kernel/blob/V11.1.0/portable/IAR/ARM_CM7/r0p1/portasm.s).
We omit priorities, ready/event lists, and other metadata until their
mechanisms exist here.

The CPU's PSP is the live pointer while a task runs. `saved_sp` is updated
when PendSV switches that task out; it is not a live PSP mirror. The stack
base and size remain fixed across switches.

## Teaching-version preconditions

This version deliberately omits runtime validation:

- Call `board_init` and `os_init` once after a full chip reset, before task
  registration. The board clock is the reset 16 MHz HSI.
- Register exactly two valid, non-returning tasks before `os_start`; no task
  creation or reinitialization is allowed after starting.
- Call `os_yield` only from a running privileged task using PSP, with
  interrupt masks clear. The time-only SysTick handler must not yield.
- Keep each task within its 1 KiB stack and use integer-only execution.

These are caller responsibilities, not checked conditions. Task entry LR
is zero; returning from a task faults instead of entering a custom trap.
Stack corruption and invalid setup are not diagnosed. Unhandled CPU faults
use the unmodified vendor startup's default looping handlers.
The FPU=None build setting and compile-time integer-only restriction remain.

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
automated steps.** The [milestone walkthrough](docs/milestone-1.md) is kept
as an earlier learning snapshot; its old project paths have not been revised.
Use the current build paths above and the annotated PendSV handler below.

## Reading order

1. `src\main.c`: the two tasks and the explicit yield exercise.
2. `kernel\os.h`: initialization, task registration, start, yield, and time.
3. `kernel\os.c`: conventional task control blocks and descending-SP initialization.
4. `kernel\os_port_iar.s`: SVC, annotated PendSV stack layout, and exception return.
5. `iar\stm32f746ng.icf`: internal flash/DTCM and the separate MSP stack.

The vendor startup and CMSIS files are unmodified upstream support,
not kernel code. See [vendor provenance and licenses](vendor/README.md).
This is a learning checkpoint, not a production RTOS. No next milestone
is implemented until the checkpoint is explicitly approved.

# SY-RTOS: Cortex-M learning kernel

Milestone 1 targets the **STM32F746G-DISCO** (STM32F746NG, Cortex-M7)
with **IAR Embedded Workbench for Arm** and **ST-LINK over SWD**.

It contains exactly two static, privileged tasks. Each has its own stack.
An SVC starts the first task; explicit cooperative yields request PendSV,
which saves one task's context and restores the other's. Tasks use PSP and
handlers use MSP.

There is no tick scheduler, heap, blocking API, IPC, task deletion, MPU
isolation, floating-point context support, or external-memory setup.
Cortex-M7 instruction/data caches stay disabled. The board uses the reset
16 MHz HSI clock. Neither CubeMX nor HAL is required.

The shield LED demo uses **LED3 on D13/PI1** for task A and **LED2 on
D12/PB14** for task B. A toggles every 16,384 completed iterations, B every
32,768: A blinks twice as fast while the tasks alternate. These are
workload-dependent intervals, not fixed Hz. PI1 also drives onboard LD1.
Shield power is assumed available; the firmware does not manage VCC or
initialize sensors. The working conditional D-cache shutdown fix is retained.

## Open and build

Open `iar\milestone1.eww` in IAR and select `Debug`.
The project is `iar\milestone1.ewp`.

From PowerShell, using the installation available when this milestone was
prepared:

```powershell
& 'C:\Program Files\IAR Systems\Embedded Workbench 9.1\common\bin\IarBuild.exe' `
    '.\iar\milestone1.ewp' -build Debug -log all
```

The executable is `iar\Debug\Exe\milestone1.out`; the map and instruction
listings are under `iar\Debug\List`. Vendor dependencies are checked in,
so building does not download anything.

**Downloading and debugging the physical board are your steps, not
automated steps.** Follow [the milestone walkthrough](docs/milestone-1.md)
for the explanation, register/stack exercises, and acceptance criteria.

## Reading order

1. `src\main.c`: the two tasks and the explicit yield exercise.
2. `kernel\os.h` and `kernel\os.c`: control blocks and initial stack frames.
3. `kernel\os_port_iar.s`: SVC, PendSV, and exception return.
4. `src\register_probe_iar.s`: eight real registers kept live across a yield.
5. `iar\stm32f746ng.icf`: internal flash/DTCM and the separate MSP stack.

The vendor startup and CMSIS files are unmodified upstream support,
not kernel code. See [vendor provenance and licenses](vendor/README.md).
This is a learning checkpoint, not a production RTOS. No next milestone
is implemented until the checkpoint is explicitly approved.

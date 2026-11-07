# SY-RTOS

A small RTOS built from scratch to learn Cortex-M fundamentals.
Current target: **STM32F746G-DISCO (Cortex-M7)** with **C, IAR, and ST-LINK/SWD**.
This is a learning project, not a production-ready RTOS.

## Milestones

| Milestone | Status | Focus |
| --- | --- | --- |
| [1: Cooperative task switching](docs/milestone-1.md) | Complete | Static tasks, independent stacks, explicit yield, and time-only SysTick |
| [2: Fixed-priority preemption](docs/milestone-2.md) | Implemented; time-slicing demo verified on board | Priorities, equal-priority time slicing, delay/wakeup, and idle |

Implementation details, build instructions, and debugger exercises belong in
the milestone documents.

## Roadmap

Proposed next milestones:

3. Event-driven blocking, synchronization, and inter-task communication.
4. Robustness, memory protection, and selected Cortex-M capabilities.

Milestone 1 is preserved on its checkpoint branch. Milestone 2 is implemented
on `milestone2`; additional debugger checks remain. Each later milestone will
be designed and agreed before implementation.

# SY-RTOS

A small RTOS built from scratch to learn Cortex-M fundamentals.
Current target: **STM32F746G-DISCO (Cortex-M7)** with **C, IAR, and ST-LINK/SWD**.
This is a learning project, not a production-ready RTOS.

## Milestones

| Milestone | Status | Focus |
| --- | --- | --- |
| [1: Cooperative task switching](docs/milestone-1.md) | Complete | Static tasks, independent stacks, explicit yield, and time-only SysTick |

Implementation details, build instructions, and debugger exercises belong in
the milestone documents.

## Roadmap

Proposed next milestones:

1. Fixed-priority preemptive scheduling.
2. Blocking, sleep/wakeup, and timeouts.
3. Synchronization and inter-task communication.
4. Robustness, memory protection, and selected Cortex-M capabilities.

Only milestone 1 is implemented. Each future milestone will be designed and
agreed before implementation.

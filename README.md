# SY-RTOS

A small RTOS built from scratch to learn Cortex-M fundamentals.
Current target: **STM32F746G-DISCO (Cortex-M7)** with **C, IAR, and ST-LINK/SWD**.
This is a learning project, not a production-ready RTOS.

## Milestones

| Milestone | Status | Focus |
| --- | --- | --- |
| [1: Cooperative task switching](docs/milestone-1.md) | Complete | Static tasks, independent stacks, explicit yield, and time-only SysTick |
| [2: Fixed-priority preemption](docs/milestone-2.md) | Complete | Priorities, equal-priority time slicing, delay/wakeup, and idle |
| [3: Core synchronization](docs/milestone-3.md) | 3A implemented; 3B complete; 3C locally verified | Semaphores, mutexes and priority inheritance, event flags and ISR signaling |

Implementation details, build instructions, and debugger exercises belong in
the milestone documents.

## Roadmap

Proposed later topics:

- Message passing with bounded queues.
- Robustness, memory protection, and selected Cortex-M capabilities.

Milestones 1 and 2 remain on `milestone1` and `milestone2`.
Milestone 3 checkpoints are on `milestone3A`, `milestone3B`, and `milestone3C`.
Later milestones require a separate design agreement.

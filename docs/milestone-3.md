# Milestone 3: core RTOS synchronization

**Target:** the same STM32F746G-DISCO, C/IAR toolchain, and ST-LINK/SWD.
**Branch:** `milestone3`, based on the completed `milestone2` checkpoint
`8bdf455`.

**Status:** the user approved the milestone target below. Implementation has
not started. Agree each checkpoint's detailed contract before coding it, then
finish its walkthrough, debugger exercise, and verification before moving on.
Target approval is not blanket approval to implement all three checkpoints.

## 1. Learning goal and scope

Move from tasks that wait only for time to tasks that coordinate through
signals, shared resources, and event conditions.

Cover the common synchronization mechanisms thoroughly, while keeping their
purposes distinct:

| Mechanism | Purpose |
| --- | --- |
| Critical section | Protect a short operation from interrupt-driven interference; never block inside it |
| Binary/counting semaphore | Consume or supply a token; no resource ownership |
| Mutex | Protect a shared resource with ownership and priority inheritance |
| Event flags | Wait for a combination of conditions represented by bits |

Included: immediate, finite-timeout, and indefinite waits; normal and recursive
mutexes; priority inheritance; and bounded, nonblocking ISR signaling.

Excluded: message payload queues, general deadlock detection,
barriers/condition variables, SMP/spinlocks, heap allocation, FPU support,
and MPU isolation. Explain races, deadlock, and interrupt restrictions alongside
the implemented mechanisms; breadth of explanation does not require adding
every synchronization primitive.

## 2. Checkpoint 3A: waiting foundation and semaphores

- Distinguish delay-blocked tasks from tasks waiting for a synchronization
  condition. A SysTick must not complete an indefinite event wait.
- Support immediate attempts, finite timeouts, and indefinite waits.
- Implement statically initialized binary and counting semaphores.
- Wake the highest-priority waiter first, with FIFO ordering for equal priorities.
- Make checking availability and entering a wait atomic with respect to signaling.
- Make signal and timeout completion mutually exclusive, including removal from
  the waiters, so a task cannot consume a token twice or remain on a stale wait.
- Retain the existing scheduler/PendSV separation for priority-driven handoff.

Before coding, agree the semaphore interface, object lifetime, initial/maximum
counts, overflow behavior, result values, timeout representation, and waiter
ordering. Semaphore operations are task-only here; ISR signaling arrives in 3C.

Acceptance:

- A signal before a wait is retained, within the semaphore's count limit.
- An empty semaphore blocks its waiter without polling.
- A signal wakes exactly one waiter; priority and FIFO tie-breaking are observable.
- Binary/counting limits prevent silent overflow and underflow.
- Timeout and signal races produce exactly one completion and the correct count.
- Finite deadlines work across tick rollover; indefinite waits survive ticks.
- A newly ready higher-priority waiter can preempt its signaling task.

## 3. Checkpoint 3B: mutexes and priority inheritance

- Add normal and recursive mutexes with ownership and owner-only unlock.
- Demonstrate priority inversion and how priority inheritance addresses it.
- Separate a task's assigned priority from its effective scheduling priority.
- Propagate donation through waiting chains and account for multiple held mutexes.
- Restore effective priorities correctly after unlock or waiter timeout.

Before coding, agree lock/unlock results, recursive locking limits, self-lock
behavior, transfer of ownership, and the donation/restoration rules.
Mutex operations remain task-only. Priority inheritance is not deadlock
prevention; explain lock ordering rather than promising general deadlock detection.

Acceptance:

- Mutual exclusion holds under preemption; invalid ownership is reported.
- Recursive acquisition requires matching releases before another owner can enter.
- A low-priority owner inherits a waiting high-priority task's priority, allowing
  it to run ahead of unrelated medium-priority work.
- Donation and restoration remain correct with multiple mutexes, nested waiting
  chains, and timed-out waiters.
- Scheduling uses effective priorities without breaking equal-priority fairness.

## 4. Checkpoint 3C: event flags and ISR signaling

- Add waits for any or all requested event bits, with explicit clear behavior.
- Add nonblocking ISR-safe semaphore give and event-flag set operations.
- Keep blocking waits and mutex operations restricted to tasks.
- Request rescheduling from signaling; leave CPU context transfer to PendSV.

Before coding, agree bit/clear semantics, simultaneous waiter behavior, allowed
interrupt contexts, bounded interrupt work, and rescheduling rules.

Acceptance:

- Any/all waits and clear behavior match the agreed contract.
- Signals arriving before a wait, during wait setup, or near timeout are handled
  without lost wakeups or duplicate completion.
- ISR signaling can wake eligible tasks without blocking or switching context
  inside the ISR.

## 5. Invariants, validation, and learning exercises

Preserve [milestone 2](milestone-2.md) delay semantics, strict numeric priority,
peer fairness, idle handoff, read-only scheduling prechecks, and interrupt-mask
restoration. Keep the READY/BLOCKED model; record why a task waits rather than
letting every BLOCKED task be treated as a delay.

Keep the [milestone 1](milestone-1.md) stack/context requirements and the
protected first-task startup. No new context-switch mechanism is needed.

For each checkpoint, provide a small application experiment, architecture
walkthrough, and debugger exercise. Use focused checks that exercise the
primitive's actual behavior and the IAR Debug build. Preserve task locals,
registers, and PSP across both event wakeups and timeouts.

Record build, off-board, emitted-instruction, and physical-board evidence
separately. Firmware download and physical debugging remain user-owned.

**Next step:** agree checkpoint 3A's detailed contract. No milestone 3 behavior
has been implemented or verified yet.

# Milestone 3: core RTOS synchronization

**Target:** the same STM32F746G-DISCO, C/IAR toolchain, and ST-LINK/SWD.
**Branch:** `milestone3`, based on the completed `milestone2` checkpoint
`8bdf455`.

**Status:** checkpoint 3A's contract was approved and its implementation has
passed the IAR Debug build and focused off-board checks. The walkthrough and
debugger exercises below are ready; physical-board verification and checkpoint
acceptance remain pending. Checkpoints 3B and 3C are not implemented. Agree each
checkpoint's detailed contract before coding it, then finish its walkthrough,
debugger exercise, and verification before moving on.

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

The detailed contract below was approved before implementation. Semaphore
operations are task-only here; ISR signaling arrives in 3C.

Acceptance:

- A signal before a wait is retained, within the semaphore's count limit.
- An empty semaphore blocks its waiter without polling.
- A signal wakes exactly one waiter; priority and FIFO tie-breaking are observable.
- Binary/counting limits prevent silent overflow and underflow.
- Timeout and signal races produce exactly one completion and the correct count.
- Finite deadlines work across tick rollover; indefinite waits survive ticks.
- A newly ready higher-priority waiter can preempt its signaling task.

### 3A API contract

The API is in [os.h](../kernel/os.h); implementation is in
[os.c](../kernel/os.c). Objects are statically allocated and caller-owned:

```c
static OsSemaphore binary = OS_SEMAPHORE_INITIALIZER(0U, 1U);
static OsSemaphore tokens = OS_SEMAPHORE_INITIALIZER(2U, 4U);
```

Alternatively, initialize an unused object with
`os_semaphore_init(&object, initial, maximum)` before tasks use it, including
before `os_start`. Maximum must be nonzero and initial must be at most maximum;
maximum 1 defines a binary semaphore. Both counts are `uint32_t`.
Static initializer arguments must obey the same limits. Keep the object alive
for every operation and wait. No destruction API is provided; do not copy,
reinitialize, or edit an object while in use. Its fields are kernel-owned,
although visible for debugger inspection.

| Call | Contract |
| --- | --- |
| `os_semaphore_take(&object, 0U)` | Consume an available token immediately; otherwise return `OS_TIMEOUT` without blocking |
| `os_semaphore_take(&object, timeout_ms)` | Consume immediately if available; otherwise block for 1 through `OS_WAIT_MAX_MS` (0x7FFFFFFF) tick milliseconds |
| `os_semaphore_take(&object, OS_WAIT_FOREVER)` | Consume immediately if available; otherwise wait without a deadline |
| `os_semaphore_give(&object)` | Complete one highest-priority wait, FIFO among ties; otherwise increment the stored count |

`OS_SUCCESS` means the operation completed. `OS_TIMEOUT` means an empty immediate
attempt or an expired finite wait. `OS_INVALID` reports invalid arguments,
interrupt context, a take/give outside an application task, or an attempt to
block with PRIMASK, BASEPRI, or FAULTMASK set. `OS_OVERFLOW` reports a give to a
full semaphore; its count is unchanged. Initialization is Thread-only but does
not require a running application task. All results must be checked by callers.
Valid initialized objects are required; this is not arbitrary-pointer validation.

Finite timeouts use the existing 1 ms tick and unsigned half-range deadline
comparison. They measure tick deadlines, not a guaranteed minimum wall-clock
interval. Values 0x80000000 through 0xFFFFFFFE are rejected; 0xFFFFFFFF is the
named indefinite wait. Indefinite waits ignore `wake_tick`, including at rollover.

A given token goes directly to a waiting task: it does not increment `count`
and cannot be stolen by another immediate taker before the waiter resumes.
If timeout wins first, the waiter is removed and a subsequent give goes to the
next waiter or is retained in the count. If give wins first, a later tick cannot
complete the same wait again. The winner is the first completion processed under
PRIMASK; an unprocessed tick is not a separately enforced wall-clock deadline.

Immediate operations may run inside an already masked task critical section;
they restore its incoming PRIMASK. A give's requested handoff waits until the
caller unmasks interrupts. A blocking take must never be made in such a section.
ISR calls return `OS_INVALID` even when a token is available.

### 3A architecture walkthrough

The TCB keeps READY/BLOCKED and adds a wait reason (`NONE`, `DELAY`, or
`SEMAPHORE`), a finite-wait flag, the semaphore pointer, a linked-list pointer,
and a completion result. `saved_sp` remains the first field; assembly does not
need to know the new TCB size or field offsets.

1. **Take:** mask interrupts, check the count, and either consume a token or
   record the wait and mark the task BLOCKED in the same critical section.
   This closes the gap between observing an empty object and joining its waiters.
2. **Wait ordering:** each semaphore has a singly linked list sorted by numeric
   priority. Insertion goes after existing equal-priority waiters. This ordering
   is independent of the scheduler's rotating ready-task array.
3. **Suspend:** request PendSV and restore PRIMASK. The call's local TCB pointer
   stays on that task's saved context; an ISB precedes reading its completion
   result on resumption. There is no polling loop in the blocking API.
4. **Give:** under PRIMASK, remove the head waiter, record success, clear its wait
   metadata, and mark it READY. The existing read-only precheck requests PendSV
   when the scheduler would choose another task.
5. **Tick:** under PRIMASK, wake delay tasks as before, expire finite semaphore
   waits through the same completion helper, and leave indefinite waits blocked.
   Timeout removal works even in the middle of a wait list.
6. **Resume:** unchanged PendSV saves/restores R4-R11 and PSP; hardware restores
   the exception frame. The original take returns its recorded result.

Critical sections never wait. List work is bounded by `OS_MAX_TASKS`; timeout
processing can scan lists as well as tasks. This is a small static learning
kernel, not a constant-time interrupt-latency claim. Existing delay semantics,
numeric priorities, peer rotation, idle fallback, and protected SVC startup
remain in place.

### 3A application experiment

[main.c](../src/main.c) intentionally replaces the M2 polling/startup-hold demo
with three tasks sharing a counting semaphore (`signals`, initially 1, maximum 2):

| Task | Priority | Behavior |
| --- | --- | --- |
| `rgb` | 0 | Wait indefinitely; cycle RGB only on successful acquisition |
| `led2` | 0 | Wait up to 200 ms; toggle LED2 on success and count timeouts |
| `producer` | 1 | Delay 600 ms, toggle LED3, and give two tokens separately |

The initial token lets RGB cycle once before the first producer signal. After
both consumers block and the producer delays, idle runs. Each production burst
should serve both equal-priority consumers in wait-list order. A consumer can
preempt the producer between its two gives and rejoin at the back of its peers.
Timeout processing at a burst boundary can affect which waiter was enqueued
first; inspect the list rather than infer FIFO solely from LED timing.

Watch `rgb_arguments.acquired`, `rgb_arguments.timed_out`,
`led2_arguments.acquired`, `led2_arguments.timed_out`, and `demo_error`.
RGB's timeout counter must remain zero; LED2's should increase between bursts.
Unexpected API errors are retained in `demo_error` and the failing task stops
normal work in a delayed loop. These observations are expected behavior, not
recorded physical-board results.

### 3A debugger exercises

Build/download Debug using the user-owned IAR/ST-LINK workflow. Do not invoke
semaphore APIs from debugger expressions while stopped in an ISR.

1. Break in `consumer_task` and `os_semaphore_take`. Observe the initial token
   consumed once, then `count == 0`. Before PRIMASK restoration on the blocking
   path, inspect BLOCKED, `wait_reason`, `wait_finite`, and `signals.waiters`.
2. Run to the idle task while the producer is delayed. Observe SysTick leaving
   RGB blocked across LED2 timeouts, while the producer still wakes by its delay.
3. Break in `complete_semaphore_wait`, conditional on the task's name or address.
   Compare the success path from give with `OS_TIMEOUT` from SysTick. Each clears
   the semaphore/list pointers exactly once and leaves a READY task.
4. At a producer give, record the wait-list head and the producer's local `token`.
   Run to PendSV and then the consumer's return from take. Verify the head got
   success, count stayed zero, and the producer resumes with its loop state intact.
   Equal-priority FIFO is enqueue order, not task registration order.
5. Record the consumer's local `arguments` pointer, R4-R11, and PSP before its
   blocking take. At the matching resumed instruction compare them on both a
   signal wakeup and a timeout. Handler mode uses MSP; match the task and exact
   instruction rather than comparing PSP at different call depths. Use hardware
   breakpoints/Go to avoid claiming tick timing from instruction stepping.
6. For priority ordering, in a separate experiment build change `led2` to
   priority 1 and the producer to priority 2. With both consumers queued, RGB
   must receive the first token even if LED2 joined first. Restore the default
   priorities afterward. This is a test variation, not a runtime priority API.

The host checks below cover binary/counting limits, both serialized deadline
race orders, rollover, and multi-waiter removal without requiring live edits to
kernel-owned objects on the board.

### 3A validation evidence and reproduction

- **IAR Debug build:** passed with zero errors and warnings, Cortex-M7/FPU=None.
  The linked image reports 3,556 bytes code, 128 bytes readonly data, and 13,857
  bytes readwrite data. Output: `iar\Debug\Exe\SY-RTOS.out`.
- **Off-board:** [semaphore_test.c](../tests/semaphore_test.c) compiles the actual
  kernel C with [mock CMSIS](../tests/cmsis/stm32f7xx.h). All assertion groups
  passed under MSVC C11 `/Od` and `/O2`, `/W4 /WX`: retained tokens and limits,
  invalid contexts/masks, finite/indefinite rollover, maximum finite timeout,
  signal-first/timeout-first completion, priority/FIFO, middle-waiter timeout
  removal, existing delay rollover, peer fairness, and read-only prechecks.
  A synchronous suspension hook runs other-task/tick scripts; it does not
  simulate exception frames, physical interrupt arrival, or CPU registers.
- **Emitted instructions:** inspected the linked image. Take/give and SysTick
  mask/restore PRIMASK; the blocking take restores it and executes ISB before
  loading its result from the original TCB. SVC still installs PSP before
  clearing BASEPRI. PendSV still saves/restores R4-R11 and updates PSP using
  the offset-zero `saved_sp`. These are inspection results, not CPU execution.
- **Physical board:** not downloaded, reset, or debugged by the agent. LED
  behavior, real preemption, register/PSP retention, and checkpoint acceptance
  are still pending user verification.

From the repository root:

```powershell
& 'C:\Program Files\IAR Systems\Embedded Workbench 9.1\common\bin\IarBuild.exe' `
    '.\iar\SY-RTOS.ewp' -build Debug -log all
```

For off-board checks, use an x64 Native Tools Command Prompt for Visual Studio
at the repository root (repeat with `/O2` instead of `/Od`):

```batch
cl /nologo /std:c11 /W4 /WX /Od /Itests\cmsis tests\semaphore_test.c /Fo"%TEMP%\sy-rtos-semaphore-test.obj" /Fe"%TEMP%\sy-rtos-semaphore-test.exe"
"%TEMP%\sy-rtos-semaphore-test.exe"
```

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

**Next step:** walk through and verify 3A on the board, then agree checkpoint
acceptance before discussing 3B's detailed contract.

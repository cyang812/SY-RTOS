# Milestone 3: core RTOS synchronization

**Target:** the same STM32F746G-DISCO, C/IAR toolchain, and ST-LINK/SWD.
**Branches:** `milestone3A` for semaphores; `milestone3B` for mutexes, based on
the merged 3A checkpoint `cec1432`.

**Status:** 3B is complete and accepted by the user. 3A and 3B passed IAR Debug
builds and focused off-board checks; physical-board results are not recorded.
3C is not implemented and requires a separate scope agreement.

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

The 3A TCB keeps READY/BLOCKED and adds a wait reason (`NONE`, `DELAY`, or
`SEMAPHORE`), a finite-wait flag, the semaphore pointer, a linked-list pointer,
and a completion result. `saved_sp` remains the first field; assembly does not
need to know the new TCB size or field offsets.

1. **Take:** mask interrupts, check the count, and either consume a token or
   record the wait and mark the task BLOCKED in the same critical section.
   This closes the gap between observing an empty object and joining its waiters.
2. **Wait ordering:** 3A sorted its singly linked list by numeric priority,
   inserting after equal-priority peers. In 3B, enqueue order is retained and
   signaling scans for the highest effective priority, keeping FIFO ties even
   after donation changes. This is independent of the rotating ready-task array.
3. **Suspend:** request PendSV and restore PRIMASK. The call's local TCB pointer
   stays on that task's saved context; an ISB precedes reading its completion
   result on resumption. There is no polling loop in the blocking API.
4. **Give:** under PRIMASK, remove the selected waiter, record success, clear its wait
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

The original 3A experiment (not the current [main.c](../src/main.c)) replaced the M2 polling/startup-hold demo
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

**Goal:** protect a shared resource, and let its owner finish when a
higher-priority task needs it. The approved 3B scope is complete and accepted.

### 3B essentials

- **Ownership:** unlike a semaphore, a mutex records an owner; only that owner
  can unlock. Recursive locking lets the owner lock again, with matching
  unlocks. Normal and recursive mutexes both inherit.
- **Inheritance:** a blocked waiter donates its effective priority to the owner.
  The scheduler chooses the highest-effective-priority **READY** task; donation
  does not wake a blocked owner. Assigned priority stays unchanged.
- **Handoff:** final unlock assigns ownership to the selected waiter before
  making it READY. Its original lock call resumes with `OS_SUCCESS`; it does
  not compete for the mutex again.
- **Timeout:** limits waiting to acquire, not how long the owner may hold it.
  Expiry removes the waiter and its donation, returning `OS_TIMEOUT`; the owner
  keeps the mutex. Inheritance is not deadlock prevention.

### 3B application and debugger exercise

[main.c](../src/main.c) uses two start semaphores so High and Medium begin each
round only after Low owns `shared_mutex`. The semaphores signal; the mutex
protects the shared data.

| Task | Base priority | Each round |
| --- | --- | --- |
| High | 0 | Wait for start; delay 100 ms; lock (500 ms timeout); read; LED2; unlock |
| Medium | 1 | Wait for start; delay 150 ms; busy-wait 300 ms; RGB |
| Low | 2 | Lock; signal starts; busy-wait 200 ms; LED3; unlock; delay 2000 ms |

![Two rounds with priority inheritance, including Low's state](images/mutex-scheduling.svg)

**Easy to miss:** unlock restores Low to priority 2. Low stays READY while
Medium runs, so its 2000 ms delay starts at about 500 ms, not 200 ms.
Round two therefore starts around 2500 ms. The upper panel shows both full
rounds, including idle; the lower panel expands the first 500 ms.

Times are predictions, not board measurements. Busy waits count elapsed ticks,
including preemption; brief task/interrupt overhead is omitted. Debugger stops
invalidate timing comparisons.

Three debugger checks:

1. When High blocks, inspect `shared_mutex.owner`, High's `wait_mutex`, and
   Low's assigned/effective priorities: **2/0**. READY Medium must not preempt Low.
2. At final unlock, before interrupts are restored, High already owns the mutex
   at depth 1; Low is back to 2. High resumes its original lock call.
3. Run freely, then inspect `high_wait_ms` (about 100), `high_timed_out` (0),
   and `demo_error` (`OS_SUCCESS`). Low makes `shared_value` odd during work,
   then even before unlock; High checks it is even. LEDs show task activity.

<details>
<summary>API and implementation reference</summary>

```c
static OsMutex resource = OS_MUTEX_INITIALIZER;
static OsMutex recursive = OS_RECURSIVE_MUTEX_INITIALIZER;
```

Or initialize with `os_mutex_init` and `OS_MUTEX_NORMAL`/`OS_MUTEX_RECURSIVE`,
including before startup. Storage is caller-owned and must outlive all waits;
fields are kernel-owned. Do not copy or reinitialize a mutex in use.

| Operation | Result |
| --- | --- |
| Lock free mutex | `OS_SUCCESS`, ownership at depth 1 |
| Other owner, timeout 0 | `OS_TIMEOUT`, no wait or donation |
| Other owner, finite/forever wait | Block and donate; success on handoff or timeout on expiry |
| Normal self-lock | `OS_INVALID` |
| Recursive self-lock | Increment depth; `OS_OVERFLOW` at `UINT32_MAX`, unchanged |
| Non-owner/free unlock | `OS_INVALID`, unchanged |
| Recursive unlock above depth 1 | Decrement depth; retain ownership and donation |
| Final unlock | Highest-effective-priority waiter, FIFO ties, becomes owner at depth 1; otherwise free |

Calls are Thread-only; lock/unlock require a running non-idle READY task.
Check every result. Null objects, invalid types, and invalid timeout ranges
return `OS_INVALID`; valid initialized objects are required.

Timeouts and masking follow [3A's contract](#3a-api-contract): immediate 0,
finite 1 through `OS_WAIT_MAX_MS`, or `OS_WAIT_FOREVER`. Blocking requires
PRIMASK/BASEPRI/FAULTMASK clear; immediate operations preserve incoming PRIMASK.
Wait setup, timeout, and handoff are serialized under PRIMASK: first completion
wins, and a pending handoff waits for unmasking.

Finite timeouts stop at `0x7FFFFFFF` ms so unsigned deadline comparisons work
across tick rollover. `0xFFFFFFFF` means no deadline, not a huge finite wait.

- `recompute_priorities()` resets to assigned priorities, then propagates
  waiter-to-owner donations. This handles chains and several held mutexes,
  withdrawing only donations that ended. Resetting avoids stale circular
  donations. Cost is $O(N^2)$, not constant interrupt latency.
- Wait lists retain enqueue order; selection scans effective priority,
  preserving FIFO ties even after donation changes. Read-only scheduler
  prechecks do not consume a turn.
- 3A's wait completion and context suspension are reused. TCB `wait_mutex`
  and `OS_WAIT_MUTEX` identify mutex waits; `saved_sp` stays first.
  SVC/PendSV frames and assembly are unchanged.

**Limits:** no ISR mutexes, destruction/owner recovery, task deletion, priority
ceilings, or deadlock detection. Inheritance cannot bound an owner's work or
rescue an owner that never unlocks. Avoid sleeping while holding a mutex.

Optional experiments (restore the demo afterward):

- Set High's timeout to 50 ms: it times out and withdraws donation; Low remains
  owner. Restore 500 ms.
- Use a recursive initializer and two Low locks/unlocks: the first unlock
  must leave High blocked and Low boosted.

</details>

### 3B verification evidence

- **IAR Debug:** kernel/demo build passed with 0 errors and 0 warnings.
- **Off-board:** local
  [semaphore_test.c](../tests/semaphore_test.c), MSVC C11 `/W4 /WX`, `/Od` and
  `/O2`, passed ownership/recursion, priority/FIFO handoff, chained donations
  and withdrawal, deadlines/completion races, masks, and scheduler/semaphore
  regressions. These are C-model checks, not CPU exception/interrupt simulation.
- **Emitted instructions (previous kernel inspection):** confirmed PRIMASK
  preservation, ownership/result before READY, and resumed result loading.
  This is code-generation evidence, not execution or timing measurement.
- **Physical board:** no results recorded. No flashing, reset, or debugging
  performed by the agent.

Build and local-test commands are in [3A validation](#3a-validation-evidence-and-reproduction).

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

**Checkpoint:** 3B complete and accepted. 3C (event flags and ISR signaling)
remains planned; agree its scope before implementation.

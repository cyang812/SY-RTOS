# Semaphore class notes

Key reminders from our conversation. Implementation: [os.c](../kernel/os.c),
[os.h](../kernel/os.h), and [PendSV assembly](../kernel/os_port_iar.s).

## 1. Tokens: count is stock, not timing

- One give supplies one token. One successful take consumes one token.
- Give with a waiter grants directly to that task; `count` does not increase.
- Give without a waiter increases `count`; giving when full returns `OS_OVERFLOW`.
- Maximum 1 means binary; larger maximum means counting. Neither is a mutex.
- A 200 ms take timeout means "wait up to this tick deadline if empty," not
  "delay 200 ms every call." Available tokens are taken immediately.
- Two gives do not guarantee two different consumers receive them.
- LED toggle is not LED-on: an extra startup token can change toggle parity.

## 2. Why the struct is in the header

```c
typedef struct {
    uint32_t count;
    uint32_t max_count;
    struct OsTaskControlBlock *waiters;
} OsSemaphore;

static OsSemaphore signals = {0U, 1U, NULL};
```

- Braces initialize members **in declaration order**: count, maximum, head.
- The full definition lets callers allocate storage with the right size and
  alignment, and initialize members. It is not only for size calculation.
- `struct OsTaskControlBlock;` is a forward declaration: a pointer is allowed
  without exposing the TCB layout.
- Visible fields are still kernel-owned after initialization; do not edit them.
- Init validates **new arguments**. `semaphore_valid()` checks **existing fields**,
  so it cannot replace init's checks on an uninitialized object.

## 3. Thread mode and interrupt masking

- `__get_IPSR() == 0` means **Thread mode**, not interrupt-handler mode.
- All semaphore init/take/give calls are Thread-only in our implementation.
  Init can run before OS startup; take/give need a running non-idle task.
- `__get_PRIMASK()` saves the caller's interrupt-mask state.
  Disabling interrupts protects the count and queue together.
- `__set_PRIMASK(primask)` **restores** that state; it does not always enable
  interrupts. PRIMASK masks SysTick/PendSV, but not NMI/HardFault.
- Blocking is rejected if the caller already has PRIMASK, BASEPRI, or FAULTMASK
  set. An immediate operation can still succeed without blocking.
- `volatile wait_result` is not a lock; the masked critical section serializes
  completion on this single core.

## 4. Queue and TCB: who waits, and why it wakes

| Field | Reminder |
| --- | --- |
| `semaphore->waiters` | Head of this semaphore's waiting list |
| `task->wait_next` | Next waiter; the TCB itself is the list node |
| `task->wait_semaphore` | Lets the timeout path find the right semaphore |
| `task->wake_tick`, `wait_finite` | Finite deadline, or wait forever |
| `task->wait_reason`, `state` | Semaphore wait and BLOCKED status |
| `task->wait_result` | Outcome the original take returns after resumption |

Smaller priority number wins. In 3A, insertion sorted the list by priority,
placing a new waiter after equal-priority peers. In 3B, the list retains
**enqueue order** and give scans for the lowest **effective** priority number;
the first equal-priority match wins. This preserves FIFO even when mutex
donation changes a queued task's priority. FIFO is not creation order or strict
alternation. Timeout and retry put the task into the queue again.

```c
/* link addresses the head or a predecessor's wait_next slot. */
task->wait_next = *link;
*link = task;
```

The semaphore queue chooses **who gets a token**. The separate scheduler task
array chooses **which READY task gets CPU time**. READY is not "running now."

## 5. The two wakeup paths: same cleanup, different result

```mermaid
flowchart TD
    A[Take: empty, blocking allowed] --> B[Record wait; enqueue; mark BLOCKED]
    B --> C[Pend switch; unmask; task suspends]
    C --> D[Give selects this waiter]
    C --> E[SysTick detects its deadline]
    D --> F[Complete wait: OS_SUCCESS]
    E --> G[Complete wait: OS_TIMEOUT]
    F --> H[Unlink; clear wait metadata; store result; mark READY]
    G --> H
    H --> I[Scheduler eventually selects task]
    I --> J[Resume original take; return wait_result]
```

| Question | Token granted | Timeout |
| --- | --- | --- |
| Who completes the wait? | Give | SysTick |
| `wait_result` | `OS_SUCCESS` | `OS_TIMEOUT` |
| Token received? | Yes, directly reserved for this task | No |
| Stored count changed? | No | No |
| Queue membership afterward? | Removed | Removed |
| Task state afterward? | READY | READY |

**`complete_semaphore_wait()` records the result, not the scheduler.** It removes
the task, clears wait metadata, writes the result, then makes it READY.
The initial `OS_TIMEOUT` value set before blocking is only a default.

Two easy-to-forget points:

- Direct success already grants the token. The resumed task does not take or
  decrement again; another task cannot steal that grant before it runs.
- First serialized completion wins. Give first prevents that wait timing out;
  timeout first removes it, so a later give serves someone else or stores a token.

## 6. PendSV postpones the return; it does not delete it

```c
request_context_switch();  /* PendSV pending; currently still masked. */
__set_PRIMASK(primask);    /* Unmask on the blocking path. */
__ISB();                  /* Synchronize execution, not trigger PendSV. */
return task->wait_result;  /* Continue here when this task resumes. */
```

- Requesting a switch is not switching immediately while PRIMASK blocks PendSV.
- After unmasking, PendSV can run. ISB itself does not trigger the exception;
  the exact interrupted instruction is not guaranteed to match a C source line.
- Saved registers, PC, and stack preserve the **existing function call**.
  Resumption continues it, rather than restarting the task or take.
- The local `task` still refers to the original TCB, even though
  `os_current_task` changed while another task ran.

For the consumer loop saved on `milestone3A` (the current
[main.c](../src/main.c) now demonstrates mutex inheritance):

**Resume take -> return result -> handle success/timeout -> finish iteration ->
call take again.** The 3A experiment toggles the LED on success and retries
without a success delay. Blocking did not skip the return or jump straight to
the loop.

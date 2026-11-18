---
name: draw-rtos-schedule
description: Draw code-grounded RTOS CPU timelines when explaining scheduling, synchronization wakeups, or priority inversion. Compare enabled and hypothetical behavior when requested.
---

# RTOS scheduling pictures

1. Read the current task functions and relevant kernel helpers. Extract assigned
   priorities, initial signals/ownership, delay deadlines, lock timeouts, and
   whether work measures CPU time or elapsed time. Done when every plotted event
   has a code source or an explicit assumption.
2. Build an event table before drawing: time, executing task, other task states,
   mutex owner, effective priorities, and switch trigger. Use actual readiness
   and selection policy; distinguish SysTick/request, scheduler selection, and
   PendSV context transfer. Done when ownership and task eligibility agree at
   every transition, including return after handoff or timeout.
3. Draw one CPU lane plus relevant task-state lanes, using a shared linear time
   axis. Separate RUNNING, READY, and BLOCKED (with wait reason). Show brief
   execution as event markers if its duration is omitted. Focus on one lesson:
   short bar labels, one legend, and only the annotations needed to explain it.
   For a comparison, align panels and label the hypothetical behavior explicitly.
4. Save a deterministic SVG under `docs/images/` as the authoritative picture.
   Use explicit coordinates and readable labels. Call an image-generation tool
   only when the user explicitly requests a generated image; provide abstract
   events rather than repository source or credentials. Check its labels and
   scale before treating it as evidence; correct inaccuracies in the SVG.
5. Link the picture from the relevant milestone guide and return its workspace
   link. Verify SVG syntax, event positions, interval lengths, and labels against
   the event table. Done when the saved picture is readable and every plotted
   transition matches the table.

## Timing and interpretation

- Label analytical timings as predictions; label measured timings with their
  measurement source. State the time origin and omitted interrupt/task overhead.
- Derive deadlines from when each wait starts. Elapsed-time busy waits include
  preemption; a resumed task may already have passed its deadline.
- Follow the releasing task after unlock: restored priority can let another
  task run before the releaser reaches its next delay. Derive the next round
  from that actual delay call.
- For repeated rounds separated by long idle gaps, show a full linear overview
  above one expanded round. Label each panel's time range and explain which
  waits make the CPU idle; reuse the detailed pattern rather than repeating it.
- A blocked high-priority task does not prevent a ready low-priority task from
  running. Distinguish priority inversion, starvation, and circular-wait deadlock.
- Keep the skill generic: obtain current task names and timings from code each
  time. A learning diagram does not require changing firmware or flashing.

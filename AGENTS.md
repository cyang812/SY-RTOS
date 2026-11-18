# SY-RTOS agent guidance

## Learning workflow

- Before implementing a new milestone, agree its goal, included mechanisms,
  exclusions, and observable acceptance criteria with the user.
- Implement only the approved scope. Finish with a walkthrough, a debugger
  exercise, and verification evidence; wait for explicit approval before
  introducing the next mechanism.
- Prefer small, inspectable C and only the necessary IAR-compatible assembly.
  Own the kernel logic; reuse vendor startup, CMSIS, and working board support.
- Keep demos, notes, and pictures focused on the few fundamentals being learned.
  Put API and implementation reference details off the main reading path.
- Keep application experiments distinct from kernel mechanisms. Preserve the
  user's experiments and edits unless the requested change requires adapting them.
- Explain scheduling triggers (when), selection policy (which task), and context
  transfer (how) separately. Distinguish CPU hardware behavior from software work.
- For scheduling pictures, follow the [RTOS timeline skill](.github/skills/draw-rtos-schedule/SKILL.md).

## Technical references and invariants

- Before changing task frames, SVC, or PendSV, read the frame and handler
  walkthrough in [milestone 1](docs/milestone-1.md) and the first-task startup
  section in [milestone 2](docs/milestone-2.md).
- Before changing scheduling, delays, or critical sections, read the scheduling
  contract and architecture in [milestone 2](docs/milestone-2.md). Check peer
  fairness across priority interruptions, blocked-task eligibility, idle handoff,
  read-only request prechecks, and interrupt-mask restoration.
- Before changing board startup, read the startup-fault limitations in
  [milestone 1](docs/milestone-1.md). Preserve established stack, cache, integer-only,
  and internal-memory invariants unless an approved milestone replaces them.
- Before changing vendor support, read [vendor provenance](vendor/README.md);
  preserve the upstream sources, licenses, and the separation from kernel code.
- Keep file-local data and helpers `static`. Retain external linkage for public
  interfaces and symbols referenced by the vector table or assembly port.

## Verification

- For firmware changes, run the applicable guide's IAR Debug build. Check the
  documented installation and local environment before declaring a tool missing;
  absence from PATH alone is not sufficient evidence.
- Use the smallest check that exercises the changed behavior. For bug fixes,
  verify the reported failure, not merely a successful build or blinking LED.
- Report build, host-model, emitted-instruction, and physical-board results
  separately, with their limitations. Keep unperformed checks explicitly open.
- Prefer focused regression checks over extra infrastructure. Adding or restoring
  smoke-test suites or runtime diagnostic machinery requires user approval.
  Clean up temporary harnesses after validation.
- Firmware download, flashing, reset, and physical debugging are user-owned.
  Perform them only with explicit authorization.

## Documentation and Git

- Keep [README.md](README.md) short: overview, milestone status, and roadmap.
  Put architecture, build steps, experiments, and verification evidence in the
  relevant milestone guide; update it when behavior changes.
- Work on feature branches, preserving completed milestone checkpoints and
  unrelated user edits. Never commit directly to `main` or `master`.
- Commit or push only when requested. Use checkpoints before behavioral changes
  when requested, and describe any deliberately deferred issues accurately.

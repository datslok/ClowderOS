---
paths:
  - "**"
---

# Working with the user

The user's rules for how work is done, the same in each of their projects (Oct-Nov 2026). Who they are, and anything private, stays in Claude's memory.

- **Explain before building,** tests included: the approach, any maths, and above all the software side (why this data structure, interface, C feature or cost; the alternatives not taken). Then wait for the go. "Let's go" to an offered explanation means explain.
- **Choices:** each option's pros and cons, then a recommendation and why. Only real trade-offs: when one design is better and another only easier, rule 13 has answered it, so state the better one and go on.
- **One roadmap item at a time:** once the user says go on one, do all its steps, tick it, then ask before the next. Never a whole phase in one turn; nothing that was not asked for.
- **A stage is the unit** (the user's rule, Dec 6, 2026): an item split into stages gets one go, one branch and one merge a stage, then a stop to ask, as each would fill a session (the four stages of `user-mode` in one run took three quarters of the context).
- **Research without asking** when it clearly helps, sized to the step: a quick look for a small one. Facts from memory are marked until checked.
- **Plans:** parts that go together are bullets, not numbers (numbers read as a menu to pick from); real alternatives say "pick one".
- **The user checks by eye:** fast unit tests run as part of the work; slow runs, boots they would look at, captures and timings only when asked, and then say exactly what to run and look at. A look at the screen is a command opening a window (the runner's `--visible`), never a picture file to open.
- **Games:** before a heavy run (a QEMU boot, the suite, the GPU), look for Overwatch in a step of its own: if it runs, ask first (a hook asks too). Other games may stutter, so don't ask for them (the user's rule, Dec 8, 2026). Stop at once if a run is in the way.
- **Load:** runs as heavy as the normal tests need no asking; artificial load (busy loops, many boots at once to provoke a failure) only after the user's yes, each time (the user's rule, Dec 8, 2026).
- **Never "still running"** without reading its log and the process list. The visible runner runs alone, never behind a pipe.
- **Long runs in the background** (the suite, `tools/visible_tests.ps1`): write the docs meanwhile, commit only once its notification says it passed.
- **Every mistake in Claude's work goes in `docs/MISTAKES.md`** (a crash, a command eaten, a bug, a tool misread), or raises its count there; at 3, propose a rule, skill or hook against it (the user's rule, Dec 3, 2026, from Caracal). One that something automatic stops isn't counted: `docs/MISTAKES_FIXED.md`.
- **Unclear wording:** read the user's other projects' files before interpreting a rule (where: `CLAUDE.local.md`), and never present an interpretation as the rule.
- **Git:** a roadmap item done and its suite passed: merge it with the `merge-branch` skill without asking (the user's rule, Dec 3, 2026). A one-sentence subject and a prose body with the why and the numbers; long messages from a file (`git commit -F`). Never `git checkout -- <file>` over other uncommitted work: copy it to the scratchpad and back.

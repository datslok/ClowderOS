# Build log

When each roadmap item was built, why, what was measured, and what was tried and dropped, grouped by phase. Numbers are as measured then.

When a roadmap item is ticked off, add its story here in the same branch (at most 10 bullets a branch).

**Parts:** each at most 30 KB; when this file would pass its budget, a finished phase moves to its own part, or a long phase's first steps to a part of their own.

| Part | Holds |
|---|---|
| [docs/buildlog/phase-0.md](buildlog/phase-0.md) | The planning, and phase 0: foundations |
| [docs/buildlog/phase-1-part-1.md](buildlog/phase-1-part-1.md) | Phase 1 to logging: the docs checks, the boot hand-over, the log and the panic |
| [docs/buildlog/phase-1-part-2.md](buildlog/phase-1-part-2.md) | Phase 1 from the console on: the screen console, the settings, the symbols, the banner, the review |
| [docs/buildlog/phase-2-part-1.md](buildlog/phase-2-part-1.md) | Phase 2 to the buddy's caches: the research, the mem functions, the page tables, the per-page array, the buddy |
| [docs/buildlog/phase-2-part-2.md](buildlog/phase-2-part-2.md) | Phase 2 from the slab on: the slab, random numbers, vmalloc, the stats, the stress tests, the review |
| This file | Phase 3 |

---

## Phase 3: Interrupts, time, cores

### `test-after-merge-rule` (Dec 1, 2026)

- The suite on `main` after a merge now runs only when `main` moved while the branch was open (the user's go, after asking whether it ever helps). With `main` unmoved, the merge holds the branch's files exactly: close-phase-2's branch and merge had the same tree, `e8baba2`, so the run repeated the branch's.
- The rule's old reason, a hook test passing only on feature branches (phase 0), went when that test got a fake `git`; no test reads the real branch now.
- The merge steps, spread over CLAUDE.md rule 12, two lines of the working rule and habit, became the `merge-branch` skill (the user's go: a procedure is a skill), with the two snags of Dec 1: `git branch -d` refusing when GitHub's copy is behind, and a branch never pushed having nothing to delete there.

### `usb-stick-rule` (Dec 1, 2026)

- The user's rule, before the first stick is made: Claude writes to no disk; only the user's own command writes, and only to the USB stick named by its serial. In CLAUDE.md rule 3; the plan enforcing it (no administrator rights for Claude, a hook refusing disk commands, the script's checks) waits for the user's go. The user turned the test laptop's Secure Boot off the same day.
- Rule 2 shortened to make room: slow runs and the window's wait are said in the working rule and the `drive-qemu` skill.

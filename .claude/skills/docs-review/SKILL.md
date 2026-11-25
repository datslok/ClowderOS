---
name: docs-review
description: Use at the end of a roadmap phase, after a large feature, or when the user asks to review the docs.
---

# Docs review

Homes and budgets: `.claude/rules/docs.md`. Shrinking: `compact-docs` skill.

1. **Placement:** read every `CLAUDE.md`, `.claude/rules/*`, skill and `docs/INDEX.md`. Move each item to its narrowest home; merge duplicates into one with links to it.
2. **Truth:** check each rule and named file or function against the code; fix or delete what is stale (deletions listed for the user first). Start from `python -I tools/docs_check.py --report`: a date or measurement moves to the build log, a name the code lacks is fixed.
3. **Layout:** `docs/LAYOUT.md` matches the folders that exist; planned folders whose place changed are moved, with the reason in the build log.
4. **Roadmap:** as GameEngine's: the finished phase's heading gets `(done, <dates>)`, its ticked steps and substeps stay with their branch names, and its `**Milestone:**` line, at the phase's end, gets a ✔ (a note on what was built in brackets after it); the next phase gets `← current`.
5. **Architecture:** each file describes the code as it is now; history and measurements belong in `docs/BUILDLOG.md`. Split any file over its budget into narrower topics.
6. **Guide:** the finished phase's chapter in `docs/OS_GUIDE.md`, for a reader with a physics background.
7. **`README.md`:** status and requirements current, within its budget.
8. **Memory:** project rules out of Claude's memory (they live in `CLAUDE.md`, rules or skills); duplicates merged; stale entries deleted.
9. **Privacy:** no personal or machine-specific detail in any committed file (root `CLAUDE.md`, rule 1).
10. `python -I tools/docs_check.py` passes; the hook's vanished facts are each explained to the user.

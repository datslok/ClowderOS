---
name: new-session
description: Use when the user says "new session" (or "first a new session", "new session time"), or ends a session ("going to bed", "next time"). Makes it safe to clear the conversation.
---

# New session

The user is about to clear the conversation and start fresh. Make that safe, unasked:

1. **Git:** commit everything on its feature branch, never on `main` (CLAUDE.md rule 12); merge only what the user approved. Push every branch (unmerged ones with `-u`), then check `git status` and that each branch matches GitHub (`git ls-remote origin`).
2. **Running copies:** no QEMU left running (rule 2: `Get-Process qemu*`), nor `build/tests.exe`, a background build, a plant script or a suite run.
3. **Docs:** every decision of the user's is in `CLAUDE.md` or its doc, with its date; every finished branch has its `docs/BUILDLOG.md` entry; `ROADMAP.md` ticks what finished and lists what was planned; `python -I tools/docs_check.py` passes.
4. **START HERE memory:** rewrite Claude's progress memory note, not append to it: what's done, the current branch, what's next, any open question or offer the user hasn't answered. Only what the repo can't hold.
5. **Reply** as a short bulleted checklist: Git, running copies, docs, memory, and what the next session starts with ("say X and I'll pick up").

Commits are authored by the user only, never with AI attribution.

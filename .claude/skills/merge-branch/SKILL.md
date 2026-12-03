---
name: merge-branch
description: Use when a finished feature branch is to be merged into main (the user said yes to merging), to merge, test, push and delete it the same way each time.
---

# Merge a branch

CLAUDE.md rule 12 in short: one branch a feature, merged into `main` with `--no-ff`, pushed, then deleted. Commits are the user's only.

1. **No need to ask** (the user's rule, Dec 3, 2026): a finished roadmap item is merged as soon as it is finished, every step below without asking. Work that is not a roadmap item still waits for the user's yes.
2. **Finished means:** its suite run passed after its last change, every file committed, and its `ROADMAP.md` line and `docs/BUILDLOG.md` entry in.
3. **Merge:** `git checkout main` as its own call (why: `.claude/rules/tooling.md`, hooks), then `git merge --no-ff <branch> -m "Merge <branch>: <what it brings, one line>"`.
4. **Test on `main` only if it moved:** `git diff --quiet <branch> main` succeeding means the merge holds the branch's files exactly, so a run would repeat the branch's; skip it. Otherwise `make test` in the foreground, as a background suite's QEMU blocks the turn's end; a failure is fixed on a new branch, never by a commit on `main`.
5. **Push:** `git push origin main`.
6. **Delete locally:** `git branch -d <branch>`. It refuses when GitHub's copy of the branch is behind the local one; check `git branch --contains <branch>` lists `main`, then `git branch -D <branch>`.
7. **Delete on GitHub** only if it was pushed there (`git ls-remote --heads origin <branch>` prints it): `git push origin --delete <branch>`.
8. **Check:** `git status -sb` shows `main` level with GitHub's, nothing ahead, and `git ls-remote --heads origin` lists no merged branch.
9. **Reply** as a full report the user can scan (their wish, Dec 3, 2026), bold-led sections of short bullets:
   - one opening line: merged, pushed, deleted; whether the test ran on `main` and why;
   - **What it does** (plain words), **Surprises** (findings that changed the plan), **Tests** (counts, planted bugs caught);
   - **Left for later** (gaps, offers not on the roadmap), **Next** on `ROADMAP.md`, and what happens before building it.

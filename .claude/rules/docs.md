---
paths:
  - "**/*.md"
  - "docs/**"
---

# Where new information goes

Pick the narrowest home. One home per fact; elsewhere, link to it.

| Kind | Home | Read by Claude |
|---|---|---|
| A step, planned or done: one short line, its branch, the doc with its plan | `ROADMAP.md` | When looked up |
| How it works now | `docs/architecture/<system>.md`, its `Covers:` line naming its folders | When looked up, from `docs/INDEX.md` |
| Why, what was tried and measured (at most 10 bullets a branch) | `docs/BUILDLOG.md`; finished phases in its parts, `docs/buildlog/` | When looked up |
| Research and sources | `docs/research/<TOPIC>.md`, listed in `docs/INDEX.md` | When looked up |
| Learning the OS (prose, for a reader with a physics background) | a chapter in `docs/OS_GUIDE.md`, at the end of a phase | When looked up |
| What it is, status, requirements | `README.md` | When looked up |
| A rule for almost every task | root `CLAUDE.md` | Every session, in full |
| A rule for one folder | `src/<folder>/CLAUDE.md` | Only when files in that folder are touched |
| A rule across folders | `.claude/rules/<name>.md` with `paths:` | Only when matching files are touched |
| A procedure | `.claude/skills/<name>/SKILL.md` | Only when the skill is invoked |
| A mistake in Claude's work, and how often | `docs/MISTAKES.md`, its count raised when it happens again; once something automatic stops it, `docs/MISTAKES_FIXED.md`, uncounted | When looked up |
| A check a tool can make | a test or a hook, not a rule | Never needs reading: it fails loudly |
| Anything personal or machine-specific | `CLAUDE.local.md` or a git-ignored `*.local.*` file | Never committed |

- **Written for a reader:** README style, in the user's voice (where it is described: `CLAUDE.local.md`). Short paragraphs of one idea, headings, bullets with a bold lead-in, tables where data is tabular. In files Claude reads as rules, no paragraph past four sentences.
- **Linux's code by function,** never by file, in backticks (`do_mprotect_pkey`): the docs check reads a file name as a path of ours. Research files may name both.
- Dense: no history or dates outside `BUILDLOG.md`, `ROADMAP.md` and the user's choices (recorded with their date). When behaviour changes, rewrite its section; do not append.
- **Budgets** (`tools/docs_check.py` fails past them): root `CLAUDE.md` 8 KB; each folder `CLAUDE.md`, rule and skill 4 KB; `README.md` 20 KB; each architecture or research file 20 KB; a `ROADMAP.md` step 120 characters of prose. Long logs split into 30 KB parts listed by their index.
- **Compact, never lose meaning:** every fact, number, reason and source survives, moved to its home when over budget; if trimming would lose meaning, split the file instead. How: `compact-docs` skill. Before each commit the docs hook names facts gone from every doc (`docs/architecture/hooks.md`); tell the user what was dropped and why.
- **`ROADMAP.md` in order** (the user's rule, Dec 8, 2026): a phase's finished steps as they were finished, then the open ones as they will be built. A step built early has its line moved in the same commit; a new line goes where it can be built, after what it needs, in that phase. Steps waiting for the user's word stand last.
- Each feature branch: its `BUILDLOG.md` entry, its architecture section, its `ROADMAP.md` line ticked with the branch, and `README.md` if users see it.

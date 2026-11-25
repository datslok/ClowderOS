---
name: compact-docs
description: Use when a doc, CLAUDE.md, rule or skill is over its budget, has grown hard to read, or the user asks to shorten docs. Shrinks them without losing a fact.
---

# Compact docs without losing meaning

Budgets and homes: `.claude/rules/docs.md`. The goal is the same facts in fewer words, each in its narrowest home.

**Meaning comes before size.** If a cut would drop or blur any meaning (a reason, a condition, a number, a nuance), do not make it: split the file instead. Two files that keep every meaning beat one file under budget.

## Order of cuts (cheapest loss first)

1. **Move, don't delete:** history, dates, measurements and "tried and dropped" go to `docs/BUILDLOG.md`; a plan's choices to its research doc; a folder's rule to `src/<folder>/CLAUDE.md`; a procedure to a skill.
2. **Duplicates become links:** keep the fact in its one home, link to it from the others.
3. **Split by topic:** an architecture or research file past its budget becomes two narrower files (architecture files each with its own `Covers:` line), both in `docs/INDEX.md`. Never split mid-topic just to fit. Prefer this to step 5 whenever rewording would lose meaning.
4. **Rules a tool can check become the tool:** move the rule into `tools/docs_check.py`, a hook or a test, and delete the prose.
5. **Then wording:** prose into bullets and tables, filler cut ("in order to" to "to"), one idea per bullet. Keep every name, number with its unit, link and reason.
6. **Delete only** what is no longer true (check the code first) or a duplicate whose home is named.

## Root CLAUDE.md: it cannot split

It loads into every session in full, so each byte costs context on every task; narrower homes cost only when relevant.

1. **Before adding, ask whether it belongs there at all:** only a rule for almost every task does. Anything narrower goes to its home from the start.
2. **Merge rules:** a new rule replaces or merges with the one it overlaps, rather than sitting beside it.
3. **Move detail out:** keep a one-line rule and a link in CLAUDE.md, the detail in a rule with `paths:` or a skill (as its "Docs" section points to `.claude/rules/docs.md`).
4. Then the order of cuts above, steps 1, 2, 4, 5 and 6.

## Check and report

- `python -I tools/docs_check.py` passes (budgets, paths, index, layers, repeated text). Until it is built (phase 0), check sizes with `wc -c`.
- Before the commit the docs hook (phase 0) lists facts (backticked names, links, numbers with units) gone from every doc. For each one: moved (say where), stale (say why), or restore it. Until it exists, diff the files by hand for lost names and numbers.
- Tell the user in the reply what was dropped and why. Never compact and change meaning in the same commit.

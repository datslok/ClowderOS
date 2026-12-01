# The personal check

Covers: `tools/personal_check.py`, `tools/test_personal_check.py`, `tools/githooks/`

Git hooks that refuse a commit holding personal details, so the repo can go public at any time (hard rule 1). They run on every commit, the user's and Claude's alike, as git runs them, not Claude Code.

| Command | Does |
|---|---|
| `git config core.hooksPath tools/githooks` | Once per clone: git does not take hooks from a clone by itself |
| `python -I tools/personal_check.py staged` | The `pre-commit` hook: every line the staged diff adds |
| `python -I tools/personal_check.py message <file>` | The `commit-msg` hook: the message, without git's `#` lines |
| `python -I tools/test_personal_check.py` | Its tests, also run by the suite |

Each find prints as `personal: file:line: detail` and fails the commit. Lines a commit removes are not checked, nor binary files.

## What counts as personal

- **Home folders that name someone:** `C:\Users\<name>`, with either slash and in any case, and `/home/<name>`. Placeholders and variables (`%USERPROFILE%`, `$HOME`) name no one, so they pass.
- **Email addresses,** except the ones that are no one's: GitHub's noreply addresses (what commits use), the placeholder domains `example.com`, `.org` and `.net` (RFC 2606), and `git@` in a remote's address.
- **Not in `external/`:** others' code, vendored unmodified, keeps its licences' notices, emails included; only one's own list is looked for there (`docs/architecture/external.md`).
- **One's own list** in `~/.clowderos-private.txt`, outside the repo so it is never published: a word or phrase per line (names, usernames, the serial numbers of one's own devices), matched ignoring case; `#` starts a comment. Without the file, only the patterns above run.

The author's name on a commit is not checked: commits carry it by design.

**Hardware** (the user's rule, Nov 25, 2026): the hardware the OS targets (Ryzen 7800X3D, RTX 5080, NVMe, RTL8125, an X670 board) may be named, as what the project is built for; the brands and models of the user's own peripherals may not, and live in `CLAUDE.local.md`.

## Cost

A fraction of a second per commit, growing with the lines it adds; nothing when idle.

## Tests

`tools/test_personal_check.py` builds every sample address and home path from pieces at run time, so the test file holds none and passes its own check. It covers reading a diff (line numbers, hunks, an added line that looks like a file header), each pattern with its passes, the private list, and both hooks run in a git repo of their own.

## Why serial numbers go on the list

No pattern finds a serial number: they are hex or letters and digits like many harmless names and hashes, so a pattern would refuse good commits. One's own serials (the disk allow list's) go on the private list instead.

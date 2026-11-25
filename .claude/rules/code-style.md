---
paths:
  - "src/**"
  - "tests/**"
  - "tools/**"
  - "**/*.c"
  - "**/*.h"
  - "**/*.S"
  - "**/*.ld"
  - "Makefile"
---

# Code style

**Rule (the user's, Nov 25, 2026): all code in the one true brace style (1TBS), short, concise and easy for a human to read, unless another form is faster; then a comment says why.**

- 1TBS: every opening brace on the same line, functions included; `} else {` on one line; braces on every branch, even one line. 4 spaces, 120 columns. A `.clang-format` (Ocelot's, for C) is the authority and a hook formats each edited file.
- Readable first: small functions doing one thing, early returns instead of deep nesting, plain over clever, names spelled out (`pageCount`, not `pc`).
- **Pointers** (the user's choice, Nov 25, 2026): `char *name`, the star by the name. In C it binds to the name, so `char *a, b` shows truthfully that only `a` is a pointer; Linux and the BSDs write it so.
- **Names** (the user's choice, Nov 25, 2026, as GameEngine and Ocelot): `camelCase` functions and variables, `PascalCase` types, `UPPER_CASE` macros; units as a suffix where not obvious (`timeout_ms`). Linux's own names (system calls, structs, flags) keep Linux's spelling.
- **C23** (Clang): `bool`, `nullptr`, `constexpr`. Errors are return values: 0 or a negative Linux error code (`-ENOMEM`), as Linux's system calls return them.
- Comments say why, never what: one or two lines above a function when its name does not already say it.
- **Modular** (the user's rule, Nov 25, 2026): easy to add features and change things. One folder per system; its header is its whole interface, its state `static` inside its `.c` files; no system reaches into another's insides.
- Kinds of things that grow (drivers, file systems, system calls, devices) plug in through a table of functions (`const struct BlockDeviceOps`), so adding one is new files plus one registration line.
- Structs are filled with designated initializers (`.base = 0`), never by position.
- Line endings: LF everywhere, enforced by `.gitattributes`.

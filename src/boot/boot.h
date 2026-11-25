// What the boot loader hands the kernel, behind our own interface so the loader can be swapped (docs/LAYOUT.md).
#pragma once

// Whether the loader speaks the protocol revision the kernel asks for; nothing else here holds if not.
bool bootRevisionSupported(void);

// The kernel's command line, or nullptr when the loader gave none.
const char *bootCommandLine(void);

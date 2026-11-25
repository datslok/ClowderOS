// The kernel's command line: words split at white space, as Linux's.
#pragma once

// Whether word is one of the command line's words, whole; a missing command line (nullptr) has none.
bool commandLineHas(const char *commandLine, const char *word);

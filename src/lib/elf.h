// The symbols of an ELF64 file, read as untrusted input (docs/research/LOGGING.md): the kernel's own now, a module's
// later. Field offsets and numbers are the ELF-64 format's, named as Linux's include/uapi/linux/elf.h.
#pragma once

#include "lib/symbols.h"

#include <stddef.h>
#include <stdint.h>

// Adds the defined, named function and data symbols of an ELF64 little-endian x86-64 file to table and finishes it,
// every offset, size and name checked against the file first. 0, or -ENOEXEC for a file that is not such a one, or
// whose section headers, symbol table or string table do not lie inside it: then nothing is added. Its first
// symbol table counts; the string table must end in '\0', so every name ends inside it.
int elfReadSymbols(const uint8_t *file, size_t size, struct SymbolTable *table);

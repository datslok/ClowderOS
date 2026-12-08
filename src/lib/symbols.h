// A table of symbols, sorted by address, for naming addresses: the panic's call stack now, later tracing, live
// patching and modules' own names (docs/research/LOGGING.md). On storage the caller gives, as there is no
// allocator until phase 2.
#pragma once

#include <stddef.h>
#include <stdint.h>

enum SymbolKind : uint8_t {
    SYMBOL_FUNCTION,
    SYMBOL_DATA,
};

// From address, size bytes; name is an offset into the table's names, each ending in '\0'.
struct Symbol {
    uint64_t address;
    uint64_t size;
    uint32_t name;
    enum SymbolKind kind;
};

struct SymbolTable {
    struct Symbol *symbols;
    size_t capacity;
    size_t count;
    char *names;
    size_t namesCapacity;
    size_t namesUsed;
    // Symbols past the room for symbols or names, not kept.
    size_t dropped;
};

void symbolsInit(struct SymbolTable *table, struct Symbol *symbols, size_t capacity, char *names, size_t namesCapacity);

// Adds a symbol, its name length bytes long; past the room it is only counted in dropped.
void symbolsAdd(struct SymbolTable *table, uint64_t address, uint64_t size, enum SymbolKind kind, const char *name,
                size_t length);

// Sorts by address, once every symbol is added; a symbol without a size reaches to the next one's start, as Linux
// sizes every symbol, the last such one holding only its own address.
void symbolsFinish(struct SymbolTable *table);

// Adds one after that, in its place, the others' sizes kept: for code mapped at a second address.
void symbolsAddLate(struct SymbolTable *table, uint64_t address, uint64_t size, enum SymbolKind kind, const char *name,
                    size_t length);

// Moves every symbol by slide, once finished: the kernel's file holds link addresses, and the loader may have slid it
// (docs/research/KASLR.md). The order stays, as the kernel's image never wraps past the top of memory.
void symbolsSlide(struct SymbolTable *table, uint64_t slide);

// The symbol holding address, the last one starting at or below it; nullptr past its size or before the first.
// Read only, no lock: a panic calls it.
const struct Symbol *symbolsFind(const struct SymbolTable *table, uint64_t address);

const char *symbolsName(const struct SymbolTable *table, const struct Symbol *symbol);

// Room for a description: a name up to ~120 bytes and two 64-bit offsets; a longer name is cut, not lost. Linux's
// KSYM_SYMBOL_LEN allows 512-byte names, for C++ and Rust's long mangled ones the kernel does not have.
static constexpr size_t SYMBOL_TEXT_MAX = 160;

// Linux's %pS: "name+0xoffset/0xsize" for the symbol holding address, written as formatText writes; false, nothing
// written, when table is nullptr or no symbol holds it.
bool symbolsDescribe(char *text, size_t size, const struct SymbolTable *table, uint64_t address);

# Symbols

Covers: `src/lib/elf.c`, `src/lib/elf.h`, `src/lib/symbols.c`, `src/lib/symbols.h`

How the kernel names addresses: from the kernel ELF's own symbol table, read as untrusted input and copied into a table sorted by address, as FreeBSD and Haiku do, not Linux's table linked in over extra passes. Why, with sources: `docs/research/LOGGING.md`. The panic's call stack uses it from the next stage (`ROADMAP.md`).

## Reading the ELF

`elfReadSymbols(file, size, &table)` in `src/lib/elf.h` adds an ELF64 file's symbols to a table. Every field is read a byte at a time, so the file need not be aligned and nothing calls `memcpy`. Each check failing is `-ENOEXEC`, with nothing added:

- **The header:** at least 64 bytes; `\x7fELF`, 64-bit, little-endian, x86-64 (machine 62); section headers of 64 bytes.
- **The section headers** inside the file, no sum wrapping around.
- **The first symbol table** (`SHT_SYMTAB`): 24-byte entries, whole ones, inside the file; its `sh_link` a section that exists and is a string table (`SHT_STRTAB`).
- **The string table** inside the file and ending in `'\0'`, so every name ends inside it; every symbol's name starting inside it, all checked before any is added.

**Kept:** symbols with a name, defined in a real section (not undefined, absolute or another special one, 0xff00 and up), that are functions (`STT_FUNC`) or data (`STT_OBJECT`); not sections, files or untyped ones such as the linker script's markers.

## The table

`src/lib/symbols.h`, on storage the caller gives (no allocator until phase 2):

| Call | Does |
|---|---|
| `symbolsInit(&table, symbols, capacity, names, namesCapacity)` | An empty table on that room |
| `symbolsAdd(&table, address, size, kind, name, length)` | Copies the symbol and its name; past either room only counts it in `dropped` |
| `symbolsFinish(&table)` | Sorts by address; a symbol without a size (`st_size` 0, as some assembly) reaches to the next one's start, as Linux sizes every symbol |
| `symbolsFind(&table, address)` | The symbol holding the address: the last one starting at or below it, if the address is within its size; else `nullptr` |
| `symbolsName(&table, symbol)` | Its name |

- **Each symbol:** address, size, kind (`SYMBOL_FUNCTION`, `SYMBOL_DATA`) and an offset into the names, 24 bytes. Data symbols and the kind are kept for what reads the table later: tracing, live patching, a module's own names; a second index by name goes on top when one needs it.
- **Sorting:** insertion sort, in place and stable, a few million steps for a few thousand symbols once at boot; a faster one only if a measurement asks for it.
- **Searching:** binary, read only, no lock, nothing allocated: a panic calls it.

## Tests

- `tests/symbols_test.c`: symbols added out of order found from their first byte to their last and not past them; a symbol without a size reaching the next, the last holding only its own address; kinds kept; the room for symbols and for names at its exact edge; an empty table; a guard before the room catching a search that reads before the first symbol.
- `tests/elf_test.c`: a made-up ELF with every kind of symbol the kernel's has, the kept ones found by name and kind; each magic byte, class, byte order, machine and section header size refused; section headers past the file or wrapping; no symbol table; each bad field of the symbol table (entry size, a part entry, past the file, wrapping by its offset or by its size, a link past the last section, a link to a section that is not a string table); a string table past the file, not ending in `'\0'`, or a name starting past it.

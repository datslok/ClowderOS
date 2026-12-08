#include "lib/symbols.h"

#include "lib/format.h"

void symbolsInit(struct SymbolTable *table, struct Symbol *symbols, size_t capacity, char *names,
                 size_t namesCapacity) {
    *table = (struct SymbolTable){
        .symbols = symbols,
        .capacity = capacity,
        .names = names,
        .namesCapacity = namesCapacity,
    };
}

void symbolsAdd(struct SymbolTable *table, uint64_t address, uint64_t size, enum SymbolKind kind, const char *name,
                size_t length) {
    if (table->count == table->capacity || length >= table->namesCapacity - table->namesUsed ||
        table->namesUsed > UINT32_MAX) {
        table->dropped++;
        return;
    }
    char *copy = table->names + table->namesUsed;
    for (size_t index = 0; index < length; index++) {
        copy[index] = name[index];
    }
    copy[length] = '\0';
    table->symbols[table->count++] = (struct Symbol){
        .address = address,
        .size = size,
        .name = (uint32_t)table->namesUsed,
        .kind = kind,
    };
    table->namesUsed += length + 1;
}

// Insertion sort: in place, stable, no allocator; a kernel's few thousand symbols take a few million steps, once at
// boot. A faster sort only if a measurement asks for it.
static void sortByAddress(struct SymbolTable *table) {
    for (size_t index = 1; index < table->count; index++) {
        struct Symbol moving = table->symbols[index];
        size_t at = index;
        while (at > 0 && table->symbols[at - 1].address > moving.address) {
            table->symbols[at] = table->symbols[at - 1];
            at--;
        }
        table->symbols[at] = moving;
    }
}

void symbolsAddLate(struct SymbolTable *table, uint64_t address, uint64_t size, enum SymbolKind kind, const char *name,
                    size_t length) {
    symbolsAdd(table, address, size, kind, name, length);
    sortByAddress(table);
}

void symbolsSlide(struct SymbolTable *table, uint64_t slide) {
    for (size_t index = 0; index < table->count; index++) {
        table->symbols[index].address += slide;
    }
}

void symbolsFinish(struct SymbolTable *table) {
    sortByAddress(table);
    for (size_t index = 0; index + 1 < table->count; index++) {
        struct Symbol *symbol = &table->symbols[index];
        if (symbol->size == 0) {
            symbol->size = table->symbols[index + 1].address - symbol->address;
        }
    }
}

// A binary search for the last symbol starting at or below address.
const struct Symbol *symbolsFind(const struct SymbolTable *table, uint64_t address) {
    size_t low = 0;
    size_t high = table->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (table->symbols[middle].address <= address) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    if (low == 0) {
        return nullptr;
    }
    const struct Symbol *symbol = &table->symbols[low - 1];
    uint64_t size = symbol->size == 0 ? 1 : symbol->size;
    return address - symbol->address < size ? symbol : nullptr;
}

const char *symbolsName(const struct SymbolTable *table, const struct Symbol *symbol) {
    return table->names + symbol->name;
}

// 0x spelled out, as %#llx writes a zero offset as a bare 0 and Linux's %pS writes 0x0.
bool symbolsDescribe(char *text, size_t size, const struct SymbolTable *table, uint64_t address) {
    const struct Symbol *symbol = table != nullptr ? symbolsFind(table, address) : nullptr;
    if (symbol == nullptr) {
        return false;
    }
    formatText(text, size, "%s+0x%llx/0x%llx", symbolsName(table, symbol),
               (unsigned long long)(address - symbol->address), (unsigned long long)symbol->size);
    return true;
}

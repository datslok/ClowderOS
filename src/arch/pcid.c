#include "arch/pcid.h"

#include "arch/sections.h"

RO_AFTER_INIT struct PcidCpu pcidCpu;
PER_CORE struct PcidCore pcidCore;

// The boot's number is 0, so a slot's is one more than its index.
static uint64_t numberOf(unsigned slot) {
    return slot + 1;
}

// Linux's clear_asid_other: the loaded slot was flushed as the page changed.
static void forgetOthers(struct PcidCore *core) {
    for (unsigned slot = 0; slot < PCID_SLOTS; slot++) {
        if (slot != core->loaded) {
            core->slots[slot].spaceId = 0;
        }
    }
    core->othersStale = false;
}

// The space's slot, else the next in turn, emptied of what it held.
static unsigned chooseSlot(struct PcidCore *core, uint64_t spaceId) {
    for (unsigned slot = 0; slot < PCID_SLOTS; slot++) {
        if (core->slots[slot].spaceId == spaceId) {
            return slot;
        }
    }
    unsigned slot = core->next;
    core->next = (slot + 1) % PCID_SLOTS;
    core->slots[slot].spaceId = 0;
    return slot;
}

void pcidLoad(const struct PcidCpu *cpu, struct PcidCore *core, uint64_t root, uint64_t spaceId, uint64_t generation) {
    struct PcidSlot *old = &core->slots[core->loaded];
    if (old->spaceId == spaceId && old->generation >= generation) {
        return;
    }
    old->userStale = core->userFlush != 0;
    if (core->othersStale) {
        forgetOthers(core);
    }
    unsigned index = cpu->pcid ? chooseSlot(core, spaceId) : 0;
    struct PcidSlot *slot = &core->slots[index];
    // Never without PCID: its one slot is the loaded one, found wanting above.
    bool keep = slot->spaceId == spaceId && slot->generation >= generation;
    if (!keep) {
        *slot = (struct PcidSlot){.spaceId = spaceId, .generation = generation, .userStale = true};
    }
    core->loaded = index;
    core->kernelTable = root | (cpu->pcid ? numberOf(index) : 0);
    if (cpu->isolated) {
        core->userTable = core->kernelTable | CR3_USER_TABLE | (cpu->pcid ? CR3_USER_NUMBER | CR3_KEEP_TLB : 0);
        core->userFlush = cpu->pcid && slot->userStale ? CR3_KEEP_TLB : 0;
    }
    cpu->writeCr3(cpu->context, core->kernelTable | (keep ? CR3_KEEP_TLB : 0));
}

static void flushPages(const struct PcidCpu *cpu, struct PcidCore *core, const struct PcidChange *change) {
    bool userNumber = cpu->isolated && cpu->pcid;
    for (uint64_t page = 0; page < change->pages; page++) {
        uint64_t virtual = change->start + page * PAGE_SIZE;
        cpu->invalidatePage(cpu->context, virtual);
        if (userNumber && cpu->invpcid) {
            cpu->invalidatePageOf(cpu->context, numberOf(core->loaded) | CR3_USER_NUMBER, virtual);
        }
    }
    if (userNumber && !cpu->invpcid) {
        core->userFlush = CR3_KEEP_TLB;
    }
}

void pcidFlush(const struct PcidCpu *cpu, struct PcidCore *core, const struct PcidChange *change) {
    struct PcidSlot *slot = &core->slots[core->loaded];
    if (slot->spaceId != change->spaceId || slot->generation >= change->generation) {
        return;
    }
    if (change->pages != 0 && change->generation == slot->generation + 1) {
        flushPages(cpu, core, change);
    } else {
        // The program's side waits for the way out: no user code runs here before it.
        core->userFlush = cpu->isolated && cpu->pcid ? CR3_KEEP_TLB : 0;
        cpu->writeCr3(cpu->context, core->kernelTable);
    }
    slot->generation = change->generation;
}

// The program's numbers hold none of the kernel but the doorway, which never changes, so only the kernel's do here.
void pcidFlushKernelPage(const struct PcidCpu *cpu, struct PcidCore *core, uint64_t virtual) {
    cpu->invalidatePage(cpu->context, virtual);
    if (cpu->isolated && cpu->pcid) {
        core->othersStale = true;
    }
}

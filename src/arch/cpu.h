// The processor's own instructions and registers the kernel needs so far (Intel SDM vol. 3, AMD APM vol. 2).
#pragma once

#include <stdint.h>

struct CpuidResult {
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;
};

static inline struct CpuidResult cpuid(uint32_t leaf, uint32_t subleaf) {
    struct CpuidResult result;
    __asm__ volatile("cpuid"
                     : "=a"(result.eax), "=b"(result.ebx), "=c"(result.ecx), "=d"(result.edx)
                     : "a"(leaf), "c"(subleaf));
    return result;
}

// A feature CPUID reports: one bit of one register of one leaf (subleaf 0).
enum CpuidRegister : uint8_t { CPUID_EAX, CPUID_EBX, CPUID_ECX, CPUID_EDX };

struct CpuFeature {
    uint32_t leaf;
    enum CpuidRegister reg;
    uint8_t bit;
};

static constexpr struct CpuFeature CPU_GLOBAL_PAGES = {.leaf = 1, .reg = CPUID_EDX, .bit = 13};
// TLB entries kept by a number in CR3, and the instruction flushing by it (arch/pcid.h): Intel since 2010 and 2013,
// AMD since Zen 3; not QEMU's software CPU.
static constexpr struct CpuFeature CPU_PCID = {.leaf = 1, .reg = CPUID_ECX, .bit = 17};
static constexpr struct CpuFeature CPU_INVPCID = {.leaf = 7, .reg = CPUID_EBX, .bit = 10};
static constexpr struct CpuFeature CPU_PAT = {.leaf = 1, .reg = CPUID_EDX, .bit = 16};
// Memory types by range (mm/mtrr.h); the caches snoop the core's own writes, so changing types needs no wbinvd.
static constexpr struct CpuFeature CPU_MTRR = {.leaf = 1, .reg = CPUID_EDX, .bit = 12};
static constexpr struct CpuFeature CPU_SELF_SNOOP = {.leaf = 1, .reg = CPUID_EDX, .bit = 27};
// rdfsbase, wrfsbase and GS's pair (arch/segments.h): Intel since 2012, every Zen; not QEMU's default CPU.
static constexpr struct CpuFeature CPU_FSGSBASE = {.leaf = 7, .reg = CPUID_EBX, .bit = 0};
// TSC_AUX, a register for the kernel to tell programs the core's number in: RDTSCP reads it with the TSC, RDPID alone
// (Intel since 2017 to 2019, AMD since Zen 2).
static constexpr struct CpuFeature CPU_RDTSCP = {.leaf = 0x80000001, .reg = CPUID_EDX, .bit = 27};
static constexpr struct CpuFeature CPU_RDPID = {.leaf = 7, .reg = CPUID_ECX, .bit = 22};
static constexpr uint32_t MSR_TSC_AUX = 0xc0000103;
static constexpr struct CpuFeature CPU_SMEP = {.leaf = 7, .reg = CPUID_EBX, .bit = 7};
static constexpr struct CpuFeature CPU_SMAP = {.leaf = 7, .reg = CPUID_EBX, .bit = 20};
static constexpr struct CpuFeature CPU_UMIP = {.leaf = 7, .reg = CPUID_ECX, .bit = 2};
static constexpr struct CpuFeature CPU_NO_EXECUTE = {.leaf = 0x80000001, .reg = CPUID_EDX, .bit = 20};
// The CPU's random numbers (arch/random.h): on Zen 4 and every x86-64 CPU since 2015, not QEMU's default CPU.
static constexpr struct CpuFeature CPU_RDRAND = {.leaf = 1, .reg = CPUID_ECX, .bit = 30};
static constexpr struct CpuFeature CPU_RDSEED = {.leaf = 7, .reg = CPUID_EBX, .bit = 18};
// On Zen 4 and most CPUs since 2010, not QEMU's default CPU.
static constexpr struct CpuFeature CPU_1G_PAGES = {.leaf = 0x80000001, .reg = CPUID_EDX, .bit = 26};
// The APIC's registers as MSRs (arch/apic.h): Intel since 2008, AMD since Zen 2; QEMU's qemu64 only with +x2apic.
static constexpr struct CpuFeature CPU_X2APIC = {.leaf = 1, .reg = CPUID_ECX, .bit = 21};
// IA32_ARCH_CAPABILITIES (MSR 0x10a) exists: reading it without this bit faults.
static constexpr struct CpuFeature CPU_ARCH_CAPABILITIES = {.leaf = 7, .reg = CPUID_EDX, .bit = 29};
// Set by hypervisors, never by a real CPU (Linux's X86_FEATURE_HYPERVISOR): QEMU marks its hotplug CPUs in the MADT.
static constexpr struct CpuFeature CPU_HYPERVISOR = {.leaf = 1, .reg = CPUID_ECX, .bit = 31};

// The machine-check exception and its banks (mce/mce.h); AMD's scalable MCA, Zen's banks at 0xc0002000.
static constexpr struct CpuFeature CPU_MCE = {.leaf = 1, .reg = CPUID_EDX, .bit = 7};
static constexpr struct CpuFeature CPU_MCA = {.leaf = 1, .reg = CPUID_EDX, .bit = 14};
static constexpr struct CpuFeature CPU_SMCA = {.leaf = 0x80000007, .reg = CPUID_EBX, .bit = 3};
// AMD's: an overflowed uncorrected error is not fatal; SUCCOR, uncorrected errors contained (poison), so recoverable.
static constexpr struct CpuFeature CPU_MCA_OVERFLOW_RECOVERY = {.leaf = 0x80000007, .reg = CPUID_EBX, .bit = 0};
static constexpr struct CpuFeature CPU_SUCCOR = {.leaf = 0x80000007, .reg = CPUID_EBX, .bit = 1};

// AMD's INVLPGB and TLBSYNC, a TLB flush broadcast to every core (mm/tlb.h); Zen 3 and later. Zen 5's erratum 1718
// fixed in microcode, so one TLBSYNC is enough.
static constexpr struct CpuFeature CPU_INVLPGB = {.leaf = 0x80000008, .reg = CPUID_EBX, .bit = 3};
static constexpr struct CpuFeature CPU_TLBSYNC_FIXED = {.leaf = 0x80000021, .reg = CPUID_EAX, .bit = 4};

// MONITOR and MWAIT; leaf 5 then names MWAIT's C-states (the HPET's PC10 check, time/hpet.h).
static constexpr struct CpuFeature CPU_MWAIT = {.leaf = 1, .reg = CPUID_ECX, .bit = 3};

// The TSC ticks at one rate whatever the core's speed or sleep state (docs/research/TIME.md).
static constexpr struct CpuFeature CPU_INVARIANT_TSC = {.leaf = 0x80000007, .reg = CPUID_EDX, .bit = 8};
// The APIC timer's TSC-deadline mode: Intel since Sandy Bridge; not Zen 4 nor QEMU's software CPU.
static constexpr struct CpuFeature CPU_TSC_DEADLINE = {.leaf = 1, .reg = CPUID_ECX, .bit = 24};
// IA32_TSC_ADJUST: a signed amount the core's TSC is moved by, written to move it; not QEMU's software CPU.
static constexpr struct CpuFeature CPU_TSC_ADJUST = {.leaf = 7, .reg = CPUID_EBX, .bit = 1};
static constexpr uint32_t MSR_TSC_ADJUST = 0x3b;

// Whether the CPU has the feature; a leaf past the highest the CPU answers (leaf 0's, or 0x80000000's for the
// extended leaves) means no.
static inline bool cpuHas(struct CpuFeature feature) {
    uint32_t highest = cpuid(feature.leaf & 0x80000000, 0).eax;
    if (feature.leaf > highest) {
        return false;
    }
    struct CpuidResult result = cpuid(feature.leaf, 0);
    uint32_t registers[] = {
        [CPUID_EAX] = result.eax, [CPUID_EBX] = result.ebx, [CPUID_ECX] = result.ecx, [CPUID_EDX] = result.edx};
    uint32_t value = registers[feature.reg];
    return (value >> feature.bit & 1) != 0;
}

// CR0: write protection (the kernel too obeys read-only pages), caching off, not write-through.
static constexpr uint64_t CR0_WRITE_PROTECT = 1ull << 16;
static constexpr uint64_t CR0_NOT_WRITE_THROUGH = 1ull << 29;
static constexpr uint64_t CR0_CACHE_DISABLE = 1ull << 30;
// CR4: global pages, user-mode instruction prevention, the kernel never running or reading user pages (SMEP, SMAP).
static constexpr uint64_t CR4_GLOBAL_PAGES = 1ull << 7;
// CR4: a machine check raises #MC; clear, it shuts the core down.
static constexpr uint64_t CR4_MCE = 1ull << 6;
static constexpr uint64_t CR4_UMIP = 1ull << 11;
// CR4: FS's and GS's bases read and written by their own instructions, user code's too.
static constexpr uint64_t CR4_FSGSBASE = 1ull << 16;
// CR4: CR3's low 12 bits are a PCID; set in 64-bit mode while they are 0.
static constexpr uint64_t CR4_PCID = 1ull << 17;
static constexpr uint64_t CR4_SMEP = 1ull << 20;
static constexpr uint64_t CR4_SMAP = 1ull << 21;

static constexpr uint32_t MSR_PAT = 0x277;
static constexpr uint32_t MSR_EFER = 0xc0000080;
// FS's and GS's bases, and the base swapgs trades GS's for.
static constexpr uint32_t MSR_FS_BASE = 0xc0000100;
static constexpr uint32_t MSR_GS_BASE = 0xc0000101;
static constexpr uint32_t MSR_KERNEL_GS_BASE = 0xc0000102;
// EFER: the no-execute bit in page entries honoured; without it the bit is reserved and faults.
static constexpr uint64_t EFER_NO_EXECUTE = 1ull << 11;
// EFER: the syscall and sysret instructions allowed; without it they raise #UD.
static constexpr uint64_t EFER_SYSCALL = 1ull << 0;
// EFER: AMD's Automatic IBRS, Linux's EFER_AUTOIBRS: the kernel's jumps not guessed from what programs trained.
static constexpr uint64_t EFER_AUTOMATIC_IBRS = 1ull << 21;
// What syscall loads: the segments' selectors, the 64-bit and 32-bit entries, the flags it clears.
static constexpr uint32_t MSR_STAR = 0xc0000081;
static constexpr uint32_t MSR_LSTAR = 0xc0000082;
static constexpr uint32_t MSR_CSTAR = 0xc0000083;
static constexpr uint32_t MSR_SYSCALL_MASK = 0xc0000084;
// What sysenter loads: its code segment, 0 making it fault, its stack and its entry.
static constexpr uint32_t MSR_SYSENTER_CS = 0x174;
static constexpr uint32_t MSR_SYSENTER_ESP = 0x175;
static constexpr uint32_t MSR_SYSENTER_EIP = 0x176;

// RFLAGS' bits (Intel SDM vol. 1, 3.4.3), Linux's X86_EFLAGS_*; the interrupt flag is arch/interrupt_flag.h's.
static constexpr uint64_t CPU_FLAGS_CARRY = 1ull << 0;
static constexpr uint64_t CPU_FLAGS_FIXED = 1ull << 1;
static constexpr uint64_t CPU_FLAGS_PARITY = 1ull << 2;
static constexpr uint64_t CPU_FLAGS_ADJUST = 1ull << 4;
static constexpr uint64_t CPU_FLAGS_ZERO = 1ull << 6;
static constexpr uint64_t CPU_FLAGS_SIGN = 1ull << 7;
static constexpr uint64_t CPU_FLAGS_TRAP = 1ull << 8;
static constexpr uint64_t CPU_FLAGS_DIRECTION = 1ull << 10;
static constexpr uint64_t CPU_FLAGS_OVERFLOW = 1ull << 11;
static constexpr uint64_t CPU_FLAGS_IOPL = 3ull << 12;
static constexpr uint64_t CPU_FLAGS_NESTED_TASK = 1ull << 14;
static constexpr uint64_t CPU_FLAGS_RESUME = 1ull << 16;
static constexpr uint64_t CPU_FLAGS_ALIGNMENT_CHECK = 1ull << 18;
static constexpr uint64_t CPU_FLAGS_ID = 1ull << 21;

#define CPU_CONTROL_REGISTER(number)                                                                                   \
    static inline uint64_t cpuReadCr##number(void) {                                                                   \
        uint64_t value;                                                                                                \
        __asm__ volatile("mov %%cr" #number ", %0" : "=r"(value));                                                     \
        return value;                                                                                                  \
    }                                                                                                                  \
    static inline void cpuWriteCr##number(uint64_t value) {                                                            \
        __asm__ volatile("mov %0, %%cr" #number : : "r"(value) : "memory");                                            \
    }
CPU_CONTROL_REGISTER(0)
CPU_CONTROL_REGISTER(2)
CPU_CONTROL_REGISTER(3)
CPU_CONTROL_REGISTER(4)
#undef CPU_CONTROL_REGISTER

// The data segment registers' selectors, for a fault's report.
#define CPU_SEGMENT_REGISTER(name, register)                                                                           \
    static inline uint16_t cpuRead##name(void) {                                                                       \
        uint16_t value;                                                                                                \
        __asm__ volatile("mov %%" #register ", %0" : "=r"(value));                                                     \
        return value;                                                                                                  \
    }
CPU_SEGMENT_REGISTER(Ds, ds)
CPU_SEGMENT_REGISTER(Es, es)
CPU_SEGMENT_REGISTER(Fs, fs)
CPU_SEGMENT_REGISTER(Gs, gs)
#undef CPU_SEGMENT_REGISTER

static inline uint64_t cpuReadMsr(uint32_t msr) {
    uint32_t low;
    uint32_t high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return (uint64_t)high << 32 | low;
}

static inline void cpuWriteMsr(uint32_t msr, uint64_t value) {
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)value), "d"((uint32_t)(value >> 32)) : "memory");
}

// Writes back and empties every cache.
static inline void cpuWriteBackCaches(void) {
    __asm__ volatile("wbinvd" : : : "memory");
}

// The TLB's entries for the page holding virtual, global ones too.
static inline void cpuInvalidatePage(uint64_t virtual) {
    __asm__ volatile("invlpg (%0)" : : "r"(virtual) : "memory");
}

// AMD's INVLPGB (APM vol. 3; docs/research/TLB.md): rAX the address and flags, ECX the pages past the first (bit 31
// would step 2 MiB, never used), EDX the PCID and ASID. Raw bytes, as Linux's, for assemblers without it.
static constexpr uint64_t INVLPGB_VA = 1u << 0;
static constexpr uint64_t INVLPGB_ASID = 1u << 2;
static constexpr uint64_t INVLPGB_INCLUDE_GLOBAL = 1u << 3;

static inline void cpuInvlpgb(uint64_t rax, uint32_t ecx, uint32_t edx) {
    __asm__ volatile(".byte 0x0f, 0x01, 0xfe" : : "a"(rax), "c"(ecx), "d"(edx) : "memory");
}

// Waits until every INVLPGB this core issued has reached every core.
static inline void cpuTlbsync(void) {
    __asm__ volatile(".byte 0x0f, 0x01, 0xff" : : : "memory");
}

// INVPCID's kinds: one address of one PCID; everything, every PCID and global entries too.
static constexpr uint64_t INVPCID_ADDRESS = 0;
static constexpr uint64_t INVPCID_ALL = 2;

static inline void cpuInvpcid(uint64_t kind, uint64_t pcid, uint64_t virtual) {
    const uint64_t descriptor[2] = {pcid, virtual};
    __asm__ volatile("invpcid %0, %1" : : "m"(descriptor), "r"(kind) : "memory");
}

// Every TLB entry dropped, global ones and every PCID's too, by changing CR4's global-pages bit; a CPU without that
// bit has no PCID either (mm/tlb.h), and reloading CR3 drops all.
static inline void cpuFlushAllTlb(uint64_t cr4) {
    cpuWriteCr4(cr4 & ~CR4_GLOBAL_PAGES);
    cpuWriteCr3(cpuReadCr3());
    cpuWriteCr4(cr4);
}

// Loads the PAT register as FreeBSD's pmap_init_pat does (docs/research/MEMORY.md), the sequence Intel gives for
// changing memory types: caching off, caches and TLB emptied, the register written, emptied again, caching back on.
// Interrupts must be off.
static inline void cpuLoadPat(uint64_t layout) {
    uint64_t cr0 = cpuReadCr0();
    uint64_t cr4 = cpuReadCr4();
    cpuWriteCr0((cr0 | CR0_CACHE_DISABLE) & ~CR0_NOT_WRITE_THROUGH);
    cpuWriteBackCaches();
    cpuFlushAllTlb(cr4);
    cpuWriteMsr(MSR_PAT, layout);
    cpuWriteBackCaches();
    cpuFlushAllTlb(cr4);
    cpuWriteCr0(cr0);
}

// Moves to the stack ending at top (16-byte aligned) and calls next there; the frame pointer is zeroed, so a walk
// of the call stack ends at next's frame.
[[noreturn]] static inline void cpuSwitchStack(uintptr_t top, void (*next)(void)) {
    __asm__ volatile("mov %0, %%rsp; xor %%ebp, %%ebp; call *%1; ud2" : : "r"(top), "r"(next) : "memory");
    __builtin_unreachable();
}

// An IRET to the next instruction, on the same stack: it ends the CPU's NMI blocking, as any IRET does (SDM 7.7.2),
// the way FreeBSD's hwpmc leaves NMI mode. In 64-bit mode CS and SS cannot be pushed directly, so through a register.
static inline void cpuReturnToSelf(void) {
    uint64_t stack;
    uint64_t scratch;
    __asm__ volatile(
        "movq %%rsp, %0\n\t" "movl %%ss, %k1\n\t" "pushq %1\n\t" "pushq %0\n\t" "pushfq\n\t" "movl %%cs, %k1\n\t" "push" "q " "%1\n" "\t" "leaq 1f(%%rip), %1\n\t" "pushq %1\n\t" "iretq\n" "1:"
        : "=&r"(stack), "=&r"(scratch)
        :
        : "memory", "cc");
}

// The spin-wait hint: lets a sibling thread run and saves power while a loop polls.
static inline void cpuRelax(void) {
    __asm__ volatile("pause" : : : "memory");
}

// The TSC once every earlier instruction has finished, as Linux's rdtsc_ordered: lfence waits for them on Intel, and
// on AMD once DE_CFG's bit makes it dispatch-serializing.
static inline uint64_t cpuReadTsc(void) {
    uint32_t low = 0;
    uint32_t high = 0;
    __asm__ volatile("lfence; rdtsc" : "=a"(low), "=d"(high) : : "memory");
    return (uint64_t)high << 32 | low;
}

// The TSC without waiting for earlier instructions, Linux's rdtsc: the random seed's (its random_get_entropy), and the
// clock interface's clockTsc (CLAUDE.md rule 8).
static inline uint64_t cpuCycleCounter(void) {
    uint32_t low = 0;
    uint32_t high = 0;
    __asm__ volatile("rdtsc" : "=a"(low), "=d"(high));
    return (uint64_t)high << 32 | low;
}

enum CpuVendor : uint8_t { CPU_VENDOR_OTHER, CPU_VENDOR_INTEL, CPU_VENDOR_AMD, CPU_VENDOR_HYGON };

// CPUID 0's vendor string in EBX, EDX, ECX: "GenuineIntel", "AuthenticAMD", "HygonGenuine".
static inline enum CpuVendor cpuVendorOf(struct CpuidResult leaf0) {
    if (leaf0.ebx == 0x756e6547 && leaf0.edx == 0x49656e69 && leaf0.ecx == 0x6c65746e) {
        return CPU_VENDOR_INTEL;
    }
    if (leaf0.ebx == 0x68747541 && leaf0.edx == 0x69746e65 && leaf0.ecx == 0x444d4163) {
        return CPU_VENDOR_AMD;
    }
    if (leaf0.ebx == 0x6f677948 && leaf0.edx == 0x6e65476e && leaf0.ecx == 0x656e6975) {
        return CPU_VENDOR_HYGON;
    }
    return CPU_VENDOR_OTHER;
}

static inline bool cpuIsAmd(void) {
    return cpuVendorOf(cpuid(0, 0)) == CPU_VENDOR_AMD;
}

// The family from CPUID 1 EAX, the extended family added to 0xf as both vendors define it.
static inline unsigned cpuFamilyOf(uint32_t signature) {
    unsigned family = signature >> 8 & 0xf;
    return family == 0xf ? family + (signature >> 20 & 0xff) : family;
}

static inline unsigned cpuFamily(void) {
    return cpuFamilyOf(cpuid(1, 0).eax);
}

// The model from CPUID 1 EAX, the extended model above it for families 6 and 0xf, as both vendors define it.
static inline unsigned cpuModelOf(uint32_t signature) {
    unsigned model = signature >> 4 & 0xf;
    unsigned family = signature >> 8 & 0xf;
    return family == 6 || family == 0xf ? model | (signature >> 16 & 0xf) << 4 : model;
}

static inline unsigned cpuModel(void) {
    return cpuModelOf(cpuid(1, 0).eax);
}

static inline unsigned cpuStepping(void) {
    return cpuid(1, 0).eax & 0xf;
}

static inline bool cpuIsIntel(void) {
    return cpuVendorOf(cpuid(0, 0)) == CPU_VENDOR_INTEL;
}

// The microcode's revision, as Linux's intel_get_microcode_revision: IA32_BIOS_SIGN_ID cleared, CPUID 1 run so the
// CPU fills it, its high half read.
static constexpr uint32_t MSR_BIOS_SIGN_ID = 0x8b;
static inline uint32_t cpuIntelMicrocode(void) {
    cpuWriteMsr(MSR_BIOS_SIGN_ID, 0);
    (void)cpuid(1, 0);
    return (uint32_t)(cpuReadMsr(MSR_BIOS_SIGN_ID) >> 32);
}

// AMD's microcode revision: the same MSR, its low half, read alone (Linux's MSR_AMD64_PATCH_LEVEL).
static inline uint32_t cpuAmdMicrocode(void) {
    return (uint32_t)cpuReadMsr(MSR_BIOS_SIGN_ID);
}

// The physical address bits (CPUID 0x80000008 EAX bits 0-7); 36 where the leaf is missing, as Linux's default.
static inline unsigned cpuPhysicalAddressBits(void) {
    if (cpuid(0x80000000, 0).eax < 0x80000008) {
        return 36;
    }
    return cpuid(0x80000008, 0).eax & 0xff;
}

// Interrupts off, then halt: nothing wakes the core again.
[[noreturn]] static inline void cpuHaltForever(void) {
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}

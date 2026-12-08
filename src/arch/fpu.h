// The vector registers (x87, SSE, AVX, AVX-512) of user threads, as Linux's (docs/research/USER_MODE.md): the kernel
// itself never uses them (it is built without SSE), so a thread's are saved when a switch takes it off a core and
// loaded only on its way back to user mode, and not at all when the core still holds them. The method is the best
// the CPU has, in Linux's order: XSAVES, XSAVEC, XSAVEOPT, XSAVE, else FXSAVE.
#pragma once

#include <stddef.h>
#include <stdint.h>

// CPUID leaf 0xD's components, 0-18: their sizes, standard offsets and 64-byte alignment when compacted.
static constexpr unsigned FPU_COMPONENTS = 19;

// The user states Linux enables (XFEATURE_MASK_USER_SUPPORTED less PKRU and AMX, which wait for their system calls
// and a CPU with AMX): x87, SSE, AVX, AVX-512's opmask, ZMM_Hi256 and Hi16_ZMM.
static constexpr uint64_t FPU_USER_FEATURES = 0xe7;
static constexpr uint64_t FPU_LEGACY_FEATURES = 0x3;

// FXSAVE's area, x87 and SSE, also the first 512 bytes of every XSAVE area; then XSAVE's 64-byte header.
static constexpr uint32_t FPU_LEGACY_SIZE = 512;
static constexpr uint32_t FPU_HEADER_SIZE = 64;

enum FpuMethod { FPU_FXSAVE, FPU_XSAVE, FPU_XSAVEOPT, FPU_XSAVEC, FPU_XSAVES };

// What CPUID says of the saving instructions and leaf 0xD.
struct FpuCpu {
    bool fxsr;
    bool xsave;
    bool xsaveopt;
    bool xsavec;
    bool xsaves;
    // The user states the CPU can save (leaf 0xD, subleaf 0, EDX:EAX).
    uint64_t supported;
    uint32_t sizes[FPU_COMPONENTS];
    uint32_t offsets[FPU_COMPONENTS];
    bool aligned64[FPU_COMPONENTS];
};

// The kernel's choice, one for every core: the method, XCR0's states, an area's bytes.
struct FpuConfig {
    enum FpuMethod method;
    uint64_t features;
    uint32_t size;
};

// Linux's fpu__init_system_xstate: the best method, the user states the CPU has and Linux enables, the area's size in
// the method's format (compacted for XSAVEC and XSAVES: each state packed after the header, padded where CPUID says;
// standard: up to the furthest state's end).
struct FpuConfig fpuChoose(const struct FpuCpu *cpu);

// A thread's first state, Linux's init_fpstate: FCW 0x37f, MXCSR 0x1f80, the rest zero; XSAVE's header marks x87 and
// SSE read from the area (so MXCSR is taken) and, compacted, its format. area is config's size, 64-byte aligned.
void fpuInitArea(const struct FpuConfig *config, void *area);

// A thread's registers' home: its area; the core it last loaded or saved them on, Linux's last_cpu; whether they must
// be loaded before it returns to user mode, Linux's TIF_NEED_FPU_LOAD (set when a switch saved them).
struct FpuState {
    void *area;
    unsigned lastCore;
    bool needLoad;
};

// A new thread's: on no core yet, to be loaded.
static inline struct FpuState fpuFreshState(void *area) {
    return (struct FpuState){.area = area, .lastCore = UINT32_MAX, .needLoad = true};
}

// Linux's !fpregs_state_valid: the load is needed unless core holds this thread's registers still, as it last had
// them and loaded none since (owner, Linux's fpu_fpregs_owner_ctx).
static inline bool fpuMustLoad(const struct FpuState *state, const void *owner, unsigned core) {
    return owner != state->area || state->lastCore != core;
}

// Reads the CPU's CPUID into cpu.
void fpuDetect(struct FpuCpu *cpu);

// The kernel's choice, made once by the boot core (fpuStartBoot), read-only after init.
extern struct FpuConfig fpuKernel;

// The boot core's CPUID read, the choice made into fpuKernel, and the boot core set up for it. Without avx only x87 and
// SSE are enabled in XCR0, so AVX's instructions fault: GDS's defence where its microcode is missing. May be called
// again until the first area is made.
void fpuStartBoot(bool avx);

// This core set up for config, Linux's fpu__init_cpu: CR0's TS and EM cleared, MP, NE and AM set (Linux's
// CR0_STATE); CR4's OSFXSR and OSXMMEXCPT, and OSXSAVE with XCR0 and IA32_XSS (no supervisor states) where XSAVE is
// used; the x87 reset (fninit).
void fpuStartCore(const struct FpuConfig *config);

// The registers into area, or from it, by config's method.
void fpuSave(const struct FpuConfig *config, void *area);
void fpuRestore(const struct FpuConfig *config, const void *area);

// Linux's name for the format, for its boot line: "compacted" or "standard"; "FXSAVE" for the fallback.
const char *fpuFormatName(const struct FpuConfig *config);

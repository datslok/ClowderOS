// The vector registers' saving (arch/fpu.h): the method and size Linux would choose from CPUID
// (arch/x86/kernel/fpu/xstate.c), a thread's first state (fpu/core.c's fpstate_init_fxstate: FCW 0x37f, MXCSR
// 0x1f80), and whether a return to user mode must load the registers (fpregs_state_valid).
#include "arch/fpu.h"
#include "test.h"

#include <string.h>

// CPUID leaf 0xD's components on a Zen 4 and on Intel since Skylake: AVX at 576, 256 bytes; AVX-512's opmask at 1088
// (64), ZMM_Hi256 at 1152 (512), Hi16_ZMM at 1664 (1024); none aligned to 64 in the compacted format.
static struct FpuCpu avx512Cpu(void) {
    struct FpuCpu cpu = {
        .fxsr = true,
        .xsave = true,
        .xsaveopt = true,
        .xsavec = true,
        .xsaves = true,
        .supported = 0xe7,
    };
    cpu.sizes[2] = 256;
    cpu.offsets[2] = 576;
    cpu.sizes[5] = 64;
    cpu.offsets[5] = 1088;
    cpu.sizes[6] = 512;
    cpu.offsets[6] = 1152;
    cpu.sizes[7] = 1024;
    cpu.offsets[7] = 1664;
    return cpu;
}

// x87, SSE and AVX only, as the test laptop's Kaby Lake (and MPX's two components, which Linux never enables).
static struct FpuCpu avxCpu(void) {
    struct FpuCpu cpu = avx512Cpu();
    cpu.supported = 0x1f;
    cpu.sizes[3] = 64;
    cpu.offsets[3] = 960;
    cpu.sizes[4] = 64;
    cpu.offsets[4] = 1024;
    return cpu;
}

TEST(xsavesIsChosenWhereTheCpuHasIt) {
    struct FpuCpu cpu = avx512Cpu();
    struct FpuConfig config = fpuChoose(&cpu);
    CHECK_EQUAL(config.method, FPU_XSAVES);
    CHECK_EQUAL(config.features, 0xe7ull);
    // 576, then 256, 64, 512 and 1024 packed: Linux's compacted size.
    CHECK_EQUAL(config.size, 2432u);
}

// Linux's order: XSAVES, then XSAVEC, XSAVEOPT, XSAVE; the last two in the standard format, sized to the furthest
// component's end.
TEST(eachMethodIsChosenInLinuxsOrder) {
    struct FpuCpu cpu = avx512Cpu();
    cpu.xsaves = false;
    CHECK_EQUAL(fpuChoose(&cpu).method, FPU_XSAVEC);
    CHECK_EQUAL(fpuChoose(&cpu).size, 2432u);
    cpu.xsavec = false;
    CHECK_EQUAL(fpuChoose(&cpu).method, FPU_XSAVEOPT);
    CHECK_EQUAL(fpuChoose(&cpu).size, 2688u);
    cpu.xsaveopt = false;
    CHECK_EQUAL(fpuChoose(&cpu).method, FPU_XSAVE);
    CHECK_EQUAL(fpuChoose(&cpu).size, 2688u);
}

// MPX's bounds registers (3, 4) are never enabled, as Linux dropped MPX: AVX's end, 832, is the size either way.
TEST(onlyTheUserStatesLinuxEnablesAreTaken) {
    struct FpuCpu cpu = avxCpu();
    struct FpuConfig config = fpuChoose(&cpu);
    CHECK_EQUAL(config.features, 0x7ull);
    CHECK_EQUAL(config.size, 832u);
    cpu.xsaves = cpu.xsavec = false;
    CHECK_EQUAL(fpuChoose(&cpu).size, 832u);
    // PKRU (9) and AMX (17, 18) wait for their system calls and a CPU with AMX.
    cpu.supported = 0x60207;
    CHECK_EQUAL(fpuChoose(&cpu).features, 0x7ull);
}

// A component marked to start on a 64-byte boundary in the compacted format gets its padding.
TEST(aCompactedComponentIsAlignedWhenCpuidSaysSo) {
    struct FpuCpu cpu = avx512Cpu();
    cpu.sizes[5] = 8;
    cpu.aligned64[6] = true;
    // 576 + 256 = 832, + 8 = 840, rounded to 896 for ZMM_Hi256, + 512 = 1408, + 1024 = 2432.
    CHECK_EQUAL(fpuChoose(&cpu).size, 2432u);
    cpu.aligned64[6] = false;
    CHECK_EQUAL(fpuChoose(&cpu).size, 2376u);
}

// Without XSAVE, FXSAVE's 512 bytes for x87 and SSE, Linux's "x87 FPU will use FXSAVE".
TEST(fxsaveIsTheFallback) {
    struct FpuCpu cpu = {.fxsr = true, .supported = 0xe7};
    struct FpuConfig config = fpuChoose(&cpu);
    CHECK_EQUAL(config.method, FPU_FXSAVE);
    CHECK_EQUAL(config.features, 0x3ull);
    CHECK_EQUAL(config.size, 512u);
}

static uint16_t word16(const unsigned char *area, size_t offset) {
    uint16_t value;
    memcpy(&value, area + offset, sizeof(value));
    return value;
}

static uint32_t word32(const unsigned char *area, size_t offset) {
    uint32_t value;
    memcpy(&value, area + offset, sizeof(value));
    return value;
}

static uint64_t word64(const unsigned char *area, size_t offset) {
    uint64_t value;
    memcpy(&value, area + offset, sizeof(value));
    return value;
}

// Linux's fpstate_init_fxstate: FCW 0x37f, MXCSR 0x1f80, the rest zero; the XSAVE header's bitmaps at 512 say the
// legacy area is to be read and, compacted, bit 63 and the features.
TEST(aFirstStateIsLinuxsInitState) {
    alignas(64) unsigned char area[4096];
    memset(area, 0xaa, sizeof(area));
    struct FpuCpu cpu = avx512Cpu();
    struct FpuConfig config = fpuChoose(&cpu);
    fpuInitArea(&config, area);
    CHECK_EQUAL(word16(area, 0), 0x37f);
    CHECK_EQUAL(word16(area, 2), 0);
    CHECK_EQUAL(word32(area, 24), 0x1f80u);
    CHECK_EQUAL(word64(area, 512), 0x3ull);
    CHECK_EQUAL(word64(area, 520), (1ull << 63) | 0xe7);
    CHECK_EQUAL(area[config.size - 1], 0);
    CHECK_EQUAL(area[config.size], 0xaa);
}

TEST(aStandardFormatsHeaderHasNoCompaction) {
    alignas(64) unsigned char area[4096];
    struct FpuCpu cpu = avx512Cpu();
    cpu.xsaves = cpu.xsavec = false;
    struct FpuConfig config = fpuChoose(&cpu);
    fpuInitArea(&config, area);
    CHECK_EQUAL(word64(area, 512), 0x3ull);
    CHECK_EQUAL(word64(area, 520), 0ull);
}

TEST(anFxsaveStateHasNoHeader) {
    alignas(64) unsigned char area[1024];
    memset(area, 0xaa, sizeof(area));
    struct FpuCpu cpu = {.fxsr = true};
    struct FpuConfig config = fpuChoose(&cpu);
    fpuInitArea(&config, area);
    CHECK_EQUAL(word16(area, 0), 0x37f);
    CHECK_EQUAL(word32(area, 24), 0x1f80u);
    CHECK_EQUAL(area[511], 0);
    CHECK_EQUAL(area[512], 0xaa);
}

// Linux's fpregs_state_valid: the core still holds a thread's registers only if it last loaded them here and nothing
// else was loaded since.
TEST(aCoreHoldingTheRegistersSkipsTheLoad) {
    unsigned char area[64];
    unsigned char other[64];
    struct FpuState state = {.area = area, .lastCore = 3, .needLoad = true};
    CHECK(!fpuMustLoad(&state, area, 3));
    CHECK(fpuMustLoad(&state, other, 3));
    CHECK(fpuMustLoad(&state, area, 2));
    CHECK(fpuMustLoad(&state, nullptr, 3));
    // A new thread's state names no core, so a freed area's address handed out again never matches.
    struct FpuState fresh = fpuFreshState(area);
    CHECK(fresh.needLoad);
    CHECK(fpuMustLoad(&fresh, area, 0));
}

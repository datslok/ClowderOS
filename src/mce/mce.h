// The machine-check banks (docs/research/NMI_MCE.md, MCE_INTERRUPTS.md), Linux's arch/x86/kernel/cpu/mce: set up on
// each core in Linux's order (mcheck_cpu_init), AMD's SMCA told the OS handles uncorrected errors (McaX), the errors
// left from before the reset logged (its bootlog); corrected ones by interrupt where the CPU has one (Intel's CMCI,
// AMD's counters), storms damped as Linux's, the other banks polled on the kernel's timer, the interval adapting as
// Linux's mce_timer_fn. Pure over MceOps, so the tests run it on fake MSRs and APICs. Cost: nothing while no error
// comes where every bank interrupts; else one timer wake a core each interval (5 minutes while nothing is found) and
// one MSR read an empty polled bank (two on SMCA); nothing with mce=off.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "arch/spinlock.h"
#include "lib/ratelimit.h"
#include "lib/symbols.h"
#include "log/log.h"
#include "settings/settings.h"

// The global registers (Intel SDM vol. 3 chapter 18, AMD APM vol. 2 chapter 9).
static constexpr uint32_t MSR_MCG_CAP = 0x179;
static constexpr uint32_t MSR_MCG_STATUS = 0x17a;
static constexpr uint32_t MSR_MCG_CTL = 0x17b;
// Bank i's CTL, STATUS, ADDR and MISC from 0x400 + 4i; SMCA's from 0xc0002000 + 0x10i, with CONFIG, IPID, SYND,
// DESTAT, DEADDR, SYND1 and SYND2 after them.
static constexpr uint32_t MSR_MC0_CTL = 0x400;
static constexpr uint32_t MSR_SMCA_MC0_CTL = 0xc0002000;
enum MceRegister : uint8_t {
    MCE_CTL = 0,
    MCE_STATUS = 1,
    MCE_ADDR = 2,
    MCE_MISC = 3,
    MCE_CONFIG = 4,
    MCE_IPID = 5,
    MCE_SYND = 6,
    MCE_DESTAT = 8,
    MCE_DEADDR = 9,
    MCE_MISC1 = 0xa,
    MCE_SYND1 = 0xe,
    MCE_SYND2 = 0xf,
};

// MCG_CAP: the bank count, MCG_CTL present, CMCI, software error recovery.
static constexpr uint64_t MCG_CAP_COUNT = 0xff;
static constexpr uint64_t MCG_CAP_CTL_PRESENT = 1ull << 8;
static constexpr uint64_t MCG_CAP_CMCI = 1ull << 10;
static constexpr uint64_t MCG_CAP_SER = 1ull << 24;

// Intel's CTL2, bank i's at 0x280 + i: CMCI on (bit 30) and its threshold, the corrected errors counted before it
// fires (14:0; SDM vol. 3 section 18.5).
static constexpr uint32_t MSR_MC0_CTL2 = 0x280;
static constexpr uint64_t MCI_CTL2_CMCI_EN = 1ull << 30;
static constexpr uint64_t MCI_CTL2_THRESHOLD = 0x7fff;
// Linux's CMCI_THRESHOLD, every error at once; CMCI_STORM_THRESHOLD, a little under the field's most, so a storming
// bank barely interrupts (mce/intel.c).
static constexpr uint64_t CMCI_THRESHOLD = 1;
static constexpr uint64_t CMCI_STORM_THRESHOLD = 32749;

// The local APIC's CMCI entry (its sixth LVT, there when the highest index is 6 or more) and AMD's extended LVT, four
// entries from 0x500 whose use firmware picks (Linux's APIC_EILVTn, APIC_EILVT_NR_MAX); an entry's mask bit.
static constexpr uint32_t MCE_APIC_LVT_CMCI = 0x2f0;
static constexpr unsigned MCE_APIC_LVT_CMCI_INDEX = 6;
static constexpr uint32_t MCE_APIC_EILVT0 = 0x500;
static constexpr unsigned MCE_EILVT_COUNT = 4;
static constexpr uint32_t MCE_APIC_LVT_MASKED = 1u << 16;
// MCG_STATUS: restart at RIP possible, RIP the culprit, a machine check in progress.
static constexpr uint64_t MCG_STATUS_RIPV = 1ull << 0;
static constexpr uint64_t MCG_STATUS_EIPV = 1ull << 1;
static constexpr uint64_t MCG_STATUS_MCIP = 1ull << 2;
// Intel's: this machine check came to this core only (LMCE), not broadcast to all.
static constexpr uint64_t MCG_STATUS_LMCES = 1ull << 3;

// A bank's STATUS, Linux's MCI_STATUS_* (asm/mce.h); bits 55-53 and 44-43 mean AMD's things on AMD.
static constexpr uint64_t MCI_STATUS_VAL = 1ull << 63;
static constexpr uint64_t MCI_STATUS_OVER = 1ull << 62;
static constexpr uint64_t MCI_STATUS_UC = 1ull << 61;
static constexpr uint64_t MCI_STATUS_EN = 1ull << 60;
static constexpr uint64_t MCI_STATUS_MISCV = 1ull << 59;
static constexpr uint64_t MCI_STATUS_ADDRV = 1ull << 58;
static constexpr uint64_t MCI_STATUS_PCC = 1ull << 57;
static constexpr uint64_t MCI_STATUS_S = 1ull << 56;
static constexpr uint64_t MCI_STATUS_AR = 1ull << 55;
static constexpr uint64_t MCI_STATUS_PADDRV = 1ull << 54;
static constexpr uint64_t MCI_STATUS_SYNDV = 1ull << 53;
static constexpr uint64_t MCI_STATUS_DEFERRED = 1ull << 44;
static constexpr uint64_t MCI_STATUS_POISON = 1ull << 43;

// The MCA error code, STATUS bits 15:0 but for bit 12 (corrected errors' filtering), and the SDM's codes Linux's
// grades name (asm/mce.h; SDM vol. 3 chapter 18).
static constexpr uint64_t MCACOD = 0xefff;
static constexpr uint64_t MCACOD_SCRUB = 0x00c0;
static constexpr uint64_t MCACOD_SCRUBMSK = 0xeff0;
static constexpr uint64_t MCACOD_L3WB = 0x017a;
static constexpr uint64_t MCACOD_DATA = 0x0134;
static constexpr uint64_t MCACOD_INSTR = 0x0150;

// SMCA's MCA_CONFIG: McaX (bit 32), which the OS must set or uncorrected errors bring the system down (Linux's
// smca_configure); the address's low bit given in STATUS (8), MCI_STATUS_PADDRV meaningful (11).
static constexpr uint64_t MCA_CONFIG_MCAX = 1ull << 32;
static constexpr uint64_t MCA_CONFIG_LSB_IN_STATUS = 1ull << 8;
static constexpr uint64_t MCA_CONFIG_PADDRV = 1ull << 11;
// Its interrupts (Linux's smca_configure): deferred errors can interrupt (5), how (38:37, 1 the APIC); the threshold
// interrupt there (10), on (40).
static constexpr uint64_t MCA_CONFIG_DEFERRED_INT_SUPPORTED = 1ull << 5;
static constexpr uint64_t MCA_CONFIG_DEFERRED_INT_TYPE = 3ull << 37;
static constexpr uint64_t MCA_CONFIG_DEFERRED_INT_APIC = 1ull << 37;
static constexpr uint64_t MCA_CONFIG_INT_PRESENT = 1ull << 10;
static constexpr uint64_t MCA_CONFIG_INT_EN = 1ull << 40;

// AMD's threshold counters, in a bank's MISC registers (Linux's amd.c, AMD's BKDGs and PPRs): the block is there
// (63), has a counter (62), is firmware's (61), can interrupt (60), the extended LVT entry firmware picked (55:52), the
// counter on (51), how it interrupts (50:49, 1 the APIC), it overflowed (48), the counter (43:32). The low word's top
// byte points to the next blocks; SMCA's are MISC1-4 at 0xa-0xd, older CPUs' from 0xc0000400.
static constexpr uint64_t MCI_MISC_VALID = 1ull << 63;
static constexpr uint64_t MCI_MISC_CNTP = 1ull << 62;
static constexpr uint64_t MCI_MISC_LOCKED = 1ull << 61;
static constexpr uint64_t MCI_MISC_INTP = 1ull << 60;
static constexpr uint64_t MCI_MISC_LVT_OFFSET = 0xfull << 52;
static constexpr uint64_t MCI_MISC_COUNT_EN = 1ull << 51;
static constexpr uint64_t MCI_MISC_INT_TYPE = 3ull << 49;
static constexpr uint64_t MCI_MISC_INT_APIC = 1ull << 49;
static constexpr uint64_t MCI_MISC_OVERFLOW = 1ull << 48;
static constexpr uint64_t MCI_MISC_ERR_COUNT = 0xfffull << 32;
static constexpr uint64_t MCI_MISC_BLKPTR = 0xffull << 24;
static constexpr uint32_t MSR_MCG_XBLK_ADDR = 0xc0000400;
// Linux's THRESHOLD_MAX and NR_BLOCKS; the errors a counter takes to interrupt: ours, every one, where Linux's is
// THRESHOLD_MAX (mce/amd_threshold.c says why).
static constexpr uint64_t MCE_THRESHOLD_MAX = 0xfff;
static constexpr unsigned MCE_THRESHOLD_BLOCKS = 5;
static constexpr uint64_t MCE_AMD_THRESHOLD = 1;
// Where firmware put SMCA's two interrupts in the extended LVT: the threshold's (15:12), deferred errors' (7:4).
static constexpr uint32_t MSR_CU_DEF_ERR = 0xc0000410;
// HWCR's McStatusWrEn (18): MCA registers writable, needed to clear a counter's CNTP (Linux's
// disable_err_thresholding).
static constexpr uint32_t MSR_K7_HWCR = 0xc0010015;
static constexpr uint64_t HWCR_MC_STATUS_WR_EN = 1ull << 18;

// Linux's MAX_NR_BANKS: MCG_CAP's count is 8 bits, Linux keeps 64.
static constexpr unsigned MCE_BANKS_MOST = 64;

// Linux's X86_VENDOR_* numbers, as its PROCESSOR line prints them.
enum MceVendor : uint8_t {
    MCE_VENDOR_INTEL = 0,
    MCE_VENDOR_AMD = 2,
    MCE_VENDOR_UNKNOWN = 0xff,
};

// The CPU as CPUID shows it.
struct MceCpu {
    // CPUID 1 EDX's MCE and MCA: Linux's mce_available needs both.
    bool available;
    // CPUID 0x80000007 EBX bit 3, AMD's scalable MCA (Zen).
    bool smca;
    enum MceVendor vendor;
    unsigned family;
    unsigned model;
    unsigned stepping;
    // AMD's CPUID 0x80000007 EBX bits 0 and 1, Linux's mce_flags.overflow_recov and succor: an overflowed uncorrected
    // error survivable; uncorrected errors contained, so one outside the kernel survivable.
    bool overflowRecovery;
    bool succor;
    // CPUID 1 EAX, the PROCESSOR line's.
    uint32_t signature;
    unsigned cpu;
    uint32_t apicId;
    uint32_t microcode;
    // The local APIC's highest LVT index (Linux's lapic_get_maxlvt); 0 without one.
    unsigned apicMaxLvt;
};

// How the registers are reached: the CPU's MSRs, CR4, local APIC and TSC in the kernel, fakes in the tests.
struct MceOps {
    uint64_t (*read)(void *context, uint32_t msr);
    void (*write)(void *context, uint32_t msr, uint64_t value);
    // CR4.MCE set: from now on a machine check is an #MC, not a shutdown.
    void (*enable)(void *context);
    uint32_t (*apicRead)(void *context, uint32_t reg);
    void (*apicWrite)(void *context, uint32_t reg, uint32_t value);
    uint64_t (*readTsc)(void *context);
};

// What every core shares: the lock over claiming CMCI banks (Linux's cmci_discover_lock), as a bank two cores see is
// claimed by one; which vector each extended LVT entry carries on every core (Linux's eilvt_offsets); Linux's
// pr_info_once of a BIOS threshold of 0.
struct MceShared {
    struct SpinLock lock;
    uint32_t eilvt[MCE_EILVT_COUNT];
    bool biosZeroThresholdSaid;
};

// A bank's storm tracking, Linux's storm_bank (mce/internal.h): a bit a second, 1 where a corrected error was seen.
struct MceStormBank {
    uint64_t history;
    uint64_t timestamp_ns;
    bool inStorm;
    // CMCI would not turn on: polled, never in a storm.
    bool pollOnly;
};

// Linux's storm thresholds: a storm when 5 of the last 64 s saw an error; over after 30 polls (a second apart) saw
// none.
static constexpr unsigned MCE_STORM_BEGIN = 5;
static constexpr unsigned MCE_STORM_END_POLLS = 30;
static constexpr uint64_t MCE_STORM_POLL_NS = 1'000'000'000;

// Linux's mca_config, from the command line: mce= (each word adds, as Linux's mcheck_enable), nomce, and
// mce.check_interval=, ours: Linux sets check_interval in sysfs, which comes later; its dot makes Linux ignore it as a
// module's. A number is the Monarch's timeout in µs (mce/rendezvous.c). Words for later steps are kept for them:
// no_lmce (local machine checks), recovery (the #MC's copy from user memory, phase 4).
struct MceConfig {
    int disabled;
    // -1 until the CPU decides (Linux's default: on but for old CPUs), else 0 or 1.
    int bootlog;
    bool dontLogCe;
    bool ignoreCe;
    bool printAll;
    bool cmciDisabled;
    bool lmceDisabled;
    bool biosCmciThreshold;
    bool recovery;
    int monarchTimeout_us;
    int checkInterval_s;
};

// Linux's INITIAL_CHECK_INTERVAL, 5 minutes; the poll's shortest interval, Linux's HZ/100.
static constexpr int MCE_CHECK_INTERVAL_S = 5 * 60;
static constexpr uint64_t MCE_POLL_SHORTEST_NS = 10'000'000;

// Linux's defaults: -1 for what the CPU decides.
static constexpr struct MceConfig MCE_CONFIG_DEFAULT = {
    .bootlog = -1,
    .monarchTimeout_us = -1,
    .checkInterval_s = MCE_CHECK_INTERVAL_S,
};

extern struct MceConfig mceConfig;
extern const struct SettingsTable mceSettings;

struct MceBank {
    // What CTL is written with: all ones but for the quirks; 0, never polled.
    uint64_t ctl;
    // CTL read back non-zero: the bank is there.
    bool init;
    // SMCA's: the address's low bit in STATUS, PADDRV meaningful.
    bool lsbInStatus;
    bool paddrv;
};

// One error, Linux's struct mce as far as it is filled yet: no TIME without a real-time clock, no SOCKET without the
// topology (the SMP step), no PPIN.
struct MceRecord {
    uint64_t status;
    uint64_t mcgStatus;
    uint64_t addr;
    uint64_t misc;
    uint64_t synd;
    uint64_t synd1;
    uint64_t synd2;
    uint64_t ipid;
    uint64_t tsc;
    // Where the #MC came, when MCG_STATUS says RIP means something (RIPV or EIPV); 0 from the poll.
    uint64_t ip;
    uint16_t cs;
    unsigned bank;
    // Linux's MCE_CHECK_DFR_REGS: an SMCA deferred error, read from DESTAT and DEADDR.
    bool deferredRegisters;
};

// Linux's severity_level (mce/internal.h): how bad an error is, worst last. UCNA, uncorrected but needing no action,
// is DEFERRED's grade.
enum MceSeverity : uint8_t {
    MCE_NO_SEVERITY,
    MCE_DEFERRED_SEVERITY,
    MCE_UCNA_SEVERITY = MCE_DEFERRED_SEVERITY,
    MCE_KEEP_SEVERITY,
    MCE_SOME_SEVERITY,
    MCE_AO_SEVERITY,
    MCE_UC_SEVERITY,
    MCE_AR_SEVERITY,
    MCE_PANIC_SEVERITY,
};

// Where the error hit, Linux's error_context: user code, the kernel, or kernel code that can recover from it.
enum MceContext : uint8_t {
    MCE_IN_KERNEL = 1,
    MCE_IN_USER = 2,
    MCE_IN_KERNEL_RECOV = 3,
};

// A core's banks: Linux's per-cpu mce_banks_array, mce_num_banks and mce_next_interval; its interrupts' banks and
// storms.
struct MceCore {
    const struct MceOps *ops;
    void *context;
    struct MceCpu cpu;
    const struct MceConfig *config;
    struct MceShared *shared;
    // Where records are printed, and the time for the rate limits.
    struct Log *log;
    uint64_t (*clock_ns)(void);
    unsigned bankCount;
    bool ser;
    bool bootlog;
    struct MceBank banks[MCE_BANKS_MOST];
    uint64_t interval_ns;
    // Linux's "mcelog --ascii" hint, rate-limited.
    struct RateLimit mcelogHint;
    // Linux's "MCE records pool full!", rate-limited.
    struct RateLimit poolFull;
    uint64_t logged;
    // RIP named in the records' lines; nullptr for none.
    const struct SymbolTable *symbols;
    // Linux's MCE_EXCEPTION count: every #MC taken.
    uint64_t exceptions;
    // Linux's records pool: what an #MC logged, printed once it has returned (mceDrain), as the #MC may not write the
    // log. One #MC queues at most one record a bank. Indices count up for ever; the #MC alone moves tail, the drain
    // alone head, so neither needs a lock (the #MC cannot come twice at once: a second shuts the core down).
    struct MceRecord pending[MCE_BANKS_MOST];
    unsigned pendingHead;
    unsigned pendingTail;
    unsigned lost;
    // A bit a bank. The timer polls pollBanks (Linux's mce_poll_banks); the threshold interrupt (CMCI, AMD's counters)
    // reads thresholdBanks (Linux's mce_banks_owned, thr_intr_banks), AMD's deferred interrupt deferredBanks
    // (dfr_intr_banks). coveredBanks need no poll: every error they can hold interrupts.
    uint64_t pollBanks;
    uint64_t thresholdBanks;
    uint64_t deferredBanks;
    uint64_t coveredBanks;
    bool cmci;
    // AMD's threshold interrupt has its extended LVT entry, as has the deferred one (Linux's thr_intr_en, dfr_intr_en).
    bool amdThresholdInterrupt;
    bool amdDeferredInterrupt;
    // Each owned CMCI bank's threshold outside a storm (Linux's cmci_threshold).
    uint16_t cmciThreshold[MCE_BANKS_MOST];
    // AMD's counter blocks set up, a bit a block, and those of them that can interrupt (Linux's threshold_block's
    // interrupt_capable), so a bank's counters are set again once it is cleared, and quietened in a storm.
    uint8_t amdBlocks[MCE_BANKS_MOST];
    uint8_t amdInterruptBlocks[MCE_BANKS_MOST];
    struct MceStormBank storms[MCE_BANKS_MOST];
    unsigned stormyBanks;
    // Intel's broadcast #MC's meeting, shared by every core; nullptr for none, each core then deciding alone.
    struct MceRendezvous *rendezvous;
    // Linux's per-cpu hw_errs_seen: the worst error this core's last broadcast #MC found, which the Monarch grades.
    enum MceSeverity seenSeverity;
    struct MceRecord seen;
};

// How the rendezvous reaches the cores: core number's banks (nullptr for a core without), whether it is online and
// how many are (Linux's cpu_online_mask, num_online_cpus: a stopped core is offline), the kernel's clock, and the
// pause between looks (Linux's ndelay(SPINUNIT)).
struct MceRendezvousOps {
    struct MceCore *(*core)(unsigned number);
    bool (*online)(unsigned number);
    unsigned (*onlineCount)(void);
    uint64_t (*now)(void);
    void (*relax)(void);
};

// Intel's broadcast #MC reaches every core at once; they meet as Linux's mce_start and mce_end, the first to arrive
// (the Monarch) grading every core's worst error for one verdict (docs/research/NMI_CORES.md). Shared by every core.
// Cost: nothing until a broadcast #MC; a bit a possible core.
struct MceRendezvous {
    const struct MceRendezvousOps *ops;
    unsigned possible;
    // possible bits, Linux's mce_missing_cpus: the cores not yet arrived, all set between #MCs (mceRendezvousInit).
    uint64_t *missing;
    // Linux's mce_callin (the cores arrived, each one's order its count: 1 is the Monarch), mce_executing (whose
    // turn to scan; past the online count, the Monarch's to reign), global_nwo (cores that must panic) and
    // mce_panicked (cores that reached the #MC's panic).
    int callin;
    int executing;
    int globalNwo;
    int panicked;
};

// Sets missing's possible bits, as Linux's CPU_MASK_ALL: before any core takes an #MC.
void mceRendezvousInit(struct MceRendezvous *rendezvous);

// Linux's monarch_timeout in ns: mce=<µs> when given; else 1 s on Intel from the Core Yonah (family 6 model 0xe),
// whose #MC is broadcast, 0 (no rendezvous) on other CPUs.
uint64_t mceMonarchTimeout_ns(const struct MceCore *core);

// Linux's mce_poll flags (MCP_*): the TSC read, as an interrupt's poll does; uncorrected errors logged too, as at
// boot; records queued, without mce_log's line.
enum : unsigned {
    MCE_POLL_TIMESTAMP = 1u << 0,
    MCE_POLL_UC = 1u << 1,
    MCE_POLL_QUEUE_LOG = 1u << 2,
};

// Linux's mcheck_cpu_init on this core: false, nothing touched, with mce=off or without MCE and MCA; else the banks
// counted, MCG_CTL set, SMCA configured, the leftovers logged (with bootlog), each bank enabled and cleared, CR4.MCE
// set. core's ops, context, cpu, config, log and clock filled by the caller.
bool mceStartCore(struct MceCore *core);

// Once mceStartCore has started core and its local APIC runs (as Linux's comes up before its banks): Linux's
// mce_intel_feature_init's CMCI and mce_amd_feature_init's interrupts, the banks they cover taken off the poll; then
// our line, the banks, how many interrupt, how the others are polled.
void mceStartInterrupts(struct MceCore *core);

// Linux's machine_check_poll over the banks set in banks: each bank's storm tracked; what is to be logged printed with
// Linux's lines, then cleared. How many were logged.
unsigned mcePollBanks(struct MceCore *core, unsigned flags, uint64_t banks);

// The timer's poll: pollBanks.
unsigned mcePoll(struct MceCore *core, unsigned flags);

// Linux's intel_threshold_interrupt and amd_threshold_interrupt: thresholdBanks polled, the TSC read.
unsigned mceThresholdInterrupt(struct MceCore *core);

// Linux's amd_deferred_error_interrupt: deferredBanks polled, the TSC read.
unsigned mceDeferredInterrupt(struct MceCore *core);

// How long after now the timer's next poll is due: each second while a bank storms, else the interval; never (0) when
// no bank needs polling, or with mce=ignore_ce. Where we differ: Linux's timer runs every check interval even when
// every bank interrupts, polling nothing; ours stops, so an idle core is not woken.
uint64_t mcePollDelay(const struct MceCore *core);

// After the timer's poll, Linux's mce_timer_fn: the interval halved when it logged something, else doubled (as
// mceNextInterval); kept while a bank storms.
void mcePolled(struct MceCore *core, bool logged);

// The poll's next interval, Linux's mce_timer_fn: halved down to 10 ms after it logged something, else doubled up to
// mce.check_interval.
uint64_t mceNextInterval(uint64_t interval_ns, bool logged, uint64_t longest_ns);

// Linux's error_context: user mode by CS's ring; the kernel when RIP cannot be trusted (not both RIPV and EIPV); else
// the kernel's recoverable code when recoverable says RIP is in it (Linux's copies from user memory and MCE-safe
// exception-table entries: none until processes, phase 4).
enum MceContext mceErrorContext(const struct MceRecord *record, bool recoverable);

// Linux's mce_severity: AMD's checks (its PPRs' "Machine Check Error Handling"), else Intel's table (severity.c),
// first matching rule wins. exception: graded inside an #MC. *message, when message is not nullptr, says why: always
// on Intel, only for a panic on AMD, as Linux's.
enum MceSeverity mceSeverity(const struct MceCore *core, const struct MceRecord *record, enum MceContext context,
                             bool exception, const char **message);

// What the #MC interrupted: RIP and CS from its frame, whether RIP is in code that recovers from a machine check
// (none until phase 4), and the TSC on entry.
struct MceRegisters {
    uint64_t ip;
    uint16_t cs;
    bool recoverable;
    uint64_t tsc;
};

// Why an #MC must panic: Linux's mce_panic(msg, final, exp). final is the error that decided it, absent for an
// unknown source, found by finalCore (another core's, when the Monarch grades); reason is its grade's message.
// waitForPanic: another core's #MC already panics, so this core waits 5 s for it before its own panic (Linux's
// wait_for_panic), printing no records. notResponding: a rendezvous timed out with cores missing, whom Linux names
// first.
struct McePanic {
    const char *message;
    const char *reason;
    struct MceRecord final;
    struct MceCore *finalCore;
    bool hasFinal;
    bool waitForPanic;
    bool notResponding;
};

// Linux's PANIC_TIMEOUT: a core whose #MC finds another's already panicking waits this long, interrupts on (so the
// panic's stop vector reaches it), before panicking itself.
static constexpr uint64_t MCE_PANIC_WAIT_NS = 5'000'000'000;

// Linux's do_machine_check on core: banks graded; with a fatal one, false and *verdict filled, the banks left as found
// for the firmware and the next boot's bootlog. Else the signalled errors queued for mceDrain, their banks cleared,
// MCG_STATUS written 0 (clearing MCIP, so the next #MC does not shut the core down), and true. Intel's broadcast #MC
// first meets every online core (MceRendezvous), the banks scanned one core at a time, the Monarch's verdict for all;
// an offline core leaves it at once when it can go on (RIPV), as Linux's mce_check_crashing_cpu.
bool mceHandle(struct MceCore *core, const struct MceRegisters *registers, struct McePanic *verdict);

// Whether records wait for mceDrain.
bool mcePending(const struct MceCore *core);

// The records the #MC queued, printed in Linux's lines (its mce_gen_pool_process), from outside the #MC.
void mceDrain(struct MceCore *core);

// Linux's mce_panic before its panic(), on log: the cores missing from a timed-out rendezvous; then, unless waiting
// for another core's panic, the records not yet printed (every core's, with a rendezvous), corrected ones first, then
// uncorrected ones but the final, then the final, then "Machine check: <reason>".
void mcePanicReport(struct MceCore *core, const struct McePanic *verdict, struct Log *log);

// Linux's round_jiffies for a poll due at deadline_ns: to a whole second, down when less than a quarter past it, else
// up, so a core's wakes bunch together; each core skewed by 3 ms (3 jiffies at HZ 1000) so cores do not all wake at
// once. deadline_ns itself when the rounded time would not be after now_ns.
uint64_t mceRoundDeadline(uint64_t deadline_ns, uint64_t now_ns, unsigned cpu);

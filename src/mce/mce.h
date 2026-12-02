// The machine-check banks (docs/research/NMI_MCE.md), Linux's arch/x86/kernel/cpu/mce: set up on each core in
// Linux's order (mcheck_cpu_init), AMD's SMCA told the OS handles uncorrected errors (McaX), the errors left from
// before the reset logged (its bootlog), then polled for corrected ones on the kernel's timer, the interval adapting as
// Linux's mce_timer_fn. Pure over MceOps, so the tests run it on fake MSRs. Cost: one timer wake a core each interval
// (5 minutes while nothing is found) and one MSR read an empty bank (two on SMCA); nothing with mce=off or
// mce=ignore_ce.
#pragma once

#include <stddef.h>
#include <stdint.h>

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
    MCE_SYND1 = 0xe,
    MCE_SYND2 = 0xf,
};

// MCG_CAP: the bank count, MCG_CTL present, software error recovery.
static constexpr uint64_t MCG_CAP_COUNT = 0xff;
static constexpr uint64_t MCG_CAP_CTL_PRESENT = 1ull << 8;
static constexpr uint64_t MCG_CAP_SER = 1ull << 24;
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
};

// How the registers are reached: the CPU's MSRs and CR4 in the kernel, fakes in the tests.
struct MceOps {
    uint64_t (*read)(void *context, uint32_t msr);
    void (*write)(void *context, uint32_t msr, uint64_t value);
    // CR4.MCE set: from now on a machine check is an #MC, not a shutdown.
    void (*enable)(void *context);
};

// Linux's mca_config, from the command line: mce= (each word adds, as Linux's mcheck_enable), nomce, and
// mce.check_interval=, ours: Linux sets check_interval in sysfs, which comes later; its dot makes Linux ignore it as a
// module's. Words for later steps are kept for them: no_cmci, no_lmce and bios_cmci_threshold (CMCI's step), recovery
// (the #MC's copy from user memory, phase 4), a number (the Monarch's timeout in µs, the SMP step).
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

// A core's banks: Linux's per-cpu mce_banks_array, mce_num_banks and mce_next_interval.
struct MceCore {
    const struct MceOps *ops;
    void *context;
    struct MceCpu cpu;
    const struct MceConfig *config;
    // Where records are printed, and the time for the rate limits.
    struct Log *log;
    uint64_t (*clock_ns)(void);
    unsigned bankCount;
    bool ser;
    bool bootlog;
    struct MceBank banks[MCE_BANKS_MOST];
    uint64_t interval_ns;
    // Linux's "Machine check events logged" at most twice a minute, and its "mcelog --ascii" hint rate-limited.
    struct RateLimit eventsLogged;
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
};

// Linux's mce_poll flags (MCP_*): uncorrected errors logged too, as at boot.
enum : unsigned {
    MCE_POLL_UC = 1u << 1,
};

// Linux's mcheck_cpu_init on this core: false, nothing touched, with mce=off or without MCE and MCA; else the banks
// counted, MCG_CTL set, SMCA configured, the leftovers logged (with bootlog), each bank enabled and cleared, CR4.MCE
// set. core's ops, context, cpu, config, log and clock filled by the caller.
bool mceStartCore(struct MceCore *core);

// Linux's machine_check_poll over every bank: what is to be logged printed with Linux's lines, then cleared. How many
// were logged.
unsigned mcePoll(struct MceCore *core, unsigned flags);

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
// unknown source; reason is its grade's message.
struct McePanic {
    const char *message;
    const char *reason;
    struct MceRecord final;
    bool hasFinal;
};

// Linux's do_machine_check on core, one core: banks graded; with a fatal one, false and *verdict filled, the banks
// left as found for the firmware and the next boot's bootlog. Else the signalled errors queued for mceDrain, their
// banks cleared, MCG_STATUS written 0 (clearing MCIP, so the next #MC does not shut the core down), and true.
// Intel's broadcast #MC is decided as Linux's Monarch decides it with one core; the rendezvous of all cores comes with
// the SMP step.
bool mceHandle(struct MceCore *core, const struct MceRegisters *registers, struct McePanic *verdict);

// Whether records wait for mceDrain.
bool mcePending(const struct MceCore *core);

// The records the #MC queued, printed in Linux's lines (its mce_gen_pool_process), from outside the #MC.
void mceDrain(struct MceCore *core);

// Linux's mce_panic before its panic(), on log: the records not yet printed, corrected ones first, then uncorrected
// ones but the final, then the final, then "Machine check: <reason>".
void mcePanicReport(struct MceCore *core, const struct McePanic *verdict, struct Log *log);

// Linux's round_jiffies for a poll due at deadline_ns: to a whole second, down when less than a quarter past it, else
// up, so a core's wakes bunch together; each core skewed by 3 ms (3 jiffies at HZ 1000) so cores do not all wake at
// once. deadline_ns itself when the rounded time would not be after now_ns.
uint64_t mceRoundDeadline(uint64_t deadline_ns, uint64_t now_ns, unsigned cpu);

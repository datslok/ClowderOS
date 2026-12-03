# NMIs across cores

How Linux stops the other cores on a panic, takes a backtrace of every core, and meets all cores in Intel's broadcast machine check; then our plan. The single-core NMI entry and machine checks: `NMI_MCE.md`.

## Sources

Linux master, read Dec 3 2026: `kernel/panic.c`, `arch/x86/kernel/smp.c`, `reboot.c`, `process.c` (`stop_this_cpu`), `lib/nmi_backtrace.c`, `arch/x86/kernel/apic/hw_nmi.c`, `arch/x86/kernel/cpu/mce/core.c`. Not read: the sysrq, hung-task, RCU-stall and softlockup callers of the backtrace.

## Stopping the other cores on panic [read]

- **`vpanic`, in order:** interrupts off; `panic_cpu` claimed by one `atomic_try_cmpxchg` from `PANIC_CPU_INVALID`; a core that loses calls `panic_smp_self_stop` (`while (1) cpu_relax();`); then "Kernel panic - not syncing: %s", `dump_stack`, kdump; then `panic_other_cpus_shutdown` (all-core backtraces first, only when `panic_print` asks: off by default) and `smp_send_stop`; notifiers, `kmsg_dump`; last `console_flush_on_panic`, with the comment "We may have ended up stopping the CPU holding the lock".
- **An NMI that panics** (`nmi_panic`) while another core panics stops itself instead.
- **`native_stop_other_cpus(wait)`:** `stopping_cpu` claimed by `atomic_try_cmpxchg` from -1, so only the first caller goes on; the others return at once.
  - Every other online core sent `REBOOT_VECTOR` (`apic_send_IPI_allbutself`); up to 1 s ("Don't wait longer than a second for IPI completion"), `udelay(1)` a turn, for `cpus_stop_mask` to empty.
  - Cores still in the mask, unless the boot option `nonmi_ipi`: `"Shutting down cpus with NMI"`, an NMI to each; 10 ms, or forever when `wait`.
  - Then the stopping core itself: `disable_local_APIC`, `mcheck_cpu_clear`.
- **The handlers:** `sysvec_reboot`: EOI, virtualisation off, `stop_this_cpu`. The NMI one (`smp_stop_nmi_callback`, `NMI_LOCAL`, `NMI_FLAG_FIRST`, "smp_stop") the same without the EOI, ignoring the stopping core.
- **`stop_this_cpu`:** interrupts off, the core marked offline, `disable_local_APIC`, `mcheck_cpu_clear`, `wbinvd` only when caches may be incoherent (SME), its bit cleared from `cpus_stop_mask`, then `for (;;) native_halt();`. A soft-disabled APIC still takes NMIs (its comment).
- **kdump's way** (`nmi_shootdown_cpus`, `reboot.c`): straight to an NMI to all but self, a count of cores waited on for 1 s by `mdelay(1)`; once only. Not the panic's default.

## Backtraces of every core [read]

- **`nmi_trigger_cpumask_backtrace(mask, exclude)`:** one at a time, by `test_and_set_bit` on `backtrace_flag` (a second caller returns: "double cpu dump infos"). The caller's own trace taken directly; `"Sending NMI from CPU %d to CPUs %*pbl:"`; an NMI to the rest of the mask (`__apic_send_IPI_mask(mask, NMI_VECTOR)`).
- **The wait:** `NMI_BT_TIMEOUT_SEC` 10, `mdelay(1)` a turn; then `"After 10 seconds, these CPUS still haven't responded to the NMI: %*pbl"`; the flag released.
- **Each core** (`nmi_cpu_backtrace`, an `NMI_LOCAL` handler "arch_bt"): when in the mask, `"NMI backtrace for cpu %d"` and `show_regs`, or `"NMI backtrace for cpu %d skipped: idling at %pS"` for an idle core unless `backtrace_idle` (off); its bit cleared; NMI_HANDLED.
- **Callers read:** panic, when `panic_print` has the all-backtraces bit (`SYS_INFO_ALL_BT`; default 0, so not), and `oops_enter` with `kernel.oops_all_cpu_backtrace` (0).
- **Read Dec 3, the lines and levels** (`lib/nmi_backtrace.c`): `pr_info` "Sending NMI from CPU %d to CPUs %*pbl:" before the NMIs; `pr_warn` "After 10 seconds, these CPUS still haven't responded to the NMI: %*pbl", then `nmi_backtrace_stall_check`, whose `pr_alert` lines on why exist only with `CONFIG_NMI_CHECK_CPU` (`arch/x86/kernel/nmi.c`); `pr_warn` for both "NMI backtrace for cpu %d" lines. The mask is copied in afresh each request (`cpumask_copy`); `backtrace_idle` is a `module_param`, bool, 0644. The handler: `register_nmi_handler(NMI_LOCAL, nmi_cpu_backtrace_handler, 0, "arch_bt")` (`apic/hw_nmi.c`). `cpu_in_idle(pc)`: `__cpuidle_text_start <= pc < __cpuidle_text_end` (`kernel/sched/idle.c`).
- **The panic's settings** (`kernel/panic.c`, `lib/sys_info.c`, `include/linux/sys_info.h`): bits tasks 0x1, mem 0x2, timers 0x4, locks 0x8, ftrace 0x10, console replay 0x20 (no name), all_bt 0x40, blocked_tasks 0x80. `panic_sys_info=` (`__setup`) and its sysctl replace `panic_print` with `sys_info_parse_param`'s mask: unknown names skipped silently, the first empty name ends the list. `panic_print=` (a `__core_param_cb`, `param_set_ulong`) and its sysctl say `pr_info_once("Kernel: The 'panic_print' parameter is now deprecated. Please use 'panic_sys_info' and 'panic_console_replay' instead.\n")` when set, not at panic. `panic_other_cpus_shutdown` backtraces all but itself when its own stack was printed (`trigger_allbutcpu_cpu_backtrace`), then `smp_send_stop`.

## Intel's machine-check rendezvous [read, `mce/core.c`]

- **When:** Intel and Zhaoxin broadcast an #MC to every core unless MCG_STATUS's LMCES says it is local; AMD's is always local, and a local #MC skips the rendezvous. `monarch_timeout` is µs, -1 until set: 1 s (`USEC_PER_SEC`) on Intel from Core Yonah, Zhaoxin and Centaur; 0 (no rendezvous) otherwise.
- **`mce_start`:** this core's `no_way_out` added to `global_nwo`; `order = atomic_inc_return(&mce_callin)`, "First CPU becomes Monarch"; its bit cleared from `mce_missing_cpus`. Every core spins (`ndelay(100)`, `SPINUNIT`) until `mce_callin` equals the online cores, else "Timeout: Not all CPUs entered broadcast exception handler". The Monarch sets `mce_executing` to 1; the others spin until it reaches their order ("Timeout: Subject CPUs unable to finish machine check processing"). Each takes `global_nwo` back as its `no_way_out`.
- **Then each core scans its own banks, one at a time in order.** `mce_end` increments `mce_executing`. The Monarch waits until it passes the online count ("Timeout: Monarch CPU unable to finish machine check processing"), runs `mce_reign` (the worst grade of every core: panic "Fatal machine check", or "Fatal machine check from unknown source" when nobody found anything), then zeroes the counters and refills `mce_missing_cpus`. The others wait for `mce_executing` to be 0 ("Timeout: Monarch CPU did not finish machine check processing").
- **`mce_timed_out`:** if another core already panicked, `wait_for_panic` (5 s, `PANIC_TIMEOUT`, then "Panicing machine check CPU died"); with timeout 0, return; when the time is spent, `"CPUs not responding to MCE broadcast (may include false positives): %*pbl"` and `mce_panic(msg)`. A failed `mce_end` with `no_way_out` panics "Fatal machine check on current CPU".
- **Offline and stopped cores** (`mce_check_crashing_cpu`): an offline core, or any core but the crashing one during a crash, clears MCG_STATUS and returns when RIPV is set; it never joins.

## The plan

- **Stop on panic, Linux's panic path:** a `panicCore` claimed by one compare-and-swap; a loser halts. The winner sends the stop vector (Linux's `REBOOT_VECTOR`) to every online core, 1 s; NMIs to those left, 10 ms. A stopped core: interrupts off, offline, APIC soft-disabled, its machine-check interrupts off, halted for good. Then the report is written, then the consoles. `nonmi_ipi` as Linux's. Why not kdump's NMI-first: a stop interrupt lands only between instructions with interrupts on, never inside a log write; the NMI is for cores that do not answer.
- **Online cores:** a bitmap of online cores, as Linux's `cpu_online_mask`; the stop and backtrace masks sized by the possible cores.
- **Backtraces:** Linux's trigger, flag, 10 s wait and lines; each core's trace into its NMI-safe deferred log; `panic_print`'s all-backtraces bit; idle cores skipped as Linux's.
- **Rendezvous:** Linux's counters and timeouts on the kernel's clock; the Monarch grades every core's worst; stopped cores do not join.
- **Cost:** nothing until a panic, a backtrace request or a broadcast #MC: no timers, a bit a core in each mask.
- **Tests:** unit, the election, the fallback to NMIs, the backtrace guard and timeout, the rendezvous's order and timeouts, all on a fake clock and a fake sender. Boot, with `--smp 4`: a panic stops all; a core spinning with interrupts off takes the NMI; a backtrace of all; QEMU's broadcast `mce -b` on an Intel `-cpu`.

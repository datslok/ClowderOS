# Threads

Covers: `src/sched/`, `src/arch/switch.c`, `src/arch/switch.h`, `src/arch/switch_stacks.S`, `src/lib/list.h`, `src/init/thread_tests.c`, `src/init/thread_tests.h`

Kernel threads, the switch between them and EEVDF's queue, the scheduler's first two stages (`ROADMAP.md`; the plan and its sources: `docs/research/SCHEDULER.md`). For now a thread stays on the core that woke it, and ready threads take turns in the order they became ready: EEVDF's queue is built and tested but not yet wired to the cores, which is the next stage with the slice's timer and preemption. Tests: `tests/switch_test.c`, `tests/thread_test.c`, `tests/list_test.c`, `tests/fair_test.c`, and three boot tests (`docs/architecture/boot-tests.md`):

- **`boot-threads-test`**, on 2 cores so the other adopts its idle thread too: three threads take three turns each in order on the boot core, exit and are freed; three more take two stacks from the cache.
- **`boot-thread-panic-test`:** a panic in a thread, its call trace `panicInThread`, `threadStart`, `archThreadStart` and nothing past it.
- **`boot-thread-overflow-test`:** a thread recursing into its guard page, named as the boot stack's overflow (`TASK stack guard hit`, RIP in `overflowThreadStack`), never at the boot stack's `ffffffff` addresses.

## A thread

- **Its stack:** `KERNEL_STACK_SIZE`, 16 KiB, Linux's `THREAD_SIZE`, as every core's and the boot's; from `vzalloc`, so the guard page vmalloc leaves after every range lies below it. Linux's `STACK_END_MAGIC` (`0x57AC6E9D`) at its lowest word is checked at each switch away, Linux's words if not: `corrupted stack end detected inside scheduler`.
- **Its struct** (`struct Thread`, from `kzalloc`): the saved stack pointer, the stack, its state (ready, running, dead), its place on the ready list, its queue, the function and argument it runs, and a name of at most 15 characters, Linux's `TASK_COMM_LEN`.
- **A core's own context** becomes its idle thread at the core's start (`schedStartCore`), named as Linux's, swapper/0 on the boot core, on the stack it already runs on: the boot's or the one the trampoline gave it. Its bounds come from the stack watch (`irq/exceptions.h`).
- **`currentThread()`** is the running thread, read from this core's run queue through GS: Linux's `current`.

## The switch

- **`archSwitchStacks`** (`arch/switch_stacks.S`), Linux's `__switch_to_asm`: pushes the six registers the C ABI says a callee keeps (rbp, rbx, r12-r15), saves the stack pointer in the old thread, loads the new one's, pops its six and returns on its stack. The others need no saving: the switch is a call, so its caller already counts them lost. Nothing else changes: kernel threads share the kernel's tables, so CR3 stays; FS, GS and the FPU wait for user mode.
- **A new thread's first frame** (`archSwitchFrameInit`), Linux's `inactive_task_frame`: the switch returns into `archThreadStart` with the start function in rbx and its argument in r12, as Linux's `ret_from_fork_asm`; 16 bytes are left above it, so the start's call is made with the stack aligned as the ABI wants. Its frame pointer is 0, so a call trace in a thread ends at `archThreadStart`.
- **The scheduler's start** (`threadStart`) finishes the switch, turns interrupts on (the switch runs with them off) and calls the thread's function; when it returns, the thread exits.
- **Typed and sized in ELF** (`FUNCTION`, `END` in the assembly, under `__ELF__`): a call trace names the assembly's two functions; the Windows tests assemble the same file without them.

## A core's run queue

- **Ready threads** on an intrusive list (`lib/list.h`, Linux's `list_head`): `threadWake` adds at the tail, `threadYield` puts the running thread behind them and runs the first; with none ready nothing changes. The idle thread runs when nothing else is ready and is never on the list.
- **Exiting:** the thread is marked dead and the next one, once on its own stack, gives back the dead one's stack and struct (`finishSwitch`, Linux's `finish_task_switch`): nothing can free the stack it runs on.
- **The stack cache:** two freed stacks kept a core, Linux's `NR_CACHED_STACKS`, as vmalloc is slow and enough vfrees force a TLB flush; a reused one is cleared, as Linux clears it, so no stale pointers survive. More than two go back by `vfree`.
- **The stack watch:** once on a new thread's stack the scheduler names it to the exceptions' watch (`exceptionsWatchTask`, two stores), so an overflow into its guard page is reported as the boot stack's is: `BUG: TASK stack guard page was hit at`, and the panic's call trace is bounded by the thread's stack.
- **Pure:** `sched/thread.c` takes its memory and reports through `struct ThreadMemory`, so the Windows tests run real threads on heap stacks through the same assembly (declared `sysv_abi`, the kernel's convention anyway); `sched/kernel_sched.c` gives it vmalloc, kmalloc, the panic and the watch.

## EEVDF's queue

`sched/fair.c`, Linux master's fair class on one flat queue a core, each function naming the Linux one it follows; Linux's features fixed at their defaults (`PLACE_LAG`, `PLACE_DEADLINE_INITIAL`, `PLACE_REL_DEADLINE`, `RUN_TO_PARITY`, `PREEMPT_SHORT`, `DELAY_DEQUEUE`, `DELAY_ZERO`). Pure: the caller passes the time and holds the lock.

- **Weights:** Linux's table by nice, 1024 at nice 0, 88761 at -20, 15 at 19; SCHED_IDLE 3. Unscaled: Linux multiplies them by 1024 again for cgroup shares, which a flat queue does not need, so the sums keep 10 bits more room and Linux's overflow fallback (`PARANOID_AVG`) and its moving v0 to a heavy thread joining are not needed.
- **Virtual time:** run time x 1024 / weight, as a multiply by Linux's 2^32 / weight in one 128-bit product (no divide); off by at most 1/48388 relative, as Linux's.
- **V:** the weighted average of every queued v, the running thread's included, kept as the sum of (v - v0) w and the sum of w; reading it moves v0 to it (Linux's `avg_vruntime`), rounded down so a thread at V is eligible.
- **Eligible:** lag >= 0, compared as sum >= (v - v0) x weights in 128 bits, no division.
- **The tree:** by deadline, each node keeping its subtree's smallest v and smallest and largest slice (`lib/rbtree.h`'s augmentation). The pick takes the leftmost if eligible; else it walks down, left while the left subtree holds an eligible thread, this node if eligible, else right.
- **The running thread** is out of the tree; it keeps the core to its deadline (`RUN_TO_PARITY`), or for the shortest queued slice if shorter and then only while owed time (`PREEMPT_SHORT`). Alone, it is never asked to stop.
- **Placement:** a new thread at V with half a slice's deadline; a woken one with the lag it slept with, clamped to the largest queued slice plus 1 ms (Linux's tick at HZ 1000) and inflated by (W + w) / W so it comes out the same; one moved between queues keeps its deadline relative to its v.
- **Delayed dequeue:** a thread sleeping while it owes time stays queued, marked, until the pick reaches it, then leaves; woken before, it comes back owing what it slept with, never more, and owed nothing.
- **Slices:** the base 0.70 ms x (1 + log2(min(cores, 8))); a thread may ask for 100 us to 100 ms.
- **Tested** against a brute-force pick by the definition over random runs, the tree's values after every change, and the paper's bound in a second of eight mixed threads: every lag, as an ideal fluid share less the run time had, within -r_max < lag < max(r_max, q).
- **Not yet:** wake-up preemption and the next-buddy pick (stage 4), reweighting a queued thread (with `sched_setattr`).

## Cost

A pick, wake or sleep is O(log n), n the core's queued threads: a walk down the tree and its rebalancing, each step a few multiplies. A thread's place costs its `struct FairEntity`, 120 bytes.

A switch is twelve register moves, two stack-pointer moves and the bookkeeping, with interrupts off across it. A thread costs its 16 KiB stack, the guard page's address range and its struct; a core costs two cached stacks at most once threads have exited on it. Nothing runs while no thread is ready: the idle thread halts as before.

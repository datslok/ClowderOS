# Steam, Proton and anti-cheat

What Steam and Proton need from the kernel, and which games' anti-cheat can work. Written Nov 25, 2026, before any code; part of the plan in `docs/research/OS_PLAN.md`.

Tags: **[read]** is stated in a source, **[inf]** is our inference.

## Sources

- Steam Runtime known issues (github.com/ValveSoftware/steam-runtime, `doc/steamlinuxruntime-known-issues.md`); FreeBSD's linuxulator-steam-utils (github.com/ericbsd/linuxulator-steam-utils).
- GamingOnLinux on the 64-bit Steam client (Nov 11, 2026), ntsync (Jan 2025) and its anti-cheat tracker (gamingonlinux.com/anticheat); Phoronix on the Steam beta's X11 need.
- Collabora on `futex_waitv` (collabora.com, Feb 2023); kernel docs on syscall user dispatch (docs.kernel.org/admin-guide/syscall-user-dispatch.html).
- Blizzard's forum on Defense Matrix and Warden (us.forums.blizzard.com/en/overwatch/t/612730).

## What the kernel must provide

| Need | Why | Source |
|---|---|---|
| User, mount and PID namespaces, `pivot_root` | Steam runs games in a container (pressure-vessel, bubblewrap). FreeBSD lacks this, so its Steam needs a workaround | [read] |
| 32-bit (ia32) system calls | The Nov 2026 Steam client is 64-bit but still needs 32-bit parts; old games and runtimes are 32-bit | [read, secondary] |
| `futex_waitv` | Proton's fsync: Windows' "wait for any of these" in one call; games make 40,000+ futex calls a second | [read] |
| `/dev/ntsync` | Windows' sync objects in the kernel (Linux 6.14); Proton uses it by default in newer versions | [read] |
| Syscall user dispatch | Lets Wine catch Windows programs making raw system calls (some DRM, some anti-cheat) | [read] |
| An X11 server and a D-Bus session | The Steam client needs both; X11 comes from Xwayland inside our compositor | [read, secondary] |

## Anti-cheat

**Overwatch:** its anti-cheat, Defense Matrix, works under Proton (Feb 2026) and has since its Steam launch in Aug 2023 [read]. It is mostly server-side (behaviour, reports, machine learning), plus "technical detections through our Warden anti-cheat software" [read, Blizzard's forum]: Warden runs inside the game's own process, not as a kernel driver [inf]. Nothing found shows it checking the Linux kernel itself; inside Wine, it sees Linux only through Wine [inf]. Matching Linux's `uname`, `/proc` and `/sys` exactly is the safe choice [inf].

**Kernel-level anti-cheat never runs** (Riot's Vanguard for Valorant and League of Legends): it is a Windows kernel driver, made to detect anything that is not Windows, and backed by the TPM's record of what booted [inf]. Imitating Windows to fool it would be evading anti-cheat, which ClowderOS does not do (the user agreed, Nov 25, 2026). Those games stay on Windows.

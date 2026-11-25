# The GPU: NVIDIA's module inside our kernel

How NVIDIA's open kernel module is built, how Haiku and FreeBSD run it outside Linux, and how ClowderOS will. Written Nov 25, 2026, before any code; part of the plan in `docs/research/OS_PLAN.md`.

Tags: **[read]** is stated in a source, **[inf]** is our inference.

## Sources

- open-gpu-kernel-modules 620.73.04 (github.com/NVIDIA/open-gpu-kernel-modules), its files counted by hand: `src/nvidia/arch/nvalloc/unix/include/nv-ioctl-numbers.h`, `nv_escape.h`, `src/nvidia-modeset/interface/nvkms-ioctl.h`, `kernel-open/nvidia-drm/nvidia-drm-drv.c`, `kernel-open/common/inc/nv-firmware.h`.
- NVIDIA's FreeBSD README, sections on Linux compatibility and GSP (download.nvidia.com/XFree86/FreeBSD-x86_64/595.84/README); FreeBSD's `x11/linux-nvidia-libs` and `graphics/nvidia-drm-kmod` (freshports.org); FreeBSD bug 206711; FreeBSD forum reports.
- Haiku's port: github.com/X547/nvidia-haiku and the forum thread at discuss.haiku-os.org/t/haiku-nvidia-porting-nvidia-driver-for-turing-gpus/16520.
- The firmware licence: linux-firmware's `LICENSES/LICENCE.nvidia` and `WHENCE`.
- DLSS and Reflex under Proton: github.com/jp7677/dxvk-nvapi.

## How the module is built

Counted in release 620.73.04 [read]:

| Part | Size | Role |
|---|---|---|
| Core (`src/`) | about 2M lines, half generated | OS-neutral: the resource manager, display code |
| `src/nvidia/arch/nvalloc/unix/` | 54K lines | A shared "unix" layer inside the core, with the ioctl dispatcher |
| Linux glue (`kernel-open/`) | 53K (nvidia) + 18K (common) + 19K (nvidia-drm) + 3K (nvidia-modeset) | Implements the core's OS calls for Linux |
| `nvidia-uvm` | 155K lines, all Linux | Unified memory for CUDA; no OS-neutral core |
| `nvidia-peermem` | 1.4K lines | Memory sharing with network cards (InfiniBand); not needed |

The core calls down through **166 `os_*` and 188 `nv_*` functions**, and is called back through 97 `rm_*` entry points [read]. That is the seam to port at. What the Linux glue uses most, by rough count: locks (about 2,400 uses), PCI (1,570), DMA mapping and dma-buf (1,100), memory allocation (760), kernel threads and work queues (730), ACPI (300), interrupts (100), plus loading firmware files [read].

## Haiku's port

Haiku did exactly that [read]: no imitation of Linux's insides, but a Haiku layer of about 3,300 lines implementing those functions, plus stubs that stop the system for any not yet written (DMA mapping, dma-buf).

- **A lesson for us:** Haiku's memory allocator takes a lock that panics with interrupts off, so the port needed its own interrupt-safe pool [read]. Every glue function must be checked for the conditions it is called under [inf].
- **Time:** from about March 2025 to Ampere working by Dec 2025, still active in May 2026 [read, inf].
- **Status:** as of July 2026 it supports Turing and Ampere only, **not RTX 40 or 50** [read]. Games such as SuperTuxKart and Assault Cube run on it through NVK; HDMI output works up to 4K [read]. Not merged into Haiku.

## Running NVIDIA's own driver unchanged

It has been done [read]: FreeBSD ships NVIDIA's unmodified Linux libraries (OpenGL, EGL, Vulkan) and runs them through its Linux layer, version-locked to its kernel module (both 620.73.04, Nov 2026). People report OpenGL and Vulkan working, and a Sway desktop with 3D. The catch: NVIDIA wrote FreeBSD's kernel side itself [read, inf]. FreeBSD also ports `nvidia-drm` since Aug 2023, and uses the GSP by default from Turing on [read].

- **User space talks to the module** through `/dev/nvidiactl` and `/dev/nvidia0` (ioctls such as `RM_ALLOC`, `RM_CONTROL`, `RM_MAP_MEMORY`, and `mmap` for GPU memory), and `/dev/nvidia-modeset` (one ioctl carrying about 62 request types) [read]. A version check (`CHECK_VERSION_STR`) enforces that both sides come from one release [read]. If our glue keeps these exactly, NVIDIA's driver cannot tell [inf].
- **To check:** whether NVIDIA's Vulkan driver opens `/dev/nvidia-uvm` (155K lines we would rather skip). On FreeBSD, CUDA failed without it while OpenGL and Vulkan worked [read], which suggests Vulkan does not need it [inf].

## The display side

`nvidia-drm` needs a real piece of Linux's DRM [read]: it registers modesetting, atomic updates, GEM buffers, PRIME sharing and sync objects, uses about 37 of DRM's headers, and adds 30 ioctls of its own. Wayland compositors and Xwayland talk to that interface. So ClowderOS needs its own DRM core for the parts NVIDIA uses: a real subsystem, not a thin layer [inf]. KMS also carries VRR (`VRR_ENABLED`) and HDR metadata (`HDR_OUTPUT_METADATA`) [read].

## Firmware

The GSP firmware for RTX 30 to 50 is one 63 MB file, `gsp_ga10x.bin` (Turing has its own, 28 MB), loaded from `nvidia/<version>/` and matching the module's release [read]. NVIDIA's licence lets it be redistributed, unmodified and with the licence, only with an OS under an OSI open-source licence [read]: ClowderOS needs one (MIT, say) if it is ever shared [inf].

## DLSS and Reflex

Both need NVIDIA's own driver [read]: DLSS needs the proprietary driver and NVIDIA's `nvngx` files in the Wine prefix (Mesa 26.2's DLSS on NVK is experimental); Reflex needs the Vulkan extension `VK_NV_low_latency2`, and without it the game's calls "succeed" while doing nothing. Proton 9+ enables both through dxvk-nvapi by default.

## Plan

- Port at the `os_*`/`nv_*` seam like Haiku, not by imitating Linux's kernel functions.
- Keep the device files, ioctls and `mmap` behaviour byte-for-byte Linux's, and run NVIDIA's own Vulkan driver of the same release, for full speed, DLSS and Reflex.
- Build our DRM core for what `nvidia-drm` uses.
- Mesa's NVK is the fallback if NVIDIA's driver will not run.
- Pin one driver release at a time; moving to a new one means the module, firmware and user space together [inf].

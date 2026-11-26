# Learning the OS

How ClowderOS works, explained in prose for a reader with a physics background rather than a programmer's. One chapter per phase of `ROADMAP.md`, written when the phase ends.

## Chapter 0: Foundations

Phase 0 built no operating system. It built the workshop and the laboratory: the tools that turn text into a kernel, the machine the kernel runs in, and the instruments that tell us whether it worked. At the end, a kernel that does nothing at all boots and reports that it did so. That sounds modest, and it is, but every later chapter stands on it.

### What an operating system is

An operating system is the program that owns the computer and shares it out among all the other programs, so that each can run as if it had the machine to itself. The processor, the memory, the disks and the screen are physical things; there is one of each, or a handful. A game, a browser and a music player all want them at once. The operating system decides who gets what, and when, and keeps each program from trampling on the others.

The part that does the deciding is the *kernel*: from the Old English *cyrnel*, a little seed, the hard centre inside a fruit. It is the one program that runs with the processor's full permissions. Everything else asks the kernel for what it needs, the way an experiment books time on a shared instrument. ClowderOS's kernel is called Whisker.

Why must one program be in charge at all? Because the hardware has no idea what a program is. A processor executes instructions, one after another, and the memory stores numbers at addresses. Nothing in the silicon says "this region belongs to the browser". If every program could touch every address, one bug anywhere would bring down everything. So the processor offers two modes: a privileged one, in which any instruction is allowed, and a restricted one, in which the dangerous instructions are refused. The kernel runs privileged; programs run restricted and must ask. This is where the chain of "why" ends for an operating system: at the processor's design, which is a fact about the hardware, chosen by its engineers, not derived from anything deeper.

### Building a kernel on Windows

A program is written as text, in a language like C, and a *compiler* translates it into the processor's own instructions. The word comes from the Latin *compilare*, to plunder or to pile together: the compiler gathers the pieces into one whole. Ours is Clang.

Normally a program leans on a great deal that it never sees. When a program prints a line, the C library underneath it asks the operating system to do the printing. A kernel has nothing underneath it. There is no C library, no operating system to ask, nothing but the bare processor. So the kernel is compiled *freestanding*: told that it stands on its own, with no library and no help, and that it must bring everything it uses.

The file format matters too. Windows programs are stored in a format called PE; the kernel is stored in ELF, the format Linux and most hobby kernels use, because that is what our boot loader reads. Clang can produce either from the same source, which is why one compiler on Windows can build both the kernel and the tests that run on Windows. Two kinds of output, two sets of instructions to the compiler, one build file: that is the makefile.

### How a computer starts

A computer switched on has nothing in its memory. Something has to load the first program, but loading is itself the job of a program. The way out of this loop gave us the word *boot*: from *bootstrap*, after the impossible feat of pulling oneself up by one's own bootstraps. The trick is to start with a program that does not need loading, because it is burned into a chip on the motherboard.

That program is the *firmware*, so called because it sits between hardware (fixed) and software (changeable): firm, not quite either. Modern PCs use firmware that follows a specification called UEFI. Its job here is small. It looks on each disk for a file at one agreed place, `EFI/BOOT/BOOTX64.EFI`, loads it, and runs it.

The file we put there is Limine, a *boot loader*: a program whose only purpose is to find the kernel, load it into memory, prepare the machine, and jump into it. We use Limine rather than writing our own because booting is the least interesting part of a kernel and the easiest to replace later. Limine reads a small settings file, `limine.conf`, which names the kernel and a *command line*: a line of words handed to the kernel, the way a researcher passes options to an instrument.

So the chain is: firmware, then Limine, then Whisker. Each stage knows only enough to start the next.

### The hand-over

When Limine jumps into the kernel, the kernel needs to know things only Limine found out: how much memory there is and where, where the screen's pixels live, what the command line said. How does one program tell another, when the second has not started yet?

Limine's answer is a set of forms left in the kernel's own file. Before booting, the kernel's image already contains a few small structures, each starting with a long, fixed, unlikely number that identifies the question: "what is my command line?", "where is the screen?". Limine scans the image for those numbers, and for each one it understands, it writes the answer into the form, then jumps in. The kernel reads the forms. Two markers, one before the forms and one after, tell Limine where to look.

This has a curious consequence for the build. Our linker throws away anything that nothing refers to, to keep the kernel small. Nothing in the kernel refers to the forms until Limine has filled them in, so without a special instruction, the linker would tidy them away, and Limine would find nothing to answer. We found this out by deleting that instruction on purpose: the boot test then failed in exactly that way.

### The laboratory

Every experiment in phase 0 ran in QEMU, a program that pretends to be a whole PC: processor, memory, disks, firmware and all. It is to the kernel what a vacuum chamber is to an experiment. Conditions are controlled, every run starts the same way, nothing on the real machine can be damaged, and when something goes wrong we can look inside.

The real PC holds Windows and every other project, so the kernel never runs there unless the user asks, and then from a USB stick. In QEMU, the kernel's disk is just the folder `build/boot/` on the Windows side, shown to the simulated PC as a read-only disk. The simulated machine cannot change a single byte of it.

Each run is hidden (no window), lasts seconds, and writes everything the simulated serial port receives to a log file. The *serial port* is the oldest way for a computer to talk: one bit after another down a wire, slow and simple enough that it works long before anything else does. The firmware and Limine already write there; in phase 1, the kernel will too.

### How a kernel reports a result

A test needs an answer: did it pass? A kernel running inside QEMU cannot print to our console or return a value to our program. It can only do things a PC can do. So QEMU offers a pretend device for exactly this purpose, called `isa-debug-exit`. When the kernel writes a number to it, QEMU stops at once and hands that number back to us as its own exit code.

It does not hand it back unchanged. If the kernel writes a value *v*, QEMU ends with the code 2*v* + 1: double it, add one. The reason is a clash of meanings. QEMU's own errors already end with code 1, so a kernel writing 0 would look exactly like QEMU breaking. Doubling and adding one makes every kernel answer odd and every kernel answer distinct, and the one collision left, *v* = 0, is avoided by never writing 0. We write `0x10` (sixteen) for "passed" and `0x20` (thirty-two) for "failed", the same values the Asterinas kernel uses, so QEMU ends with 33 or 65.

The kernel writes that number only when its command line contains the word `test-exit`. On a real PC, the same address could belong to a real device, and writing to it blind is the computer equivalent of pressing an unlabelled button in someone else's lab. Only the test's own boot folder puts that word on the command line, so the kernel we test is the same file we would boot for real.

At the end of phase 0, the whole chain works: `make boot-test` builds the kernel, boots it hidden in QEMU, and two seconds later reads back "passed".

### Instruments you can trust

A measurement is only as good as the instrument, and an instrument is only trusted once it has been shown to register what it is meant to register. A thermometer that reads 20 degrees no matter what proves nothing about the room.

Software tests have the same weakness. A test that passes might pass because the code is right, or because the test checks nothing. So every test in ClowderOS is calibrated the way an instrument is: we plant a known fault in the code it guards and watch it fail, then remove the fault and watch it pass. A test that no planted fault can make fail is rewritten. In phase 0 that meant several dozen planted faults, each caught. Some failures were instructive in themselves: one planted fault made a loop run forever, which taught us that a hang is also a way to fail.

The same idea runs through the rest of the workshop. The code's layout is checked by a program, not by memory: the docs check, the format check, and hooks that refuse to let Claude start a QEMU that is visible or unnamed, or commit a line with an email address in it. A rule a machine can check is a rule nobody has to remember.

### Trusting other people's code

Two pieces of ClowderOS come from outside: Limine now, and later a library called uACPI that reads the descriptions modern firmware gives of the hardware. Code from outside raises a question an experimentalist knows well: is the sample I have the one I think I have?

Each file we take is checked against its *SHA-256 hash*, a 64-digit fingerprint computed from every byte of the file. Change one byte and the fingerprint changes completely and unpredictably; finding a different file with the same fingerprint is, as far as anyone knows, beyond all the computers on Earth. The expected fingerprints are written in one place, and the fetching script refuses any file that does not match. Limine's author also signs each release with a cryptographic key, and the signature was checked once, by hand, when we took this version. The fingerprints then guard every later copy.

### Looking ahead

Phase 1 makes the kernel speak: its own messages on the serial port, then "Hello" drawn on the screen with a font of our own, in QEMU. The real PC comes in phase 3, when the kernel first meets hardware QEMU does not imitate. The laboratory is ready for it.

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

## Chapter 1: Boot and screen

Phase 1 taught the kernel to speak. At its end, Whisker boots in QEMU, checks what the boot loader told it, writes a log of what it does to the serial port and to the screen, in a font of its own, and greets whoever is watching. When something goes badly wrong, it stops, says why, and shows a cat pushing it off a table.

### Checking what you are told

The hand-over from chapter 0 is the kernel's first information about the world: how much memory there is, where the screen is, what the command line says. The kernel does not take it on trust. Limine is well written, but the kernel will run on firmware nobody has tested, and a wrong number believed early turns into a mysterious crash much later, far from its cause.

So the kernel checks the hand-over the way a careful experimentalist checks a dataset before analysing it: not whether the values are the expected ones, but whether they could possibly be true. The memory map must be sorted, with no region wrapping past the top of the address space and no two usable regions overlapping. The screen's description must add up: each row of pixels must fit in the row's length in bytes, and the whole screen in the memory it claims. A map that fails stops the boot with its reason. A screen that fails costs only the screen; the kernel goes on without one.

The rule behind it runs through the whole project: input from outside is checked at the boundary, once, so the code inside can rely on it.

### The serial port

The kernel's first voice is the serial port. It is *serial* because it sends one bit after another down a single wire, in series, where a *parallel* port sends several side by side. It is old and slow, and that is the point: it needs almost nothing to work, so it works before anything else does.

Its speed is 115,200 *baud*, after Émile Baudot, who built telegraphs in the 1870s: here, 115,200 bits a second, about 11,500 letters. That is fast enough to read a boot as it happens, and slow enough that a kernel waiting on every letter would notice. So every wait is bounded. A port that never answers costs a moment, never the boot.

Before trusting the port, the kernel asks it to repeat itself. The chip has a test mode, *loopback*, in which what it sends comes straight back to it. The kernel sends a byte and checks that the same byte arrives. A missing port fails that test, and the kernel logs without it rather than talking into the void.

Each line ends with two characters, a *carriage return* and a *line feed*: one moves back to the start of the line, the other moves down. The names come from the typewriter, where they were two separate motions of the machine. Terminals still keep the two apart, long after the last carriage was returned by hand.

### The log

A kernel's log is its lab notebook: a line for each thing it did, with the time, written as it happens. Whisker writes it as Linux does, so anyone who has read a Linux boot can read ours.

Each line has one of Linux's eight *levels*, from 0, an emergency, to 7, debugging detail. The level decides whether the line is shown at all (`quiet` on the command line shows only errors and worse), and on screen, its colour: red for errors, yellow for warnings, grey for information.

The lines are kept in a *ring*: 64 KiB of memory used end to end, and when it is full, the newest line overwrites the oldest, as a circular chart recorder writes over last week. The ring exists before anything else does. A line logged before the serial port or the screen is ready waits there, and when a console starts, it first replays every line it missed. That is why the screen shows the boot's first lines, though they were written before the screen existed.

Every line so far begins `[    0.000000]`: the time since boot, in seconds. It is always zero, and this is not a very fast kernel. The kernel has no clock yet; reading the processor's own clock reliably is a job for phase 3. Until then, every event in the notebook happened at the same instant, which a physicist will recognise as a problem of measurement rather than of simultaneity.

### Drawing on the screen

A *framebuffer* is a region of memory that the graphics hardware reads, over and over, to light up the screen, a few bytes for each *pixel*, short for picture element. On QEMU's 1280 by 800 screen, each pixel is four bytes: one each for red, green and blue, and one unused. Write a number there, and a dot changes colour. Everything the kernel shows is made of such writes.

Letters come from a *font*: for each character, a small grid of on and off pixels, its *glyph* (from the Greek *glyphe*, a carving). Ours are drawn by hand, as text files of dots and hashes a person can read and edit, and a script turns them into C when the kernel is built. There are two sizes, 8 by 16 pixels and 16 by 32. The kernel picks one by Linux's rule: the small font, unless it would fit more than about 20,000 letters on the screen, which would be too small to read. A 2560 by 1440 screen gets the large one.

Text is stored in *UTF-8*, the encoding nearly the whole world now uses, in which a letter takes one to four bytes. That is how the screen can show æ, ø and å, and the lines and blocks that draw boxes. The decoding is strict: a malformed byte becomes a visible replacement mark, never a guess.

### Never reading the screen

The screen console keeps its own grid of letters in ordinary memory: which character is in each cell, and in which colours. It keeps a second grid of what it last drew. To change the screen, it compares the two and draws only the cells that differ. It never reads the screen itself.

The reason is a property of that memory. The framebuffer is set up for *write-combining*: the processor gathers writes and sends them to the graphics hardware in bursts, which in one measurement was about 400 times faster than writing it uncached. The price is that reading it back is slow, because nothing on the way keeps a copy for reading. So the console treats the screen as one treats a fax: something you send, not something you consult.

Scrolling shows why this matters. Moving every line up by one means, in pixels, copying nearly the whole screen. In the grid, it means moving a single index, because the rows form a ring, like the log. Then only the cells that changed are drawn.

### The panic

A *panic* is the kernel's emergency stop, named, by a long road through French, after the Greek god Pan, whose sudden shout was said to scatter flocks and armies. It happens when the kernel finds something so wrong that going on could only make it worse: a check that should never fail, failing. Whisker panics in Linux's words, so the same habits and tools read both.

A panic has one job: to leave the best possible account of what happened, then stop the machine. It prints the reason, an ASCII-art cat on the serial port, and the *call stack*: the chain of functions that led here, each one called by the one before. On screen, it draws its own picture: a black pixel-art cat pushing the kernel off a table, with the reason and the newest lines of the log beneath it. Anyone who has lived with a cat will recognise the scene.

The call stack is found the way one traces a family tree. Every function, when it starts, leaves a note at a known place: where its caller's note is, and where in the caller to return to. From the panic's own note, the kernel follows the chain back, note by note, to where the kernel began. Each step is checked before it is taken, so a broken chain ends the walk, not the machine.

A list of addresses is still hard to read, so the kernel turns each into a name. The kernel's own file, which Limine hands over too, holds a table of every function and where it starts. The kernel reads that table as untrusted input, every field checked, sorts it, and looks each return address up. One subtlety is worth a moment. A return address points to the instruction *after* the call, and if the call was the last instruction of a function, the address after it belongs to the next function. So the kernel looks up the address less one, which always lies inside the call itself. Linux does the same, for the same reason.

And if the panic itself goes wrong, perhaps because the screen it is drawing on is the broken part? The panic remembers that it started. A second panic writes one plain line to the serial port and stops, rather than trying, and failing, forever.

### Settings

The command line from chapter 0 now carries settings: `loglevel=` chooses which lines are shown, `quiet` and `debug` are shortcuts for it, and `console.font=` chooses the font. Each setting is declared once, in the system it belongs to, with its type and its allowed values. The line is read exactly as Linux reads it, quotes and all, and a bad value gets Linux's own complaint. Words the kernel does not know are kept, as Linux keeps them, for the first program, which arrives in phase 5.

### Hello

The phase's goal was "Hello" on the screen, and only at its end did anyone notice that the kernel, though it wrote a good deal, had never actually said hello. Its first two lines do now:

```
[    0.000000] ClowderOS, kernel Whisker 0.1.0 (clang 23.1.3) Nov 26 2026
[    0.000000] Hello!
```

The first is a *banner*, as Linux's first line is: the system, its version, the compiler that built it, and a date. The date is that of the last change to the code, not of the build. Built twice from the same code with the same compiler, the kernel is the same file, byte for byte, the way a repeated experiment should give the same result.

### Looking ahead

Phase 2 gives the kernel memory of its own. So far, everything it uses was set aside when it was built, in fixed sizes. To do anything that grows, it must hand out memory as it goes, take it back, and tell the processor which addresses mean what.

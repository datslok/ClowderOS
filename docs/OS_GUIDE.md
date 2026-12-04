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

## Chapter 2: Memory

Phase 2 gave the kernel memory of its own. At its start, everything Whisker used had been set aside when it was built, in fixed sizes, inside page tables the boot loader wrote. At its end, the kernel runs on tables of its own, hands out memory in any size from 8 bytes to many megabytes, takes it back, catches anyone who returns what was never theirs, and reports what it holds in Linux's own words.

### Two kinds of address

A computer's memory is one long row of bytes, each with a number: its *physical address*. QEMU's machine has 256 MiB of them; a gaming PC has tens of GiB. But no program, the kernel included, names those numbers directly. Every address an instruction uses is a *virtual address*, and the processor translates it into a physical one on the way, using tables the kernel writes.

The detour is what lets the kernel decide what each program can see. Two programs can both use address 1000 and reach different memory, each in a world of its own. A region can be readable but not writable. An address can lead nowhere at all, so that touching it stops the program at once instead of quietly corrupting something. Virtual addresses are to memory what coordinates are to space: a description chosen for convenience, tied to the underlying thing by a transformation, and the transformation is the kernel's to choose.

The translation works in *pages*, from the Latin *pagina*, a written leaf: blocks of 4 KiB, each starting at a multiple of 4096. An address splits into which page, and where within it. Only the page is translated; the position within it carries over unchanged.

### Page tables

The translation is stored as a tree four levels deep. Each table in it is itself one page, holding 512 entries. Of an address's bits, 36 are read 9 at a time: the first 9 pick an entry in the top table, which points to a table on the next level, whose entry the next 9 pick, and so on down to an entry naming the physical page. With 12 more bits for the position within the page, that makes 48 bits, 256 TiB of virtual addresses. The kernel keeps the upper half for itself.

The tree grows only where it is used: an unmapped range costs one empty entry high up, not a table for every page below it. And a walk can stop early. An entry one level above the bottom can map 2 MiB in one go, one two levels up a whole GiB. These *huge pages* save tables, and they save something scarcer: room in the *TLB*, the *translation lookaside buffer*, the processor's small cache of recent translations. Walking four tables on every access would be slow, so the processor remembers the answers.

The memo has a price. When the kernel changes a table, the processor may go on believing the old answer until it is told to forget, a *TLB flush*. Forget the flush, and the tables say one thing while the processor does another. Whisker flushes page by page up to 33 pages, and the whole cache above that, Linux's numbers; the boot checks both ways by changing a page and seeing that the change is seen.

### A map of the kernel's half

Whisker divides its half of the addresses into four areas, as Asterinas does:

- **The direct map:** every byte of RAM, at a fixed distance from its physical address, so the kernel reaches any physical page by adding a constant. It has room for 64 TiB.
- **The vmalloc area:** 32 TiB for mappings made as they are needed: the screen now, large buffers, later the memory of devices.
- **The per-page array:** a record for every page of RAM (below), in 1 TiB of room.
- **The kernel itself,** in the top 2 GiB.

Room for 64 TiB of RAM in a machine with 256 MiB looks wasteful, and would be, if addresses cost anything. They do not; only the tables that map them do, and those grow with what is mapped.

### Rights

Each entry carries rights: may this page be written, and may its bytes be run as instructions? Whisker's rule is *W^X*, write *xor* execute: no page is both. Code can be run but not changed, data changed but not run. Bytes an attacker sneaks into memory cannot then be run, and code cannot be overwritten. The kernel obeys its own rule: the processor's *write protection* is switched on, so read-only means read-only for the kernel too, which is not the processor's default.

Below the kernel's 16 KiB stack lies one page left unmapped, a *guard page*. A stack that grows too deep runs into it and faults at once, rather than writing over whatever lies below. It is a fence with nothing behind it.

Switching to its own tables was the phase's most delicate moment: the kernel changes the map while standing on it. So it first moves to a stack that lies at the same address in both maps, then loads its tables, then tells the screen console that the screen now sits at a new address, before drawing a single letter.

### Memory before memory

Keeping track of free memory takes memory, which is a chicken-and-egg problem. Whisker solves it as Linux does. A simple *early allocator* hands out pages straight from the firmware's memory map, from the top down, and never takes any back. It serves the first page tables and the per-page array. Then it hands everything left to the real allocator and closes, so that no page can ever have two owners.

The *per-page array* is one 64-byte record for each 4 KiB page of RAM: who owns the page, and what it is used for. That is 1.6% of RAM, 4 MiB of QEMU's 249. Finding a page's record is a multiplication and an addition. Where the map has holes with no RAM, the array's pages there all show one shared page of zeros, which costs almost nothing.

### The buddy allocator

Physical memory is handed out by a *buddy allocator*, a method Kenneth Knowlton published in 1965 and nearly every kernel still uses. Memory comes in blocks of 1, 2, 4 and so on up to 1024 pages, 4 KiB to 4 MiB; the power of two is the block's *order*, 0 to 10. A request for one page, when only a large block is free, splits it in half, and one half again, until a block of the right size is left. Each half is the other's *buddy*. When a block comes back and its buddy is free too, the two merge into the block they came from, and that block looks for its own buddy, and so on up.

Finding the buddy needs no search, and the reason is worth a moment. A block of 2^k pages always starts at a multiple of 2^k pages. It and its buddy are the two halves of a block twice as big, so their page numbers differ in exactly one binary digit, digit k. The buddy is the block's own number with that digit flipped. At most 11 such steps, and memory is whole again.

Three choices go beyond the textbook:

- **Every bad free is caught.** A block given back must be one that was handed out, whole, at its size, and only once. Anything else stops the kernel with the reason. A double free is how corruption starts: two owners each believe they hold the same page, and each writes over the other.
- **Every page is zeroed** as it is handed out, so nobody reads its last owner's secrets. Linux measured the cost at under 1%.
- **Each core keeps a small stash** of single pages, up to 252, so it seldom touches the shared lists. This matters from phase 3, when sixteen cores ask at once. No timer tidies the stashes. They are emptied only when memory runs short, so an idle machine does no housekeeping at all.

Memory below 4 GiB is handed out last: some devices can address no higher, and it is kept for them.

### Small things: the slab

Most requests are small: 40 bytes for a record, 200 for a name. A whole page for 40 bytes would waste 99% of it. The *slab*, Jeff Bonwick's design of 1994 for Sun's Solaris, cuts a page (or up to 8) into equal *slots*, one size per slab. Whisker has Linux's 13 sizes, powers of two from 8 bytes to 8 KiB plus 96 and 192, and `kmalloc`, the kernel's own `malloc`, takes the smallest that fits. Anything bigger is a block of the buddy's.

In front of the slabs sit *magazines*, from Bonwick and Jonathan Adams's paper of 2001. A magazine is a stack of free slots that belongs to one core: a request pops one, a free pushes one, and nothing shared is touched. As with a rifle, the magazine is reloaded whole: a core that empties its magazine trades it for a full one from a shared store, rather than fetching slots one at a time. Two bits for each slot record whether it is handed out, so a slot freed twice is caught, whichever core frees it.

### Defending the heap

A free slot is not empty: it holds the address of the next free slot, so the list of free slots costs no extra memory. That convenience is also a weakness. A bug that writes a few bytes too far can overwrite such a link, and the slab would then hand out whatever address the link names: a classic first step of an attack on a kernel.

Whisker hardens it in three ways, as Linux does and, in places, further:

- **Links are scrambled:** each is stored mixed with a secret number and its own address, so a written link decodes to noise, and the same next slot is stored differently everywhere.
- **Every link is checked** as it is read: it must lead to a free slot of the same slab. Linux does this only when debugging.
- **Slots go out in a random order** on every new slab, drawn afresh each time, so nobody can arrange for their slot to lie next to the one they want to overwrite. Linux shuffles each slab with a rotation of one order, so learning one gives the rest away.

All this needs secrets, and secrets need randomness. Each core has a *ChaCha20* generator, Daniel Bernstein's cipher of 2008, seeded at boot from two instructions, RDSEED and RDRAND, that sample electrical noise inside the processor. A pinch of genuine noise is stretched by mathematics into as many numbers as needed, none predictable without the pinch. After each refill the generator replaces its own key with fresh output, so a thief who later reads its memory cannot work back to the numbers it already gave. A processor with no working source stops the boot: a guessable seed would make every secret guessable, and a lock everyone can open is worse than none, because it is trusted.

### Big things from scattered pages

A large buffer has a problem. The buddy's largest block is 4 MiB, and as memory is used and freed, large unbroken blocks grow rare. But virtual addresses need not mirror physical ones. `vmalloc` takes a range of addresses in the vmalloc area and maps scattered pages behind it, so the buffer looks unbroken while its pages lie anywhere. Wherever 2 MiB of it fits, it uses a huge page.

The area's ranges are kept in a *red-black tree*, a sorted tree that keeps itself balanced, so a search takes as many steps as the logarithm of the number of ranges. Each node also remembers the largest free range below it, so finding the lowest range that fits is a single walk down. Every range gets an unmapped guard page after it, like the stack's.

The order of a free matters: first unmap, then flush, and only then give the pages back. In the other order, a stale translation on some core could write into a page someone else already owns.

### Testing to destruction

Allocators are where the subtlest bugs live: a block handed out twice works perfectly until both owners write. So phase 2 ended with stress tests of two kinds.

- **On Windows,** the allocators' own code runs over fake memory: 100,000 random requests and frees each, against a simple model that knows what must be true after every step. Every block is filled with a pattern made from its own address and checked when it comes back, so any overlap shows, and shows where.
- **In QEMU,** the kernel takes every free page, in every size from 4 MiB down to 4 KiB, writes and checks each, and gives them back; at the end everything must have merged into 4 MiB blocks again.

They found a real bug. A freed buffer leaves its page tables behind, as Linux's do, and a later 2 MiB page landing on such a table could not be placed: `vmalloc` failed with half the memory free. The fix, Linux's, removes the empty table first. As with every test here, each check was first seen to fail, with a bug planted on purpose, so it is known to be able to.

### Memory stats on screen

The phase's goal was memory stats on the screen, in Linux's words, so that anyone who knows Linux can read them:

```
Memory: 246300K/255756K available (63K kernel code, 4K rwdata, 48K rodata, 0K init, 4265K bss, 9204K reserved, 0K cma-reserved)
Node 0, zone    DMA32      1      1      1      2      7      6      5      4      4      6     55
```

The first line says that 246,300 KiB of the 255,756 KiB of RAM are free. The kernel's code is 63 KiB. Its 4 MiB of *bss*, memory that starts as zeros, is mostly the screen console's two grids of letters. The reserved 9 MiB are what was never the allocator's to give: the firmware's memory and the per-page array.

The second line counts the free blocks of each order, 4 KiB on the left to 4 MiB on the right. Multiply each count by its block's size, add, and you get the first line's 246,300 KiB, because that is how the first line is computed. The shape is the point: 55 blocks of 4 MiB hold nearly all of it, so memory is barely fragmented.

### Looking ahead

Phase 3 brings time and company. The kernel gets a clock, so the zeros at the start of each log line finally move, and interrupts, so the hardware can tap it on the shoulder. It wakes the processor's other cores, all sixteen on the dev PC, and it boots for the first time on a real machine: an old laptop, whose disk risks nothing.

## Chapter 3: Interrupts, time, cores

Phase 3 gave the kernel senses and company. At its start, Whisker ran on one core, had no idea what time it was, and could not be interrupted: every log line said 0.000000, and the only way for the hardware to get its attention was to wait until it looked. At its end, it catches every fault the processor can raise, keeps time to the nanosecond, sleeps until something needs it, and runs on every core the machine has, on QEMU and on a real laptop.

### Leaving the laboratory

Until this phase, every boot was in QEMU, a machine simulated on the dev PC. A simulation is forgiving in ways real hardware is not, so the phase began by leaving it. The test machine is a 2017 Intel laptop with 2 cores of 2 threads each and 8 GB: old enough that its disk holds nothing that matters, and Intel where the dev PC is AMD, so code that works on only one shows.

Real machines boot from a USB stick, never from their own disks. The stick is written by one script, which only the user runs, and which refuses unless the disk it is given is the stick named by its serial number, sits on USB, is not the disk Windows runs from, and holds between 2 GiB and 256 GB. It erases only after the word `yes`, writes one 1 GiB partition, and reads every file back to check it arrived intact. A tool that can erase disks earns its caution: the dev PC's disks hold everything else.

The first boot worked at the first try. The laptop has no serial port, so the kernel warned of that in yellow and the screen carried the log alone. Results come back as photos of the screen, which makes the laptop the only computer in the project whose output is read with a camera.

### The processor's table of emergencies

An *exception* is the processor stopping what it is doing because something went wrong: a division by zero, an instruction it does not know, an address with no page behind it. An *interrupt* is the same mechanism used by the outside world: a device saying "I have something for you". Either way, the processor saves where it was and jumps to a handler the kernel chose in advance.

The choice is written in the *interrupt table*: 256 entries, one per *vector*, the number of the event. The first 32 are the processor's own exceptions; the rest are free for devices and for the kernel's own uses. Next to it sits the *GDT*, the global descriptor table, a relic of an older way of dividing memory into segments that 64-bit mode still insists on, and the *TSS*, which tells the processor which stack to use. Whisker lays the GDT out exactly as Linux does, because user programs will one day see its numbers in their registers.

Each vector enters through a short piece of assembly, 16 bytes long, so the stub for vector n sits at 16 times n. All 256 lead to one common path that saves every register in Linux's order and calls the C code. When something fatal happens, the kernel prints Linux's *oops* lines, word for word: what happened, at which instruction, named by function, the bytes around it and every register. Anyone who has read a Linux crash can read Whisker's.

### Stacks for the worst moments

An exception needs a stack to save its state on. Usually the interrupted code's stack will do. But some faults happen precisely because that stack is broken: a stack that ran into its guard page faults again the moment the processor tries to push onto it, and a fault during a fault is a *double fault*. A double fault that faults too resets the machine without a word.

So the four worst events (the double fault, the NMI, the debug exception and the machine check, all below) each get an 8 KiB stack of their own, with an unmapped page below it, through the TSS's *interrupt stack table*. A boot test recurses until the stack overflows on purpose: with the separate stack it reaches the panic screen and says which stack overflowed; with it planted out, QEMU silently resets.

Once the boot is done, the interrupt table is made read-only, so a stray or hostile write cannot point an exception somewhere else. Six more boot tests then do what an attacker would try, under the names Linux's own test module gives them: write to the kernel's code, run bytes from its data, from the stack, from `kmalloc` and from `vmalloc`. Each must end in a fault. Chapter 2's rule that no page is both writable and runnable is now checked by the processor itself, not only by reading the tables back.

### Asking the firmware

A kernel cannot simply look at the machine to see how many cores it has or where its timers are. It asks the firmware, which leaves a set of tables in memory under *ACPI*, the Advanced Configuration and Power Interface. A chain of pointers leads from one root to the rest: the *MADT* lists the cores and the interrupt controllers, the *FADT* the power-management hardware, the *HPET* table the timer of that name.

Firmware is written by people in a hurry, so every table is checked before it is believed: its signature, its length, and its checksum, which makes the bytes add up to zero. A bad checksum on the root stops the boot; on a table it only warns, as Linux does, since firmware that boots other systems should boot this one. A length of zero would loop some kernels' readers forever; here it is refused.

### Interrupts

Every core has its own interrupt controller, the *local APIC* (Advanced Programmable Interrupt Controller). It receives interrupts, takes the most urgent first, and must be told when one is handled, with an *end of interrupt*. Whisker drives it in *x2APIC* mode, through the processor's own registers rather than through memory. Devices reach the cores through a separate chip, the *IOAPIC*, which routes each device's line to a chosen core and vector.

The PC's original interrupt chips, a pair of 8259s, are still present for compatibility. They are moved out of the way and masked, so they stay silent. The first interrupt from a real device proves the whole route: the serial port says "I can send again", the IOAPIC carries it to a core, and the handler records which core it arrived on. On four cores it lands on another core than the boot core, so a wrong route shows.

### A clock

Every modern x86 core has a *time stamp counter*, the TSC: a 64-bit register that counts up at a fixed rate, about 2.4 billion times a second on the laptop. A counter is only a clock if its rate never changes, so Whisker requires an *invariant* TSC: one that ticks at the same rate whatever the core's speed or sleep state.

The rate itself is not always written anywhere: the laptop's processor leaves it blank. So the kernel measures it, against a slower timer whose rate is known: the *HPET*, the High Precision Event Timer, whose rate is in its registers (24 MHz on the laptop, 100 MHz in QEMU), else ACPI's PM timer at 3,579,545 Hz. It counts TSC cycles across three windows of 10 ms and keeps the one least disturbed. A second later, with a full second to measure over, it refines the rate: the laptop's went from 2399.992 MHz to 2400.000 MHz, exactly what the chip is sold as.

Turning cycles into time is one multiplication and a shift, with a product 128 bits wide, so it never overflows within 2^64 nanoseconds, about 584 years. Nothing has to tick to keep the clock running; reading it is enough. When the refinement changes the rate, the clock carries on from the time it had reached, so time never jumps and never runs backwards.

### Alarms without a tick

Most kernels of the past had a *tick*: a timer interrupting every core hundreds of times a second, whether anything needed doing or not. A tick wastes power and wakes cores that would rather sleep. Whisker has none.

Instead, each core keeps a queue of the times it must wake, sorted in the same kind of tree as chapter 2's vmalloc area, and sets its timer for the earliest one only. Where the processor allows it, the timer is the *TSC deadline*: the core is woken when its TSC reaches a given number. Else the APIC's own timer counts down once. A later event costs nothing; an idle core with nothing queued is not woken at all. This is CLAUDE.md's rule that idle costs nothing, kept to the letter.

The boot checks every timer by asking for an event 1 ms ahead and measuring how late it comes. In QEMU it comes 0.6 to 1.7 ms late, the price of a simulated processor. On the laptop it came 0 µs late.

### When the hardware complains

Some events cannot wait. The *NMI*, the non-maskable interrupt, comes even when interrupts are switched off: it is how the hardware reports something serious, and how one core can reach another that has stopped listening. Its handler must survive a second NMI arriving while it runs, a corner where a careless entry quietly overwrites its own saved state. Whisker's entry is Linux's, which handles it with a flag and two copies of the frame; a boot test sends an NMI to itself in the middle of one.

A *machine check* is the processor reporting a hardware error: a bit flipped in memory or a cache, perhaps by a cosmic ray. Each core has *banks* that record errors. An uncorrected one stops the kernel with Linux's report. A corrected one is only logged, but a growing number of them is a warning worth having. The kernel reads the banks every 5 minutes, or, where the hardware offers it, is told by an interrupt the moment one is logged (*CMCI* on Intel). The laptop takes 6 of its 8 banks by interrupt and polls the other 2.

### Waking the other cores

When a PC starts, only one core runs. The others wait, in the state the very first PCs started in: 16-bit *real mode*, with no paging and 1 MiB of memory within reach. The kernel wakes each with a sequence of interrupts, *INIT* and then *STARTUP*, and the STARTUP names a page below 1 MiB where the core starts running.

That page holds the *trampoline*, named for what it does: it throws a core from 16-bit mode up into the kernel. Whisker's is 205 bytes. In real mode it loads a table of segments and switches to 32-bit mode; there it switches on paging with a small table of its own and enters 64-bit mode; there it finds out which core it is and jumps into the kernel proper. It touches no stack on the way, so every core can climb at once. On the laptop, the 3 other threads arrived within 1524 µs.

Once there, each core needs data of its own: its timer queue, its random generator, its interrupt state. Each core's copy is reached through the processor's *GS* register, which holds a different address on every core, so a variable written once in the source names a different place in memory on each core, in a single instruction.

### Working side by side

Two cores changing the same data at once can corrupt it, so shared data is guarded by *locks*. Whisker's is Linux's: one 32-bit word, taken in one instruction when nobody else wants it. When several cores wait, they form a queue, each waiting on its own memory rather than all on the shared word, a design by Mellor-Crummey and Scott from 1991. Only the next in line is disturbed when the lock passes on, and the cores take it in the order they asked.

The clocks must agree too. Each core has its own TSC, and firmware may start them a little apart. The kernel compares each new core's TSC against the boot core's, and if one is out of step in a way that cannot be corrected, that core is parked, so time can never run backwards when work moves between cores. Linux instead moves every core to a slower clock; parking one core keeps the fast clock for the rest.

### Calls across cores

Sometimes one core needs another to do something now: empty its stash of slab slots, or forget a page translation. The kernel sends a *call-function interrupt*, and the other core runs the request in its handler and answers.

The translation case matters most. Chapter 2's TLB, the processor's memo of translations, is per core. When a page is unmapped, every core that might remember the old translation must forget it before the page is given to someone else, or a stale memo on some other core could write into memory that now belongs to another owner. This is a *TLB shootdown*: a flush on every core. Freed ranges are collected and flushed in one go, as Linux does, so a burst of frees costs one round of interrupts rather than one each.

A panic uses the same machinery more firmly. The panicking core stops the others before writing its report, so their lines cannot interleave with it; a core that does not respond within a second gets an NMI, which it cannot ignore. On request, every core prints its own call stack first, so a hang shows who was holding what.

### Moving targets

An attacker who knows where the kernel's code and data lie in memory is halfway to using them. So the kernel is no longer at the same place twice. The boot loader slides it to a random place in the top 2 GiB, in steps of 4 KiB, which gives about half a million places. The kernel then puts its own regions, the direct map, the vmalloc area and the per-page array, at random steps of 1 GiB, about 31,000 places each on a machine with 32 GiB of RAM. A panic prints how far the kernel was slid, so a photo of a crash can still be decoded.

The random numbers behind all this are refreshed as the machine runs. The kernel draws fresh noise from the processor every minute, sooner in its first two minutes, and each core switches to the new key on its next use. A thief who reads one key learns nothing about the numbers drawn a minute later.

### A way in over the wire

On a machine with a serial port, the kernel can now take short commands typed into it while it runs, as Linux's magic SysRq keys do: show memory, show every core's call stack, reseed the random numbers. Because a serial port is a way into the machine for whoever holds the cable, the feature is off unless the kernel's command line switches it on.

### A plan for a broken timer

Not every machine can be trusted to have a working timer on every core. When none can be used, every core's alarms run on one shared timer instead: one of the HPET's comparators, else the PC's ancient PIT. The shared timer is set for the earliest alarm of all, and when it fires, the core that takes it wakes the others whose time has come.

The laptop's two boots on this phase's last kernel tried both paths. With each core's own deadline timer, the 1 ms test event came 0 µs late, and fired on each of the 3 other cores. Told to ignore the APIC timers, the kernel moved every core onto the HPET's comparator 0, and the test came 6 µs late, the cost of going through a chip outside the processor and a hop to the other cores:

```
[    0.112547] Disabling APIC timer
[    0.113745] timer: every core's events on the HPET's comparator 0, IRQ 0 on CPU 0's vector 0x20; others woken by 0xec
[    0.115964] timer: hpet on vector 0x20: an event 1 ms ahead fired 6 us after its time
[    0.133113] boot: timer: an event 1 ms ahead fired on each of 3 other cores
```

Unlike chapter 1's log, the numbers at the start of each line now move.

### Looking ahead

Phase 4 brings programs. The kernel gets threads and a scheduler, to share the cores between many things to do, and *user mode*, where programs run without the right to touch the hardware. They ask the kernel for anything they need through *system calls*, with Linux's numbers and Linux's behaviour, so that a program built for Linux runs unchanged. The phase ends when a plain Linux "hello world" runs on Whisker, and one written in Caracal next to it.

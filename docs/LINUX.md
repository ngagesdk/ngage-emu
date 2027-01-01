# Linux on the N-Gage: is it possible?

The goal is to replace Symbian with a Linux system that you can use as your
everyday phone, with programs, and without flashing it if possible. The memory card, with Symbian as the boot loader,
does that; Linux in the flash, from power-on, is the other way and stays open.

State on 2026-12-29: **Linux 6.18.71 runs in the emulator**, started from the
memory card by device/ngboot, with the port in device/phantomos. The processor is
one that Linux already supports, there is enough memory for a small system, and
the way in writes nothing to the phone's flash. It has a user interface of its
own. **It also runs on a phone**, a NEM-4: "Linux on a phone" below. There it
finds the network, receives text messages and takes calls, with speech: "Calls:
ENOS beside Linux" below.

Tags: [EMU] seen in the emulator, [DEV] measured on a phone, [SRC] read in
Linux' source, [HYP] an assumption.

## What speaks for it

| Question | Finding |
| --- | --- |
| Processor | The NEM-4's CP15 ID is 0x54029152, TI's ARM915T [DEV]. Linux' `arch/arm/mm/proc-arm925.S` has an entry `arm915` for 0x54029150 with mask 0xFFFFFFF0, which matches it [SRC: v6.19-rc8]. The file assumes D-cache lines of 16 bytes, 2 segments of 256 lines: 8 KB, as measured on the phone |
| Memory | 16 MB SDRAM in one piece at 0x0A000000. Tight but workable [HYP]: a cut-down kernel takes 3 to 4 MB, the rest is for a BusyBox system. No desktop, no current distribution |
| Way in | From the memory card, started from Symbian; see below |
| MMU, timers, interrupts | An ordinary ARMv4 MMU; interrupt controller, timers, DMA, card controller, display and keys are documented in HARDWARE.md, most of it measured |
| Console | Text on the screen, and the FBUS port as a serial console |
| Finding faults | The emulator stops at the first unknown register, and has a GDB server and a serial port |

## Linux on a phone

[DEV] 2026-12-27, a NEM-4 with V4.03, started from the memory card with
ngboot, nothing flashed. Linux starts, shows its menu and takes keys. One run
lasted 231 s, drew 265 pictures and ended with the restart its user chose.

It took three things that the emulator had not asked for, and now does, except
the light:

- **A second watchdog**, the ASIC's own at 0x0C150006. Without feeding, the
  phone started again 6 to 7 s after the takeover (HARDWARE.md).
- **The display's lines.** Symbian connects them to the display interface for
  each picture and takes them away after it, so they are off at the takeover.
- **Whole parameters.** The display's column and page commands take two words.
- **The light** is off after the takeover. Three UEM registers turn it on
  (HARDWARE.md).

Two faults in how the port used the caches made it crash now and then
("Changed in Linux' own code" below). To find such things, Linux keeps a record
in the on-chip RAM at 0x0C004300, which outlives a restart: how long it ran, how
it ended, the panic's text, registers and calls (mach-ngage/uem.c). Symbian
reads it with ngpeek.

A contact was saved on the memory card. Bluetooth works: a PC finds Linux in
0.1 to 2.7 s and uses ngage-link with it, 100 KB each way unchanged at 29 KB/s.
What the module wants for that is in HARDWARE.md, "Bluetooth module". The PC's
key came from Symbian's registry (btregistry.dll), whose bytes are the other way
round than HCI has them. Not tried on a phone: sound, FBUS and ENOS beside Linux.

## For development: Symbian as the boot loader

Symbian starts, and is then replaced in memory as a whole. A mistake costs a
restart, not a flash.

device/ngboot does what HaRET did for Windows CE: a Symbian program on the
card loads the new system into memory and hands the processor over for good.
Switching the phone off and on brings Symbian back.

Its second program, `SharedDataServer.exe`, makes that happen at every start:
on a card the phone runs it early in its start-up, as it does ngreset. A held
key or a file on the card lets Symbian through (device/ngboot) [EMU]. On a NEM-4
Linux came up by itself that way, too [DEV].

[EMU] NEM-4, V4.03, with a 1.2 MB test system in the kernel's place:

- it started at 0x0A008000 with MMU, caches and interrupts off, as Linux'
  boot protocol wants, and all its pages were in place;
- the rest of the 16 MB of SDRAM passed a write and read test, so nothing of
  Symbian was needed any more;
- it drew on the screen, sent text over FBUS and used a timer;
- it ran for 62 s, until the run ended, by feeding the UEM's watchdog. A test
  system that did not feed it was switched off after about 36 s.

What a phone may do otherwise:

- **Watchdog.** On a phone, our own code early in the start-up could not keep
  it on past 36 s (FLASHING.md 12.3). Here Symbian has already done whatever
  makes the feeding count: Linux stayed on for 231 s [DEV].
- **The other processors.** The cellular DSP, the audio DSP and the Bluetooth
  module go on running. ngboot stops the DMA channels, but nothing tells those
  chips. The phone should have no call or data connection when it starts.
- **The card after a hang.** Linux mounts it for reading, and for writing only
  while a file is written. If the phone goes off just then, the next start finds
  its mark and checks the file system before it mounts it (ui/fatcheck.h, FAT16
  and FAT32): clusters of no file are free again, a file whose chain breaks off
  ends there, and the second table is as the first. It looks at everything first,
  and with a broken folder, or two files in one place, it writes nothing and asks
  for a PC [tests/test_fatcheck.c, EMU].
- **Files.** To Symbian it is as if the battery was pulled. ngboot waits 2 s
  after its last write, but another program could be writing to C: just then.

**A phone whose Symbian stops at a white screen** still comes as far as the
autostart, so PhantomOS runs on it. Its Repair (Apps) reads the flash of C:, 4 MB at
0x02400000, into a file on the card, and restarts. The autostart then runs
`repair.exe`, ngreset with one step more: Symbian's file server copies the files of
C: to the card before the wipe. Nothing is wiped if the copy fails. With a C:
that does not open there is only the first copy. In the emulator all 65 files of
a healthy C: were in the copy, byte by byte, and with every third block
damaged Symbian came to the time prompt of a first start [EMU].

## Linux in the emulator

[EMU] NEM-4, V4.03, device/phantomos, an image of 1.6 MB with its programs
built in:

- from the takeover to a prompt in under a second of the phone's time;
  12.9 of 16 MB are left to use once the kernel is in (more below);
- the FBUS port is the console, both ways; the screen shows the messages;
- the keys work, and the user interface starts by itself: a launcher with contacts,
  files, Bluetooth, settings, system and a page of programs;
- interrupts, clock and sleep in the idle loop work. Rounds of eight processes
  that each fill and check 64 KB of their own came out right, 26 rounds with
  the D-cache as write-back and 4 as write-through; a longer test is open.
  With nothing to do the processor is at 1 %;
- the memory card (mach-ngage/mmc.c): one data line at 8.67 MHz, blocks through
  DMA channel 5, in the steps that ngbench's mmcbench.c took on a phone.
  Files written by Linux arrived right in the card's folder. The driver waits
  by looking at the status, without interrupts, and has not run on a phone;
- it stays on: over a minute, past the watchdog's 36 s;
- `reboot` leads back into Symbian, `off` switches the phone off.

Learned on the way:

- **RAM below 128 MB.** Linux' decompressor takes the start of memory to be a
  multiple of 128 MB. The N-Gage's is at 0x0A000000, so it is 32 MB here.
- **Receiving on FBUS.** The port holds one byte, and the next is there after
  87 us at 115200 baud. Linux was often later; the driver now stays in the
  interrupt until a burst is over. The first character of a burst can still
  get lost when the phone is busy.
- **FIQs.** Before Linux has its vectors, its `save_and_disable_irqs` lets FIQs
  in for a moment. One that Symbian's side had left waiting, as happens while the
  SIM card waits for its PIN, ended the start there. ngboot now switches all
  sources off at the interrupt controller; a start from flash has to as well.
- **32-bit time calls** (`CONFIG_COMPAT_32BIT_TIME`) have to be on: without
  them nolibc's `poll` fails at once.
- **Restart.** ENOS counts restarts in a row at 0x0C00428A [ROM: 0x514C13F4]
  and switches the phone off after five. ngboot had its code there; it now
  leaves 0x0C004204 to 0x0C00429F alone. The reason at 0x0C00428E is 26, as
  Symbian writes it.
- **Four restarts in a row** switched the phone off: Nokia's start-up code counts
  at 0x0C004200, if the mark at 0x0C00420C is there, and gives up at the fourth.
  Linux' restart sets the count back [EMU: five in a row].
- **Restart with ENOS beside Linux.** ENOS then starts twice, for Symbian and
  for Linux. After a restart it takes the state to start in from 0x0C004206,
  where its last start after power-on put it, if 0x0C00420C is 1 [ROM:
  0x514C59C0], and that is 0 after the first of the two. Without a state it
  switches the phone off, as it does at the fourth start in a row, counted at
  0x0C004200 [ROM: 0x514C21D0]. enos.c sets the one and clears the other.

Different on a phone, perhaps: the FBUS transmitter, which the emulator models
from Symbian's driver; the D-cache operations and c15 (below); everything in
"What a phone may do otherwise".

Without a firmware, the emulator starts the image itself (`ng_machine_boot` in
machine.c). Two things of the phone's boot code turned out to be needed: the
processor's clock, which is 26 MHz until the DPLL is set, and the UEM's key
register (0x16: AAAA, 0000, FFFF), without which the watchdog cannot be fed and
switches the phone off after 36 s. The display works without its set-up in the
emulator only [HYP]: a panel has to be switched on. Linux started from flash
will have to do all three.

## The user interface

Nothing ready-made replaces the whole of Symbian's in 16 MB. The toolkits that
would fit, [LVGL](https://github.com/lvgl/lvgl) (MIT licence, runs on a frame
buffer) and [Nano-X](https://github.com/ghaerr/microwindows), draw windows and
buttons but bring no phone, and need a C library, which the system does not
have. So device/phantomos/ui is a launcher of our own, 18 KB large. Programs
are separate files, so a toolkit can come later for those that want one.

## Calls: ENOS beside Linux

The radio, calls, messages, SIM card, GPRS, and also charging, are the work of
ENOS, Nokia's own system, which runs on the ARM together with the Symbian
kernel. ngboot ends both. Two ways:

1. **Keep ENOS** and run it beside Linux, which does for it what the Symbian
   kernel did. It stays in the flash as it is.
2. Write a GSM stack of our own above the DSP's layer 1. Much more work, and a
   phone with it needs approval before it may use a public network [HYP: not
   looked up].

Way 1 looks possible [ROM and EMU, V4.03]. ENOS is one kernel extension of
Symbian's ROM, header at flash 0x9D220, with little to tie it to the kernel:

| What | Where |
| --- | --- |
| Entry | 0x5149D284; its start-up is 0x514A6B48 |
| Code | 0x5149D284-0x51711150, runs in place from flash |
| Data | 0x80006EF0, 0x5790 bytes from 0x51711138, then 0xC27A8 zero bytes; a fixed address, 818 KB in all, the stacks of its tasks included |
| Imports | 105, all through pointers in four ROM pages: 48 of the kernel's 506 exports (table at 0x5146E018), 56 of the user library's, most of them arithmetic, text and copying that need no kernel [HYP: names not known], and one more (0x50402080) |
| Objects it shares | what `Arch::Variant` (469) returns, a list of drivers by number (methods +0xFC and +0x100), among them the driver of the serial bus to the UEM |
| Calls from outside | six exports, for the drivers that carry PhoNet messages |
| Kernel data it uses by address | none found, except for 0x80000000 itself |

**Symbian is ENOS's idle task.** ENOS's scheduler counts whatever it
interrupted as its task 0x2C. With ordinal 390 it hooks into the kernel's
interrupt exit: 0x514AEA88 on the way in, 0x514AEAC0 on the way out, which says
whether to call 0x514AEB18. That one switches to an ENOS task, and returns when
only the idle task is left. So ENOS comes before all of Symbian, and Symbian
gets the rest. With ordinal 374 it also gives the kernel its idle function
(0x514AF3FC), which stops the clocks.

The start [EMU: breakpoints on the imports during a boot]: the entry makes its
objects, registers the hooks, maps its settings (flash 0x7F0000, 64 KB), and
starts its scheduler (0x514A6C08) before it returns. Apart from registers it
makes about 40 calls until then. From the next interrupt on its tasks run.

**What Linux does for it** [EMU]. The driver is mach-ngage/enos.c, off unless
the kernel is built with it (device/phantomos/README.md). With it ENOS gets
through its start-up, starts the DSP and exchanges the same three first
messages with it as under Symbian, and its tasks run beside Linux, whose user
interface works as before; over a minute of phone time without an error.

- Maps as Symbian does [EMU: its page tables]: flash 0 at 0x51400000, the
  peripherals 0x0C000000 at 0x58000000, 0x0D000000 at 0x58200000, and the last
  MB of RAM at 0x80000000. The kernel is at 0x40000000 (`VMSPLIT_1G`), so all
  this is kernel space.
- Puts copies in RAM in the place of the ROM pages with the pointers, and its
  own functions in them where the original does not do. Those that only touch
  registers, the library's helpers and Symbian's driver of the serial bus to
  the UEM run from the flash as they are. The flash is not changed by this.
- Calls the hooks from its own interrupt exit. ENOS's tasks do not mind Linux's
  SVC mode, where Symbian has them in UND mode, but its interrupt handlers
  check that they are in IRQ mode, those of FIQ sources in FIQ mode. So they
  are called in those modes, on a stack of their own.
- Passes on ENOS's interrupts: FIQ source 26 (groups 0 and 1), and IRQ sources
  4 (timer 4), 25 (groups 2 to 6), 46, 51 and 52. Source 25 is Linux's as well,
  for the keys, Bluetooth and the FBUS port, but most of its interrupts are
  ENOS's. Linux switches an interrupt off once its own handlers have not wanted
  nearly any of 100,000. That happened some minutes after the start and left
  ENOS, the keys and Bluetooth without theirs [EMU]; `irq.c` now exempts it. The FBUS port is ENOS's
  again, so Linux has no console there.
- Shows the first page of the flash at address 0. ENOS reads through null
  pointers before it checks them (0x516A6E72), and it maps that page itself, in
  Symbian's page tables, for a call of the chip's boot ROM (0x514BEE50). A Symbian
  program has Symbian's page with the vectors there instead (see "Commercial games"),
  so before a task of ENOS's runs, `enos_tables()` gives it the program's own page
  table for that call. In the emulator, which has no boot ROM to read, this only
  shows that nothing else breaks [EMU]; not yet tried on a phone.
- Sets up 0x58004720 to 0x58004747 in the on-chip RAM. Symbian's driver for the bus
  to the UEM keeps copies there of the registers that cannot be read, and ngboot's
  list of pages goes over them once the image is larger than 1.7 MB. ENOS changes
  single bits of these registers, so it wrote page numbers to the UEM; one bit there
  connects the line of the rocker's "up" to another pin. The copies start with
  what the phone's bootstrap writes: UEM 0x0F = 0x0F, 0x10 = 0x04, 0x1B = 0x28, the
  others 0. With all of them 0 the driver switched bits 3 and 5 of UEM 0x1B off, and
  the SIM card's switch (UEM 0x08) then read 2 whatever was written, so ENOS had no
  SIM card [DEV]. Now its first writes are those of a cold start of Symbian [EMU:
  compared], and the card answers [DEV].
- Answers `TLocale`'s constructor for it. ENOS takes the time zone from there when
  it asks for the time (0x514A50F4), and the original makes a kernel call. That
  ended Linux after 222 s, once the SIM card answered [DEV]; it does not happen in the
  emulator.
- Puts right what this start does to pins of others. The driver for the bus sets
  0x5815021A to 6, where Symbian has 0x84F6, and ENOS clears GENIO 12, the card's
  supply, and switches the light off. On a NEM-4 [DEV] most presses of the
  rocker's directions were lost then, the memory card did not answer any more, and
  the light stayed off. On Symbian the drivers of all these start after ENOS. So
  enos.c restores the pins and turns the light on again, and the card's driver
  starts last. With that all three work [DEV].
- Stops the DSP and gives it its clock, see "The cellular DSP" in HARDWARE.md. On a
  NEM-4 the DSP starts now, ENOS runs on and answers, and Bluetooth works beside it
  [DEV]. It registers with a real network there [DEV]. With Symbian's offline profile
  chosen before, it did not: the SIM card was read, but the signal stayed 0, and
  registration (resource 0x0A) said 8 [DEV, EMU]. ENOS keeps that profile in its
  settings, number 1 of group 0x32: its second byte is 1 then, else 0 [EMU]. Linux
  clears it in its copy of them, and ENOS finds the network [EMU].
- Maps ENOS's settings above 0x58004428. ENOS looks a flash block up in a table
  with an index past its end (0x514BE266), and what it finds there, the address
  of a register, sends it the right way only if the block is above it.
- Keeps ENOS from writing to the flash. ENOS has its settings in the last 64 KB
  of the first chip and writes there when it starts and with a call [EMU]. It
  gets a copy of them in RAM, and the 14 functions that write, erase and unlock
  for the kinds of flash it knows (0x5167E000-0x5167FFFF, table 0x516E51B4)
  lead to three of Linux' own. The 64 KB stayed as Symbian had left them, byte
  for byte, through a start and a call [EMU]. What ENOS wrote is gone after a
  restart.
- Takes the power key from it. ENOS masks the key's event at the UEM while it
  starts, by Symbian's driver, which goes by its copy of that register at
  0x58004744; so keypad.c changes both, over the first 10 s.
- Runs its own interrupt handlers on a separate stack while an ENOS task was
  interrupted, and holds its softirqs back until ENOS has nothing more to do.

**Messages** [EMU]. `/dev/phonet` (mach-ngage/enos-phonet.c) carries PhoNet
messages between Linux programs and ENOS, by the exports Symbian's drivers use:

| Export | At | Does |
| --- | --- | --- |
| 1 | 0x514A183C | cancel a request |
| 2 | 0x514A1554 | send; command 4 is a message, 0 means it was taken |
| 3 | 0x514A1654 | ask for the next message |
| 4 | 0x514A0A50 | register the client of a channel |
| 5 | 0x514A14CC | close |
| 6 | 0x514A13CC | open |

ENOS has 26 channels, each a PhoNet object: 0 is 0x4B, 2 is 0x37, 5 is 0x4E,
7 to 10 are 0x50 to 0x53, 13 is 0x39, 22 is 0x3C and 24 is 0x3E. A program
writes the channel's number as one byte, then the message (media, receiver,
sender, resource, 16-bit length, receiver's and sender's object, contents), and
reads messages in the same form. The number alone opens a channel.

Behind each channel ENOS has a ring for 125 messages (`ENOS_PROXY`), and it stops
the phone when the next one is still full [ROM]. So a channel that ENOS uses must
be read, also when nobody wants to know: 9, Symbian's SystemAgent, had 22 messages
40 s after the start [EMU], and five times in a night a phone stopped after
one to two and a half hours with "Sys_agent_proxy.c LINE: 550" [DEV]. The kernel
reads 9, 13 (self tests) and 22 (the audio DSP) itself and throws them away.

The radio goes on with resource 0x15 on channel 10, as Symbian sends it:

```
0A  00 00 00 15 06 00 00 53 00 01 01 00
```

Then ENOS reads the SIM card, finds the emulator's cell and sends a location
update, which the cell accepts. It camps again and tells channel 2 the network
(resource 0x0A, 001 01), in the same bytes as in a Symbian boot. It ran
on for almost a minute and a half of phone time without an error, which is as
long as was tried.

Network and calls, on channel 2 (object 0x37), without the header. T is a
transaction number, answers have the same; texts have two bytes a character,
the high one first. Recorded from Symbian with the emulator's network:

| Resource | From | Message | Is |
| --- | --- | --- | --- |
| 0x0A | ENOS | `T 02 00 N`, then N blocks; the first `00 L S x x n`, n characters | registration: S 0 at home, 4 searching [HYP: the others as in later Nokia phones], the network's name |
| 0x0A | ENOS | `T 1E 64 3C` | signal: 100 percent, -60 dBm |
| 0x01 | phone's software | `T 01 n`, n characters, `05 01 01 05 80 00 00 00 01` | dial [HYP: what the end means] |
| 0x01 | ENOS | `T 53 C ..` | taken, as call number C |
| 0x01 | ENOS | `T 02 C ..` | it rings at the other side |
| 0x01 | ENOS | `T 05 C 05 n`, n characters | a call for the phone |
| 0x01 | phone's software | `T 06 00 00`; answer `T 07 ..` | answer it |
| 0x01 | ENOS | `T 03 C ..` | the two are connected |
| 0x01 | phone's software | `T 08 C 85`; answers `0A`, `09` | end or reject it |
| 0x01 | ENOS | `T 54 C 10 ..`, or `T 04 C ..` without a traffic channel | the other side ended it |

**PIN** [EMU]. Resource 0x08, also on channel 2 and in the same form. Recorded from
Symbian with `--sim-pin`:

| From | Message | Is |
| --- | --- | --- |
| ENOS | `00 10 01 K ..` | the card wants a code: K 2 the PIN, 3 the PUK |
| phone's software | `T 07 K`, 11 bytes, 11 bytes | the code, ASCII digits, zeros after them; for the PUK the second field has the new PIN [HYP: Symbian's own was not recorded; the emulator's card takes it so] |
| ENOS | `T 08 00` | right |
| ENOS | `T 09 06 00` | wrong |
| ENOS | `T 09 08 00` | wrong, and now blocked |

ENOS asks once after its start. It did not again when the network was gone for a
minute and came back. If a phone asks later, Linux or ENOS has started again: the log
has "last end" then.

Without the PIN ENOS does not register. A call to 112 without it is not
possible from the Linux user interface yet.

**Messages** [EMU]. Channel 7 (object 0x50), resource 0x02. Recorded from Symbian,
which received a text message and answered it:

| From | Message | Is |
| --- | --- | --- |
| phone's software | `T 06 01 01 0D 08 06 06 00 00 00 00`; answer `T 07` | pass text messages on; sent once the radio is on (resource 0x15, `T C0 01 04`) |
| ENOS | `T 08`, five bytes, number of blocks, blocks | a message for the phone |
| phone's software | `T 09`, six zeros | taken; without it the network sends it again [HYP] |
| phone's software | `T 02 01 01 00 00 00 01 02 n 15 00 00 00 00 04`, four blocks | send one; n is the length from the 02 before it on [HYP: the rest] |
| ENOS | `T 03 S ..` | S 0: the network has taken it |
| phone's software | `T 14 01 00`; answer `T 15 S ..` | the settings on the SIM card (EF SMSP): S 0 and a block with the centre's number. ENOS refuses until the phone is registered |

The blocks are type, length with these two bytes and filled up to a multiple of
four, contents:

- 0x82: a number. Whose (1 the receiver's, 2 the service centre's), length, then
  as on the air: the receiver's with the number of its digits in front, the
  centre's with the number of its bytes;
- 0x80: the message. When it comes in: length, one byte, and the whole
  SMS-DELIVER of 3GPP TS 23.040. When it goes out: length in bytes, length in
  characters, and only the text, in the 7-bit alphabet. For other characters the
  third byte after the 15 is 08 (TP-DCS: UCS-2), and both lengths are in bytes: the simulated network got a Russian message right;
- 0x08: `08 04 01 A7`, how long the centre may try (A7: a day).

The user interface (device/phantomos/ui/phone.h, sms.h) uses these: it shows
network and signal, dials, takes calls, also while a program runs, and has text
messages and contacts, which it keeps on the memory card. On a NEM-4 with a SIM
card it registered, a text message arrived, and a call from another phone could be
taken and spoken in [DEV]. Calling and sending from there are untried.

**Sound** [EMU]. While a program is late with its samples the DSP gets silence.
Without an answer it repeats what it had. `/dev/sound` (mach-ngage/enos-sound.c) plays 16-bit samples, one
channel, 16000 a second, of one program at a time. With `O_EXCL` it is taken away from that one, whose
writes then end with EPIPE: so a call or a message rings while a game stands still, and the game opens it
again later. Tried with Puyo Pop and Puzzle Bobble VS [EMU]. As for Symbian's ring tones, ENOS passes the messages
between channel 20 (object 0x4C, resource 0xE8) and the cellular DSP, which plays
them: 0x20 opens a stream with the length and the addresses of two buffers, 0x23 starts it, the DSP
asks with 0x26 for the next 1024 samples and says for which buffer (0 or 1), 0x27
says that they are at its start, 0x2A closes. The buffers have to be where the DSP sees the
SDRAM, from 0x0A060000 to 0x0A3FFFFF: below that it has its own memory at the same
place [IMG]. The kernel's variables are in that range. The DSP waits for the
answer to 0x26 about 4 ms, then there is a gap. ENOS's calls and the answer have a
real-time thread of their own, `enos`. Without it a game got ahead of them: in FIFA 2005
52 of 833 answers came too late, up to 10.6 ms; now none of 1,150, at most 1.8 ms [EMU].
0x27 also says how many samples there are. If fewer than 1024 are queued the DSP gets
those, at least 512, and asks again sooner; before, it got 64 ms of silence.

Around it, channel 5 (object 0x4E) has ENOS's audio server (resource 0x0B) and its
tones (0x1F). All messages to these are Symbian's, byte by byte [HYP: what is in
them]:

- before a ring tone, kind and volume (0x00, 0x14), and after it, once the DSP has
  closed the stream, three of 0x19. Without these ENOS leaves the loudspeaker's
  amplifier on (GENIO 8), and it hisses on a phone [DEV]. The volume is
  the highest, 9, as Symbian has it for games; the user interface makes ring
  tones and programs quieter itself;
- ENOS opens the speech path of a call itself;
- for a call made here, the ringing at the other side: 0x1F 0x01 starts 425 Hz,
  one second of five, and 0x04 ends it;
- during a call, from its telephone server (channel 2, object 0x37). ENOS's
  audio server keeps wishes for each setting (1 the volume, 6 the way out, 4 and 5
  for ring tones), and the most important one counts. Before the first call's, 0x00
  01 asks for a number, 7 on Symbian and 4 here, which the wishes then have in
  their second byte: with a wrong one ENOS confirms them and does nothing. 0x14 n
  06 leads the voice to the loudspeaker, 0x19 n 06 back to the earpiece, 0x14 n
  01 with 0 to 9 in its 13th byte sets the volume. 0x11 asks what counts, and 0x12
  is the answer.

Open:

- what a phone needs on top: vibration for calls and messages;
- FIQ sources come as IRQs. Where ENOS holds off only FIQs, one can now come in
  between [HYP: nothing seen so far];
- the methods of the variant and of driver 1 that ENOS calls and that only
  write a line to the log yet;
- on a phone: ngboot stops ENOS as it runs, and the DSP,
  which starts only once (docs/HARDWARE.md, "Cellular DSP"), slept and stayed
  asleep: ENOS restarted the phone after 6 s. `dsp_hold()` in enos.c now sends
  it back to its start by its interrupt vectors. With that a phone got to the
  user interface once and stopped there; twice, after a full start of Symbian,
  the DSP did not react [DEV]. Two events that Symbian left behind could stop
  Linux in its interrupt handler, as nobody cleared them [DEV: read from the
  phone afterwards]: MBUS, group 0 bit 0, which ENOS switches on before it has a
  handler (irq.c switches it off), and the UEM's, group 2 bit 15 (keypad.c
  masks the UEM's events until ENOS runs). Linux stops where ENOS would restart
  the phone or switch it off, and notes the reason in the on-chip RAM (uem.c), which
  ngpeek can read afterwards if the phone kept its power. ngpeek has to read it at
  0x58004300: a physical address restarts the phone [DEV]. ngboot's own
  code goes over it when it starts Linux again, so ngboot first copies it into the
  image's device tree, and Linux puts it into its log ("last end");
- time: how late ENOS's interrupts may be when Linux holds them off. The SIM
  driver stands less than a character's time, 1.4 ms: with seven bytes of the
  card's answer waiting it took the end for reached too early, asked for the
  next file, and had no SIM card from then on, so no network [EMU]. Linux drew
  its start-up log with interrupts off, up to 14 ms for a line that scrolls,
  and that hit 14 of 20 starts. With them on (`tools/edit.py`) six of six
  found the network [EMU].

The emulator has a cell, a SIM card and ENOS' messages in its log, so all of
this can be tried without a phone and without a network.

### Music: the audio DSP

The NEM-4 has a second DSP with its own flash and codec. It reads MP3 files from
the memory card, decodes and plays them by itself; the phone only tells it what.
`/dev/adsp` (mach-ngage/adsp.c) starts it, carries the bytes of its serial port and
lends it the card; `ui/music.h` is the player. Everything here is as Symbian's Music
player did it in the emulator, where the DSP runs Nokia's program [EMU].

- **Start:** UEM 0x0B = 0xA1, GENIO 16 on, the high four bits of UEM 0x0F off, bit 5 of
  UEM 0x10 on. The display's light has the other bits of these two. The codec's supply
  is GENIO 25. Frames go over the FBUS port's second channel (HARDWARE.md): the DSP
  says hello with resource 0xD0 message 4, which wants message 5.
- **GENIO 16 and UEM 0x0B stay on** without music, too, as Symbian leaves them. The
  driver used to switch them off after each use, and two phones lost their card until
  a restart when the DSP was used [DEV]. Some of the DSP's pins are on the card's
  lines, so that is the likely cause, but the fix is not tried on a phone yet.
- **The card** has one bus, so only one can have it. For the DSP GENIO 15 goes on, 12
  off and bit 2 of UEM 0x10 on. Afterwards all go off, 12 comes back and the card
  starts anew; mmc.c then gives it the number it had, so that Linux' MMC code sees
  nothing of it. A request of Linux' meanwhile waits, the player hears of it by
  `EPOLLPRI`, pauses, gives the card back and tries again 1.5 s later. If it does not
  do so within 4 s the driver takes the card.
- **Messages** have resource 0x82; the answer's number is 0x60 higher. After two
  objects, a transaction and the number:

  | Message | Meaning [HYP, from what the player did] |
  | --- | --- |
  | 4D `000B 0000` | there is a card |
  | 1F `0004 0000` | forget the files |
  | 1F `0004 000F` length, path | open `\folder\song.mp3`, two bytes a character and a 0; the answer ends with the file's number |
  | 1C `0001` and 10 zeros | clear the player |
  | 10 `0001 0001` file, byte (4), `0000` | play from there |
  | 10 `0001 0002` file and 6 zeros | pause; the answer ends with the byte |
  | 1B `0001 0001` or `0002` file, `0000` | seconds played, or of all; 0 until it knows |
  | E0 `0003 0002 0001`, E0 `0003 0001 0040`, 4B `0003 0002` | sound on; 4B `0003 0000` off |
  | 18 `0003 0003` n `0014` | n is how much quieter; 0x37 is silence |
  | 17 `0003 0003` n | the codec's volume, 0 mutes |
  | E2 `0001 8014` file | from the DSP: the song is over |

  Another song needs the pause first: without it the DSP stays silent.
- **The loudspeaker** is ENOS's. On channel 24 (object 0x3E), after 0x00 0B has asked
  its audio server for a number n, 24 n 01 and four wishes (0x14) for the way out, the
  volume and two more open it, and 0x19 and 24 n 00 close it. Without them only a
  headset plays [HYP: the emulator's sound does not tell the two apart].

- **Cards of more than 1 GB do not work.** On a phone with one of 1.89 GB the DSP answers all
  messages, but 1F `0004 0000` ends with 802E BEEF instead of zeros, and so does opening a
  song [DEV: NEM-4, 2027-01-01]. In the emulator, where Nokia's program runs, cards of 512 MB
  and 1 GB play and those of 1.5 and 1.89 GB fail (8029 BEEF). What matters is the block
  length in the card's own description (READ_BL_LEN of the CSD): more than 1 GB needs 1024
  there. A card of 512 MB that says 1024 fails, and a large one that says 512, with a file
  system of 1 GB, plays. The DSP asks the card itself, so Linux has no way around it.

No song has been heard on a phone yet.

### The FM radio

The receiver behaves as a TEA5767 [HYP, from what ENOS writes to it]: GENIO 9 is write or
read, 23 the clock, 24 the data, five bytes at a time. ENOS has it, with its supply (UEM 0x0B
bit 2), and a server for it, resource 0x3E. Its sound goes through the audio DSP's codec,
so the DSP has to run. All of this is from Symbian's Radio app in the emulator, with a model
of the chip [EMU]; no sound has been heard, and no phone has tried it.

- **To ENOS** (channel 24), after the objects and the transaction:

  | Message | Meaning | Answer |
  | --- | --- | --- |
  | 00 and 11 zeros | on. The third zero asks for a headset if it is 1, and then ENOS refuses without one | 15 00 00 |
  | 01 0D 00 | off; the next start goes back to the station | 15 01 00 |
  | 01 0E 00 | off, and forget it | 15 01 00 |
  | 08 08 11 00, kHz (3 bytes) | to this station | 09, the last 4 bytes are kHz |
  | 08 04 or 05, 12 and 4 zeros | search up or down; 11 and 13 are other levels | 09 |

  16 08 is an error. A tuning before the answer to the start is lost. If ENOS has never had a
  station it starts at 0 kHz, which its own check does not allow, and the phone restarts: so
  01 0E 00 goes first.
- **Limits** [ROM]: ENOS's search goes round at 87500 and 108000 kHz (flash 0x250740, 0x250DEA).
  The function that sets the chip's divider (0x251B38) only checks for 70001 to 119999 kHz.
  PhantomOS keeps to 87.5 to 108 MHz. What the receiver does outside that has not been tried.
- **To the audio DSP:** 4B `0003 0004` connects the codec's line input with its output, 17
  `0003 0003` n is the volume. Symbian's ten steps for a headset are 55 5E 65 6B 71 76 79 7B
  7D 7D; for the loudspeaker n is 1 and ENOS's wish 1 has 0 2 4 6 8 10 12 13 14 15.

## The other way in: from flash, without Symbian

This stays an option beside the memory card (Michael, 2026-12-27). It would
boot into Linux by itself, without Symbian's start first, and code that runs
in place from flash leaves more of the 16 MB free.

The start-up code in sector 0 has to stay: a phone with a changed one never
runs (FLASHING.md 12.1), and it sets up memory, clocks and display anyway. It
then checks two MD5 sums, which can be made to fit, and jumps to the Symbian
kernel. That jump is the place to take over: on phone C a branch at the
kernel's entry (flash 0x321054) ran our own code about 2.6 s after power-on
[DEV]. From there a small loader copies Linux from flash to SDRAM and starts it
as ngboot does. Symbian never runs, and the flash it takes, some 20 MB, could
hold Linux and its files [HYP].

Open before that:

- **Watchdog.** Code started there was switched off 36 s after power-on, though
  it fed the watchdog (FLASHING.md 12.3). The likely cause is a sequence that
  Symbian writes to UEM register 0x16 first [HYP]; it has to be tried on a
  phone.
- **Clocks and chips** that Symbian's drivers set up and the start-up code does
  not: FBUS still ran from 13 MHz there [DEV].
- **Flashing** needs the box and Michael's OK for the phone. The security
  record in sector 0 and the permanent memory at 0x007F0000 have to stay.

**Memory** [EMU], with the user interface running, of 16384 KB: 13192 are left
once the kernel is in, 11028 free and 10360 available to programs; before it was
11876, 9204 and 8640. What it took (device/phantomos/ngage.config):

| Left out | Kernel's code and constants |
| --- | --- |
| names of its functions, parts no program here uses (asynchronous I/O, namespaces, core dumps and others) | 3656 to 3317 KB |
| what nothing refers to (`LD_DEAD_CODE_DATA_ELIMINATION`), 61 of 63 virtual consoles | to 2737 KB |

In December 2026 another 256 KB went to programs, measured in `/proc/meminfo` of the
telephone's build: 12296 KB are left once the kernel is in, before 12040. Left out are the
pairing of Bluetooth Low Energy, which the module does not have, with the elliptic curves,
ciphers and random numbers that only it used; the settings of Ethernet cards; and the
tables for the list of callers after a crash, which were addresses only
(`device/phantomos/tools/edit.py`). `/sys` would be another 60 KB, but battery, light,
clock and vibration go through it.

The rest is in tables that now start small (`BASE_SMALL`, `SLUB_TINY`). Without
the names, a crash in the log has addresses only; System.map of the build has
the names. Largest in what is left: network with Bluetooth 0.9 MB, the
kernel's core, drivers and file systems 0.6 MB each. The telephone takes 1 MB
of its own. Open: compressed swap (zram) would give programs more, at the cost
of time.

## What Linux needs

1. **Done in device/phantomos:** the machine and its device tree, interrupt
   controller, clock event and clock source, the UEM's watchdog, restart and
   power off, FBUS as serial port, the NEM-4's display, its light and keys
   with the power key, memory card with DMA, the Bluetooth module, by which ngage-link reaches it
   [DEV].
2. **For an everyday phone:** ENOS (above), sound,
   battery and charger, deep sleep, without which the battery
   does not last.
3. **Done in the emulator:** MP3 through the audio DSP (below).
4. **A project:** Bluetooth for headsets.

Some N-Gage games run on it, too: see the next section.

Changed in Linux' own code (device/phantomos/tools/edit.py):

- **Cleaning the D-cache by index.** On the N-Gage bit 31 selects the way
  [HYP] (arm915t.c), and the ARM925 code goes through the 256 lines only
  [SRC], so half the cache would stay dirty. The port goes through both, a
  line at a time, as Symbian does. It first used TI's operation "clean the
  whole D-cache" (c7, c10, 0) and then invalidated the cache; on a phone that
  lost data when interrupts came often: a new page table was not empty, every
  time [DEV]. [HYP] The operation ends early when an interrupt waits, even with
  interrupts off.
- **Sleep in the idle loop.** The ARM925 code turns the I-cache off for the
  "wait for interrupt" (c7, c0, 4) and on again after it. A phone then ran into
  wrong instructions: after 79 and 82 s in normal use, after 5 wake-ups with
  2000 interrupts a second [DEV]. With the I-cache left on it took 167,000
  wake-ups in 88 s without a fault [DEV]. Symbian and ENOS do not use the
  instruction at all.
- **The TI configuration register** (c15, c1, 0). Linux sets "transparent
  mode" there for that loop. What a phone's ARM915T does with it is not known,
  so the port leaves the register alone.
- **Restart.** The ARM925 code resets an OMAP chip by a register the N-Gage
  does not have; that is left out.

**Power** [DEV]. `/sys/module/uem/parameters/milliamperes` says what the phone takes
from its battery, below 0 what it gets from a charger; the System page shows it. At
rest it is 48 mA, 21 hours of a full battery, and the light adds 150. A phone whose
battery lasted 6:42 h took 150 mA on average, so [HYP] its light was on most of the
time. The processor waits 98 % of the time then. What helps is the chip's deep
sleep, with which Nokia's software gets to 5 mA; see HARDWARE.md for its steps.

**An empty battery.** Nokia's phone software switches off near 3.4 V by no longer feeding
the watchdog, but here Linux feeds it. So a phone ran on to the 2.8 V of its hardware and then
did not start again, with a charger neither, until it had been on that for minutes (issue
#16). `battery_look()` in ui.c now switches off when the voltage has been below 3.4 V for
25 s and nothing charges. ENOS keeps the voltage it measured at 0x80022A2C, in mV [EMU:
V4.03; 3908, 3611, 3473 and 3392 there with 3900, 3600, 3460 and 3380 set]. Not tried on a
phone.

**The level while it charges.** Nokia's bars then only run in its picture (issue #19: always
1 of 7 on a phone), and the charger's current raises the voltage, by some 120 mV at 800 mA
in the emulator. uem.c makes the bars from ENOS's voltage less the current at 0.2 Ohm, and
does not let them fall until the charger is gone. [EMU] On the charger 8, 15, 30, 50 and 80 %
give 1, 2, 3, 5 and 7 bars; without one Symbian has 1, 2 and 3 for the first three
(HARDWARE.md, "Battery model"). Not tried on a phone. Beside the voltage ENOS keeps its own limit for switching off: 3400, at 0x80022A3A.

**Deep sleep** is on unless Settings has it off: depth 3 below. It has run in the emulator and on a phone
(first N-Gage, not the QD). `deep-sleep.S` takes ENOS's steps, `idle.c` decides:

- ENOS has to agree. Its own two counts and the time until the radio listens next
  are asked as its idle loop does (`enos_may_sleep()`, HARDWARE.md);
- the light is off, no DMA channel, sound or byte on FBUS is under way;
- Linux's next event is at least 31 ms away. Timers 1 and 2 stand still meanwhile, so
  timer 5 wakes the processor for it, and says afterwards how much time went by;
- anything else that may wake it does so too: keys, ENOS, Bluetooth.

Without all that it takes depth 2. ENOS itself had to be told one thing: its
`Audio_sos_proxy.c` keeps messages for Symbian's sound driver and tries again every
10 ms until that takes them. Nobody does here, so the first text message ended all
deep sleep; now ENOS believes that the driver has been and gone, and drops them [EMU].

In the emulator, with the network on and the light off, the phone is in deep sleep 89 % of the
time, 5 to 6 times a second, and also 88 % with the bridge connected over Bluetooth. A text
message, a call, a message over Bluetooth and keys come through as before, and
Linux's clock stays right [EMU]. The emulator's battery then gives some 9 mA instead of 44; that
is worked out from the manual's 5 mA (HARDWARE.md, "Battery model"), not measured.

On a phone, light off and on battery, in turns of 0 and 3 over about 5 minutes: 0 took 41 mA in the
median (half of the readings 38 to 49), 3 took 25 (22 to 28). In one minute it was in deep sleep
404 times, and each time it woke up again [DEV: NEM-4, 2026-12-31]. That is more than the emulator
says. [OPEN] Why. Calls come through with it on a phone as well [DEV: NEM-4, 2027-01-01]; [OPEN] text
messages and Bluetooth there. The setting is called `deep` in settings.txt: files from when it was
off at first have a `deepsleep` 0 that nobody chose.

ENOS's light sleep is a smaller step. `mach-ngage/idle.c` has it as well, and
`/sys/module/idle/parameters/depth` chooses: 0 waits for an interrupt (c7, c0, 4), as
before and as set, 1 stops the processor's clock, 2 also leaves the SDRAM to its own
refresh unless DMA, sound or the DSP may want it; `slept` counts each. The emulator says
if something uses the SDRAM meanwhile, and nothing did, at a start, with a message coming
in and on the QD's version [EMU]. All three run on a phone [DEV: NEM-4]. They
save nothing that can be seen: at rest on battery, without the bridge and in turns of 5 s
for 4 minutes, 0 took 42 mA in the median, 1 took 44 and 2 took 44, half of the readings
within 3 mA of that. More than half of all readings were left out, being above 140 mA as
with the light on; [OPEN] why so many. With 2 the SDRAM was seldom left alone, 1854 times
against 29193 of 1 [DEV: NEM-4, 2026-12-31]. So it stays at 0.

The light has five levels in the settings, a fifth of it each. Some time after it the
display goes off as well (`lcd.c`), not while a program or a call is in front, and at
once when the keypad is locked. The key that wakes it does nothing else.

## Symbian's programs

Can Linux run them? Yes: programs with threads, files, pictures, text and keys
do, among them games made with SDL, with their sound, in the emulator only
[DEV]. So do most of the commercial games tried, which use Symbian's user
interface; see "Commercial games" below.

A program consists of its own code and calls into Symbian's libraries, which are
in the phone's flash at fixed addresses, ready to run. All of them reach the
kernel through `euser.dll`, by 229 SWI instructions in one table at 0x503AC504
(V4.03) [ROM]. So Linux needs neither the libraries nor their source, only its
own answers to these calls. `device/phantomos/symbian/epoc.c` shows the
flash at its Symbian address in a process, puts branches to its own code in a
copy of the table's page, loads the program, sets its imports and starts it.
`kernel.h` there has the answers, `files.h` those about files, `servers.h`
connects programs with servers and loads libraries, `screen.h` is the screen and
the keys, `sound.h` plays sound (`CMdaAudioOutputStream`) through `/dev/sound`, which
only the version with ENOS has; in the other one it takes sound and throws it
away at the right pace. `tone.cpp` plays tones at every volume: in the emulator they
come out as loud as on Symbian, within a few percent for 200 Hz and 1 dB quieter for
1 kHz. In seven seconds two gaps of 3 and 5 ms were left [EMU].

`position.cpp` prints what `Position()` says and when. On Symbian a buffer counts as
a whole from when it starts to play, not sample by sample; about three buffers are
taken before their time, however long they are; and the position is 0 again once the
sound ran dry, or with the first buffer after a stop. `sound.h` does the same [EMU].
Games decide by it when to write more: while it always said 0, FIFA 2005 wrote two
buffers of silence and nothing after that.

In a match FIFA 2005 writes by a clock of its own, though, 1 or 2 % less than is played,
so what is ahead became nothing about every half a second. `play()` therefore asks the
device how much is left (`SNDCTL_DSP_GETODELAY`), and with less than 48 ms each sample
lasts up to a sixteenth longer. Then there are over 200 blocks in a row without a gap;
some are left where the game loads [EMU].

`Stop()` gives the buffers back with -39, and that the sound is over the game hears
later as a call of its own [ROM]. With -3 at once, inside `Stop()`, The King of Fighters
deleted its player twice and ended when a fight began [DEV].

Four more things that games count on:

- The objects for a buffer that comes back and for the end have the priorities 20 and 19
  [ROM]. With 0 no buffer came back in Puzzle Bobble VS as soon as a match had begun, as
  the timer for its next picture was always due: a match had no sound [EMU].
- Puyo Pop asks for the position before it writes the first buffer after a stop, and
  writes none if it is not 0. It had sound in its menu only [EMU]. The position is 0 now
  from when the game is told of the end. That Symbian does so is a guess [HYP].
- Tomb Raider writes blocks of a second while it loads. `/dev/sound` held half a second,
  so the blocks came back at once, the game wrote 60 a second, and Lara's Home did not
  get done loading. The device's queue grows to 4 s now when a program writes such
  blocks, and no more is taken ahead of time than it holds [EMU].
- What waits is dropped at a stop (`SNDCTL_DSP_RESET`), if no other stream plays.

`hello.cpp` there prints formatted text, multiplies 64-bit numbers, allocates,
leaves and is caught, sorts an array and waits; it ended with the right results
[DEV]. `threads.cpp` is for step 1 below: it prints 69 lines about threads,
priorities, semaphores, mutexes, chunks, timers, active objects, panics and
crashes. Symbian and Linux, both in the emulator with V4.03, print the same 69
[DEV]; it makes 43 different calls. Emulator only, not on a phone.

`files.cpp` is for step 2: 290 lines about names, wildcards, folders, sorted
lists, reading, writing, sharing, attributes, times, renaming and drives, again
the same on both [DEV].

A program's file calls are in `efsrv.dll`, which stays in the flash as well. It
turns each into a message to the server FileServer: a number and up to four
values [ROM]. `files.h` answers these. For a program, E: is the memory card, C:
the card's folder `nglinux/c`, D: a folder in memory, and Z: the ROM, whose files
are read where they are. The phone's own C: is not touched. Linux keeps the card read-only and makes it writable only
from a program's first change until it waits with no file open for writing.
Not there: locks on parts of a file, formatting, volume names,
messages about changes by others (a request for them waits for ever), and names
with letters outside Latin-1.

A game gets a folder of its own in `nglinux/symbian` or `nglinux/games` on the card, with the files
that its own card had: `nglinux/games/NAME/system/apps/...`. That folder is the
program's E:, and its C: is `nglinux/c` in there, so games cannot get at each
other's files or saved games. `files.cpp` prints the same lines from such a folder
[DEV]. Games in the menu lists these folders, by name without what is in brackets,
and starts the chosen one's `system/apps/X/X.app` or `X.exe`; with more than one
it asks which. The runner is in the image, as `/bin/epoc`.

Games ask Symbian's driver `MmcIf` for the number of their card (CID).
`card.h` answers it as Symbian's own does [ROM; see KNOWN-ISSUES.md, "An ECP
game's card"]: with the number in the folder's name ("MMC-ID ..."), else with
that of the card in the phone. An ECP game's own files hold a part of it, which
goes in if the name has another or none; this and the reading of names is the
emulator's code. `card.cpp` shows the answer [EMU].

`window.cpp` is for step 3: 77 lines about a window, the screen, and every key
except the menu and red ones, with repeats; again the same on both [DEV]. How the
screen works [ROM, DEV]:

- **Pictures and fonts.** Symbian's bitmap server, `fbserv.exe`, has no variables
  of its own, so it runs straight from the flash as one more thread of the
  program. It makes the bitmaps and reads the phone's own fonts. The libraries
  for drawing (`fbscli`, `bitgdi`, `fntstr`) and the screen driver (`scdv`) are
  the phone's as well.
- **Drawing.** `scdv` gets the screen's address from the kernel, draws there and
  tells the device `Lcd`. Linux's framebuffer has the same format, 4096 colours
  in 16 bits, so that is where it draws. The picture begins 32 bytes after the
  address that the kernel gives.
- **Windows and keys.** The window server has variables, and more to do than a
  game in full screen needs. `screen.h` answers for it: windows are remembered
  but nobody draws them, only `CDirectScreenAccess` is there. The red key ends
  the program.

### Commercial games

Tried with V4.03, in the emulator [EMU], FIFA 2005 and Tony Hawk's Pro Skater
in the version with the telephone and sound as well:

| Game | On Linux |
|---|---|
| FIFA 2005 | menus and a match |
| Pathway to Glory: Ikusa Islands | menus, a new campaign, up to its first mission |
| Tony Hawk's Pro Skater | menus and a level |
| Glimmerati | menus and the race of its demo |
| Habbo Islands | menus, saves its profile, its first mission starts; its menu with a bridge chosen [DEV]; it can be left |
| SSX Out of Bounds | menus, a new profile, up to the start of a race |
| Civilization | menus, a new game, its map and first dialog |
| Mile High Pinball | menus and a table |
| High Seize | menus, and it can be left |
| Crash Nitro Kart | its main menu [DEV] |
| Splinter Cell: Chaos Theory | menus and its training mission |
| The Roots: Gates of Chaos | up to its menu, options, and it can be left |
| The King of Fighters Extreme | menus and a fight |
| Colin McRae Rally 2005 | menus; not yet a race |
| Pandemonium! | menus, a new game up to its first level's loading |
| Requiem of Hell | menus, a new game up to its first scene, and it can be left |
| Spider-Man 2 | menus, a new game, up to the end of its first flight's loading |
| Pathway to Glory | menus, N-Gage Arena up to its login |
| Call of Duty | menus, a new game up to its first mission's loading |
| Tomb Raider | menus, Lara's Home |
| Worms World Party | menus and a match |
| Puzzle Bobble VS | menus and a match |
| Puyo Pop | menus, a match, its options |
| The Elder Scrolls Travels: Shadowkey | its intro [DEV], after half a minute without a picture |

On a phone they start, too [DEV], but with the first version: Tony Hawk's Pro
Skater seemed to stand still with its loading bar full (it needs one to three
minutes then, see "Speed" below), Glimmerati's pictures came unevenly, Pathway to
Glory restarted the phone at its first mission, and the phone hung when a game
was left. The last two do not happen in the emulator and are open.

An `.app` is a library. As on Symbian, `AppRun.exe` from the ROM starts it, and
the servers it wants start with it, also from the ROM: the window server
(`ewsrv.exe`), the one for fonts and pictures (`fbserv.exe`), the application
framework's (`eiksrvs.exe`), the application list, and for some games those for
communication (`c32exe.exe`). `modules.h` loads the game's own files and
libraries, `locale.h` has the language, and `phone.h` tells programs that ask
the telephone server (`EtelServer`) that there is no call. All of them are
threads of one Linux process, and Symbian's processes exist by name only.

What games count on [EMU, unless noted]:

- **Places in memory.** Symbian gives each program its variables at 0x400000, its
  stack at 0x500000 (at 0x400000 without variables), and each further chunk the next
  free 1 MB from there on. Tony Hawk's Pro Skater keeps such addresses in 24 bits.
  `place()` does the same for the game; the servers, which on Symbian have an address
  space of their own, come after 0x04000000. The heap is right behind the stack, in
  the same chunk, and The Sims counts on that: `place_stack()`. For games
  `AppRun.exe` asks for 32 MB of addresses for the heap. The variables of its
  libraries come after them, and Tomb Raider finds its own again only below
  0x02000000. A heap gets 12 MB of addresses here, more than a program can fill.
- **What is at address 0.** Any program may read 0 to 0x1FFF on Symbian, where the
  kernel's page with the vectors is, twice [EMU, on Symbian]. Worms World Party does,
  through null pointers, and goes on with what it finds. `enos.c` puts that page
  there for the program that asks for it. Without ENOS, as on a QD, `epoc.c` maps it
  itself, for which `tools/edit.py` takes out ARM's rule against that; before, the
  game ended there.
- **What is below the stack pointer.** Symbian's kernel has a stack of its own. A
  routine of Worms World Party that copies pictures keeps seven registers below the
  stack pointer, and Linux put those of an interrupted thread there. They are
  farther down now, and those of a kernel call are not on the program's stack at all.
- **What a TRAP leaves.** The kernel links each `TTrap` to the one around it, at
  0x40. Ghost Recon unpacks its files with a size that it never sets. On Symbian
  this link happens to stand there, an address and so large enough; with 0 there it
  ended at its first file. Found by stopping both at the same place [EMU].
- **A slow view server.** Symbian's gives a program ten seconds to answer and then
  ends it (ViewSrv 11). X-Men Legends takes longer at its first start, when the
  phone's inbox is made as well, so this one panic is not carried out.
- **Keys from the program itself.** System Rush sends some to the window server with
  `UserSvr::AddEvent`, and so does Colin McRae Rally 2005 after its first logo.
- **The processor's clock.** Some games set it, with the driver `NGCLK.LDD` and its
  device "PLD01"; its interface is in the source of ngagesdk/gta3. `clock.h` is that
  driver. While the game runs its wish counts, not the menu's.
- **Is somebody connected?** About 30 games ask at their start or end whether there is a
  Bluetooth connection, with `L2CAP` of the socket server. Symbian's Bluetooth does not
  run here, so without a bridge `network.h` answers itself: none. The Roots ended with
  "System Error" without it [DEV].
- **The phone's state.** Before each sound Pathway to Glory asks the SystemAgent
  (`Sysagx.exe`, which starts from the ROM as well) if there is a call. On Symbian
  the phone's own programs tell it, and with nobody to do so it says "unknown",
  which the game takes for a call: it stayed silent. `phone_state()` in
  `servers.h` has what it says on Symbian while nothing happens; `states.cpp`
  prints that. The game's own volume is a third at first, which is quiet.
- **Free memory.** FIFA 2005 ends if there are less than about 5.5 MB, Pathway to
  Glory with less than about 6.5 MB. Tony Hawk's Pro Skater wants 8,500,000 bytes:
  it compares. With the telephone Linux had 8,376,000 to offer. Now the kernel
  keeps 128 KB from programs instead of 440, and records fewer lines of its log.
  The files of the ROM take no memory, and a game's file is dropped from the cache
  once it is loaded. Glimmerati asks for 3760 KB in one piece; with the telephone
  3684 were left. Linux gives memory away before it is there, and later ends the
  program when it is not: `memory_there()` therefore looks first, and the game
  gets KErrNoMemory as on Symbian. What only threads need is now apart from the
  other kernel objects (`struct running`), some 170 KB less for a large game, and
  init waits for the two programs that it keeps running itself, without a process
  for each. With that its story mode runs beside the telephone [EMU: up to the
  first drive, 2026-12-29].
  Pathway to Glory asks the HAL: with 6488 KB free it ends, with 6534 KB it goes
  on. Beside the telephone there were 6348 KB. `CONFIG_MEM_ALLOC_PROFILING` showed
  some 500 KB that Linux sets aside at its start and nothing here needs: DMA
  memory for allocations that cannot wait, transfers for iomap file systems, and
  64 requests for the card, which gets 4 now (tools/edit.py). The game then finds
  6952 KB, and its first mission starts beside the telephone, too [EMU].
- **The memory before a picture.** FIFA 2005 sometimes draws one line above its
  picture. On Symbian other programs' pictures are there.
- **`MOVS PC` in user mode**, where there is no saved status to restore: Tony
  Hawk's Pro Skater uses it as a plain jump. `qemu-arm` stops there.
- **Writing its own code** with `RDebug`, as Glimmerati does to decrypt it.
- **Code in a chunk.** Glimmerati copies a part of itself into a chunk for code
  (`RChunk::CreateLocalCode`) and jumps from there back into the program. A `BL`
  reaches 32 MB, so such a chunk has to be near the programs, as on Symbian.
- **A card that is read-only.** On Symbian an ECP game's card cannot be written:
  opening for write, creating, deleting and renaming give -21, removing what is
  not there gives -1. For a folder with such a game `files.h` answers the same.
- **Calls that nobody had made before.** `User::SetHomeTime` ended Habbo Islands at
  its start, `RThread::RaiseException` a little later. The time that a game sets
  is its own now, Linux keeps its clock. For an exception in the thread itself
  the kernel only says -2, and EUSER calls the handler [ROM]; in another thread
  `raise_in()` calls it and lets the thread go on where it was. Still missing are
  calls for drivers, for debuggers and about how much memory a thread has.
- **The start code of a library.** EUSER calls it for each library that is new to the
  program, with those that this one needs, and asks the kernel for the list [ROM].
  The kernel said that none was new, which most games do not notice: their start
  code does nothing. Civilization's keeps an address there (`Dll::SetTls`), and
  ended at the first use of it. `start_codes()` has the list now, without the ROM's
  libraries. It also needs 6348 KB of free memory.
- **Settings of the phone.** Mile High Pinball's library for vibration asks
  SharedDataServer if the active profile allows it, and ends the game when nobody
  has said so. On Symbian the phone's own programs copy these settings
  (`100058fa.ini`) to C: when a new phone starts; `first_profile()` writes them.
- **Memory that is only reserved.** Mile High Pinball enlarges its heap by 6.7 MB
  at once and uses little of it. The kernel filled new memory with a pattern, as
  most free memory on Symbian has it, so all of it was gone; on a phone with the
  telephone the game closed at its title, with 40 KB left. Pieces of 1 MB and more
  stay empty now, and 3.7 to 6.8 MB are left [DEV]. If a game does write to all of
  it later and there is not enough, Linux ends it. Habbo Islands wants 7000 KB in
  one piece and had 6952, Crash Nitro Kart 6704 KB and had 6580: both ended at
  once, without a word about memory. Habbo Islands then uses 2.3 MB of it and Crash
  Nitro Kart, with its menu, 5.5 MB. So such a piece may be up to 1 MB larger than
  what is free [DEV].
  Atari Masterpieces Vol. 2 only looks: besides its 3 MB it asks for 96 pieces of
  50 KB, gives them back, and says that the memory is full if it did not get all of
  them. 2.6 MB were missing. So pieces from 32 KB on stay empty as well once little is
  left, and may be up to 3 MB more than what is free; its menu and a game run [DEV].
- **Gaps in the sound.** The same game keeps three buffers of 40 ms ahead, counted by
  the position that it asks for, and sometimes comes back after 140 ms only. When a
  stream runs dry in the middle, it may be one buffer further ahead from then on, up to
  250 ms, and the position it is told is as much further. In 100 seconds with its menu
  and a demo the sound ran dry five times, all in the first three seconds; before, each
  slow stretch had such gaps [DEV, from the times of the buffers; nobody has listened yet].
- **Free memory that is told.** The Elder Scrolls Travels asks for it, waits for a
  second and ends by itself with 6568 KB; with 7032 it goes on. A phone had 5532, and in
  its intro 3 MB of those are still free. So the HAL's answer is 1.5 MB more than
  there is [DEV]. A program that asks for memory that is not there gets none, as before.
- **The Bluetooth server.** Splinter Cell: Chaos Theory connects to `BTServer`.
  Its library, `BTSrvClient.dll`, starts `BTServer.exe` if it does not find it, and
  waits for a signal that this program never sends [ROM]; on a phone it runs from
  the start. Here a program always finds it, and it starts with the first session.
- **Requests of a closed session.** High Seize closes its connection to the
  SystemAgent with a request in it and then waits for that. The server answers when
  the session ends, and the kernel now passes this on; before, the game hung when
  it was left. That Symbian does so follows from the game [HYP].
- **The game in front.** On Symbian the application framework runs before any game.
  Here it starts with it, and its windows take the foreground for a moment. The
  window server keeps that for the game, which reads it with its first event: in
  front, behind, in front. The Elder Scrolls Travels ends when it is behind, so it
  closed at once [DEV]. `hide_old_focus()` in `servers.h` drops what is older than
  the first event.
- **Vibration.** The games' library for it, `VIBRACTRL.DLL`, does nothing on an
  N-Gage, although the phone has a motor. On an N-Gage QD it loads `vbrdrv.dll` from
  the ROM. `vibra.h` is that driver on both. It ends each vibration after 15 s; the
  kernel does so after 16, and when the game ends. The library asks `HAL::Get` for
  attribute 4 and does nothing if that is the first N-Gage; attribute 5 is for games
  that leave their vibration out by themselves: SSX Out of Bounds in its own code,
  Mile High Pinball through `GAMEUTILS.DLL`, where the first model is "GD101" [ROM].
  For a game that has the library, `modules.h` answers with a later model to both.
  With 5 alone, games offer the option and the library still does nothing. These call
  the library: Mile High Pinball, SSX, The Roots, WWE Aftershock and Worms World
  Party. Call of Duty, Habbo Islands and Xanadu Next bring it along and never use it,
  and Rifts has none. Pinball vibrates only when the ball hits a creature that has
  several lives, for one second, and for two when that was the last one [ROM]; bumpers
  and flippers never do it. With its own call moved to every hit, the values arrive in
  the UEM's register, on and off again [EMU]. In the emulator SSX and WWE Aftershock
  switch it on when they start [EMU], and SSX has been felt on a NEM-4 [DEV]. Games ask
  for 100 per cent, which is 15 of 15 and hard. "Vibration" in Settings makes 7, 10 or
  15 of it, or nothing, and lets one feel it; 10 is what it starts with
  (`strength.h`).
- **The light.** The games' library for it, `LIGHTDRV.DLL`, goes through
  `DSCLIENT.DLL` to a server that wants a driver of ENOS. Without it Warhammer 40,000
  used an object that was not there and ended at once. The five functions that the
  library uses do nothing now and say that it went well: the light is PhantomOS's own.
- **Categories of characters.** `TChar::GetCategory` knew only ASCII. Symbian's text
  layout draws what is no separator, so the U+2029 that ends the text of an editor was
  a box behind the name in the login for N-Gage Arena (Pocket Kingdom), which nobody
  could delete. `category()` has the separators, control characters and Europe's
  letters now.
- **Datagrams without a connection.** On Symbian the first datagram dials. The program
  that connects SSX to Arena, `AIRPLAYSERVER.EXE`, counts on that and never asks for a
  connection, so it waited for one that nobody made. `network.h` dials by itself then,
  and hangs up 30 s after the last socket was closed. With `RSocket::Bind`, which was
  missing, SSX gets its library from PhantomLink's server, logs in and shows Arena's
  menu [EMU].
- **A server that refuses.** PhantomLink's server keeps a lost connection for 20 s and
  refuses a phone that it still has, with the same answer as for a wrong access key.
  So a second connection soon after the first failed, in games and in the update.
  Both ask again every 5 s now, for 25 s.
- **The telephone line.** SSX Out of Bounds asks the telephone server for the number
  of lines, for the state of the line and to be told when it changes. `phone.h`
  has one line, which stays idle; what waits for a change ends when it is cancelled.
- **The phone's identity.** The library for N-Gage Arena in Call of Duty asks the same
  server for the phone's maker, model and serial number (request 1000 of `bscgsmcs.h`)
  and for the number of the SIM card (2167 of `advgsmcs.h`). With "not supported" for
  the first the game ended after half a minute without a picture. `phone.h` tells the
  first as Symbian does; for the SIM card it has a number of a test network, not the
  real one. Now its intro and its menu come [DEV].
- **The folder for messages.** That library also writes a text message when the game
  starts. With a game's empty C: Symbian's `MailInit.exe` makes its accounts at that
  time, on a phone it did so when the phone was new, and it locks the folder for 3
  seconds. The game's request was refused, a note "System error" came in front, and
  the game ends when it is behind before it is ready: one start in five on a phone,
  all in the emulator. Such a request now waits until the folder is free.
- **Internet connections.** Glimmerati looks for them at its start. The first
  attempt to connect to SocketServer has to fail with -1, then the game starts
  `c32exe.exe`. That reads the access points from `Cdbv2.dat`, which `commdb.dll`
  copies from the ROM if it is not there, but it wants to know the database's
  kind, noted there by the first program that opens it with one. On Symbian one
  of the phone's own programs has done so; here `first_settings()` does. It also
  enters a modem, whose driver Call of Duty reads: without one it ended with
  "DBMS-server 3" if no bridge was chosen.
  Games have no connection to the Internet but the one for N-Gage Arena, below.

- **Several players.** Games play over Bluetooth by a library they bring along,
  `GAMECOMMS.DLL`. [PhantomLink](https://github.com/ngagesdk/PhantomLink) has one of
  its own for each version of it, which plays over a bridge and a server. With those in
  `nglinux/link` on the card and a bridge chosen in Linux (Apps, Link), `link.h` knows
  the game's version by its MD5 sum and loads PhantomLink's instead; the game's file
  stays. That library uses Symbian's sockets for one serial connection, which
  `socket.h` makes with Linux's Bluetooth instead of Symbian's. Two emulated phones
  played Tony Hawk's Pro Skater against each other, with PhantomLink's own bridge and
  server [EMU]. Not tried on a phone.

- **N-Gage Arena.** Games with an online mode bring its client along and expect a
  dial-up connection and TCP/IP. With a bridge chosen in Linux, `network.h` stands
  for that part of Symbian: there is one access point, PhantomLink, and "dialing"
  connects to the bridge. A phone with Symbian speaks PPP to the bridge, which turns
  each connection and datagram into a message for PhantomLink's server (its
  docs/ARENA.md). Here the games layer makes these messages itself, so nothing needs
  TCP/IP; `symbian/phantomlink` has PhantomLink's own code for them, unchanged. Only
  sockets of the internet's kind go there, all others stay with Symbian's server.
  The names of Arena's computers all stand for the server; no others are known. In
  Symbian 6.1 `RNif::Progress` says 1000 when the connection is there, but Arena's first
  library (`arenafoundation.dll`: Ashen, Operation Shadow, Spider-Man 2, Tiger Woods) waits
  for 14, `EConnectionOpen` of the agent that dials, and for nothing else. With 1000 Ashen
  went on connecting for ever. That its leaderboards work over GPRS only on Symbian may be
  the same: over PPP the 14 is followed by the interface's own stages at once [HYP]. It
  gets 14 here, asks the resolver for the phone's own name and for that name's address,
  logs in and shows its lists [EMU]. Pathway to
  Glory: Ikusa Islands makes an account, logs in, searches for rooms and creates one
  [EMU]. The version tried, v07115, has the game's own checks compiled in and then stops with
  "Assertion failed": it wants the number of the part in a message's second byte, and
  the server counts messages there. With a server that sends the part's number it goes
  on to the battle's lobby. Tony Hawk's Pro Skater runs out of memory when its own
  N-Gage Arena starts. Not tried: a battle, other games, a phone.
  Six games have an Arena library that does not fit their own texts: the page for
  the access point has a list, element 0x406 in the English files (in some the French,
  too), as later games count, and the library knows a list as 0x405. The German,
  Spanish and Italian files say 0x405. So the page stayed empty in Pathway to Glory, Pocket
  Kingdom, Call of Duty, Glimmerati, Chaos Theory and Xanadu Next. `modules.h` lets
  such a library read 0x405 for it. Pathway to Glory then shows the access point,
  connects and asks for the account [EMU]; the others were not tried.
  What stands for the access points has to cover all that a game asks them:
  Habbo Islands goes through the list of them (`CApSelect`), and the ROM's own list
  got the stand-in for the settings as its database. The game ended with "DBMS" 2,
  only with a bridge chosen, so never in the emulator [DEV].

- **Calls to the bridge.** Most ended with an error of Linux's Bluetooth and not of
  the bridge: see HARDWARE.md, "Bluetooth module". `bt.c` asks again for what the module
  refuses while it changes roles, and resets the module when it takes no calls any
  more, unless there is another connection. In a test on a phone none of 30 calls in a
  row arrived before, and 15 of 15 after that, within 0.2 to 2.4 s [DEV]. Link's own
  connection for Pocket Kingdom's save also tries again for 20 s now, as games do.

- **A turn for all active objects.** Those of one priority have their turns in the order
  in which they were added, so nobody after a `CPeriodic` has one if its callback takes
  longer than its interval. In Puyo Pop's menu for a paused match it takes 43 ms of the
  31 there are: what was chosen there did not happen, and the next key ended the game
  with E32USER-CBase 42. If other finished requests are left twice when a `CPeriodic`
  starts again, that round lasts longer, and they have their turn (`fair()`) [EMU].

- **An exception from another thread.** Requiem of Hell ends its sound's thread with
  `RThread::RaiseException`, whose handler says when it is done. That thread mostly
  waits, and Symbian interrupts a wait for it; here the handler ran only when the
  thread went on by itself, so the game froze when it was left.

- **The Arena app** (`ui/arena.h`) speaks the Jabber of the games' chat with PhantomLink's
  server (its docs/ARENA.md, "Arena app"), over the same tunnel as the saves. The tunnel
  takes one connection, so the app's ends while a game of the N-Gage runs, a save is
  compared or an update is fetched, and comes back after it. It never waits: the user
  interface looks after it whenever it waits for a key, which wakes it once a second. New
  accounts, messages both ways, a locked keypad, a game in between, a wrong password, an
  older server and a bridge that went away work with PhantomLink's own bridge and server
  [EMU]. Not tried: a phone, and what staying online takes from the battery.

- **Pocket Kingdom's save.** Link compares it with the one at PhantomLink's server,
  which PhantomKingdom uses too, and copies the newer one (`ui/sync.h`). The game's `save.dat`
  is encrypted with Blowfish; the key is the IMEI as text and the four bytes of
  `C:\System\Shareddata\101fd3dd.ini`, and its last four bytes are a CRC. A phone's save
  could be read that way, and gave the same bytes when it was encrypted again [DEV]. The server
  gets it without the encryption, as other devices do, in a ZIP with the IMEI that
  belongs to the account; an IMEI that is there already stays. HTTP goes through the bridge
  in the messages for TCP/IP, to port 9843 (PhantomLink's docs/SAVE_SYNC.md).
  What the game gets for the IMEI here is not known, as it has not been tried.
  So a save is written only if the one in its place could be read, and with that key.
  Newer is what changed since the last sync; if both did, the user chooses. With
  PhantomLink's bridge and server, uploads, downloads and the choice work [EMU]. Not tried: the
  game itself with a save from the server, a phone.

A game without a number for its card (above) gets the answers that let it start,
as in <https://mupf.dev/ngage-copy-protection-analysis.html>: `NOKIAFC.DLL`'s
check says yes. With a number the check is the game's own.

In the version with the telephone the window server's place for its variables,
0x80200000, belongs to the kernel. There `/dev/symbian-vars`
(mach-ngage/enos-vars.c) puts six pages at that address, for the program that maps
it only. FIFA 2005 starts there [EMU]. Linux makes a program's page writable
at the first write to it, by a fault, and has no answer to a fault at these addresses.
So the pages are writable from the start. Before, that went unnoticed for as long as
the processor did not check (domain 0 as manager); when it did, the window server
crashed at its next write [EMU].

### Other notes

Celeste, an SDL game, starts and shows the same picture on both. The build tried
here has a pink field where the game should be, on Symbian too, so it was not
played. The SDL example "triangle" shows the same on both: 52 pictures a second on
Symbian and 70 on Linux, in the emulator, whose timing is approximate [DEV].

In the phone's mathematics (`Math::PolyX` and others) a number's sign is kept in
bit 0 of the return address, and `mov pc, lr` returns [ROM]. ARMv4T ignores the
bit; an ARMv7 would go on in Thumb. So for a try in `qemu-arm` choose an old
processor (`-cpu arm926`).

All threads of a program are in one Linux thread, and `kernel.h` switches
between them with Symbian's rule: the ready thread with the highest priority
runs. Linux's own threads would run in another order, which programs notice, and
one cannot stop or end another. While a program computes, one signal (SIGALRM)
comes when a timer is due, or when another thread that is ready may have its turn. A wait ends on a tick of 1/64 s, the one after the time asked for,
and the clock moves by ticks, too, as on Symbian (`waits.cpp`) [DEV]. A thread of low
priority that has been ready for 30 ms gets a turn; [HYP] on Symbian it gets
those while others wait for the screen.

What a call costs, in the emulator, whose timing is approximate [DEV]:

| | Symbian | Linux |
|---|---|---|
| `User::LockedInc` | 0.8 us | 1.9 us |
| `RThread::Id` | 1.2 us | 2.2 us |
| semaphore: signal and wait | 3.9 us | 5.0 us |
| allocate and free 40 bytes | 6.3 us | 12.2 us |
| to another thread and back | 158 us | 19 us |

**Speed.** Tony Hawk's Pro Skater asks for the time and has timers so often that
the first version spent more on that than on the game: from the choice of a
course to the end of the loading it took 60 to 190 s, now 43 s [EMU]. `epoc` reads the
time from the hardware's counter (timer 2) and asks Linux ten times a second only, has
lists of the threads and of the timers that run. In its level Linux itself still takes a quarter of the time, ENOS a
tenth.

The Elder Scrolls Travels showed nothing for its first minute on a phone, and two
things took most of that [DEV]:

- To load a program took 10 s. For each library it needs, `library_in_rom()` went
  through the whole flash; now it looks through the ROM's folder for libraries. For
  the imports of all 55 games on a card the result is the same. This was so at the
  start of every game: Catan's is over 10 s shorter [EMU].
- The game lists its folder of more than a thousand files three times, 8.5 s each.
  With sizes and dates Linux looks up each name, and its FAT driver does so from the
  start of the folder. It now goes on after the last name it found, and
  begins at the start if that fails (`tools/edit.py`). The first list of 1200 files takes
  2.0 s instead of 40.7 [EMU]. After 900 files made, renamed and deleted there at random,
  all were found and the folder was in order.

The kernel is made for its size (`-Os`). All of it for speed gives 4 % more pictures in
High Seize and takes 338 KB more memory; ten files, for the scheduler, timers,
interrupts and work queues, give 2.5 % for some 15 KB [EMU]. What did not help: not to
clear the stack in each function (`INIT_STACK_NONE`), the 295 most used functions side by
side, and nine more files for speed (interval timers, signals, `mach-ngage`).

Since 6.17 Linux has one scheduler for one processor and for many. It works out how busy
each task was lately, looks for tasks to take from other processors, and has a deadline
task beside ENOS's real-time ones. `tools/edit.py` leaves this out again, as it was before.
In 91 scenes of the first 20 games, with the telephone, Linux without ENOS took 19.4 % of
all the time instead of 22.1, less in 84 of them. The games got 1.5 of these points, the
rest is time in which nothing has to be done [EMU]. ENOS takes 11 % as before.

A program that says when a picture is ready (request 0x2002 to `Lcd`) gets it on the
display at once, by an ioctl of `lcd.c`. Before, all pictures went out 33 ms after
the first change, so some of a game's were shown twice and others never. The
status bar that Symbian's framework draws before a game does anything stays
hidden until something is drawn below it.

The display's DMA reads the screen's memory itself, as on Symbian. Before, `lcd.c`
sent a copy, and the framebuffer's code locked the 18 pages again after each picture,
which gave 18 faults for the next one: 9% of the time in all. A program that says when
its pictures are ready now gets the memory at offset 0x100000 of `/dev/fb0`, which is
never locked; when it has said nothing for 0.3 s it gets the other one back. One
signal waits in `epoc` for ever, because this kernel (SLUB_TINY) else takes and frees
a page for each of the 100 a second. Tony Hawk's level has 10 to 13 pictures per
second with this, before 9 to 10, its menu 18 instead of 14 to 15 [EMU].

**What a signal costs.** Some 20,000 cycles: Linux's way through its scheduler and
timers fills the 16 KB instruction cache, which the game then has to load again.
Three scenes lost 8 to 40% of the time in waits and 11 to 16% in Linux [EMU]. So:

- `epoc` had a signal every 10 ms of computing, and now none unless a timer or
  another thread needs it. It is told of a key (SIGIO) instead of looking, takes
  the date from the hardware's counter, and goes on with an interrupted thread by
  itself, without a signal to itself, unless that was in Thumb code.
- The menu, which waits behind the game, is woken only for its own three keys, and a
  key that is held repeats 4 times a second instead of 30: a game does that itself.
  `keypad.c` looks at held keys in a timer, not in a task of its own.
- A wait ends before its tick if no thread has anything to do, but not before the
  time asked for, nor after fewer ticks than on Symbian since the wait before
  (`soon()`). A game that needs 20 ms for a picture and then waits a moment for
  the next tick no longer loses 11 ms.
- After a picture, a program waits 5.6 ms on Symbian, until the display has it.
  That is needed only if it draws on the screen in that time. Every 16th picture
  the screen is locked against writing, which tells when the program does. If that
  is more than 10 ms after the wait, twice in a row, there is none (`no_touch()`).

Pictures per second at 104 MHz, before and after [EMU]:

| Scene | before | after |
|---|---|---|
| Splinter Cell: Chaos Theory, walking in its mission | 9.4 | 11.4 to 11.7 |
| High Seize, the museum in its intro | 14.3 | 20.9 |
| SSX Out of Bounds, choosing a rider | 21.5 | 20.8 to 21.5 |

SSX has a timer of three ticks for each picture there, so it has no more than 21.3
on Symbian either. What did not pay: a faster `memcpy` (the ROM's is at the limit
of the memory, some 110 cycles for 32 bytes), and the most used pages of the ROM
in RAM (1% at best).

**Float.** The phone has no FPU, and EUSER's functions for `float` and `double`
unpack every number to 96 bits. `epoc` links a game to its own for the four basic
operations (`symbian/float.S`). Cycles on the emulator's CPU [EMU]:

| | add | subtract | multiply | divide |
|---|---|---|---|---|
| `float`, ROM | 157 | 166 | 179 | 788 |
| `float`, `epoc` | 38 | 46 | 41 | 159 |
| `double`, ROM | 180 | 169 | 179 | 804 |
| `double`, `epoc` | 56 | 67 | 82 | 470 |

The results are those of the ROM to the last bit: no difference in 218,243 random
cases, nor to a PC in 926,255. NaN, infinity, denormal numbers and results near the
limits still go to the ROM. No game got visibly faster: nearly
all of them import these functions but calculate with integers. All of EUSER's float
code together took 0.1 % of the time on average, at most 1.6 % (SonicN), in 174 profiles
of over 40 games. In MotoGP it went from 1.5 to 1.1 %. The rest is sine, comparisons and
conversions, which stay in the ROM: the last two take less than 1 % in any game.

Before that, Linux was slower than Symbian: Glimmerati's intro had 9 pictures per second
and its demo races about 12, on Symbian 14 to 16 and 12 to 22 [EMU]. It was not
measured again since. FIFA 2005's
clock is right: a half of 2 minutes takes about that long [EMU]. It goes by the time
and not by the pictures: 21 seconds of the match in one with 11 pictures at 104
MHz, 23.4 with 16 pictures at 156, where 22.5 are due.

The menu can run games at 123.5, 130 or 147.33 MHz (`speed.c`). At 130 the bus stays
at 26 MHz (PULSE.md, preset 10). The other two cannot be divided to that. With
dividers of 5 and 6 the bus has 24.7 and 24.56 MHz, never more than usual, and
`timer.c` converts: Linux's clock was right to 0.1 % over 11 s [EMU]. ENOS's own timer
is not converted and runs 5 % slower. 156 MHz gave Tony Hawk's level 19 pictures
per second [EMU] but was not stable in games on a phone [DEV], so it is gone from the
menu. A game that sets the clock itself gets the speeds of Symbian's driver, 156 as well.

At 130 MHz Mile High Pinball restarted a phone after some seconds to minutes: "irq 1",
the event timer's interrupt came without an end [DEV]. The cause is open. `timer.c` looks
twice at a time that is far ahead of the last one, as one wrong value would do this, and
`irq.c` starts the timer anew after 2000 rounds and says so in the log.

Seen on Symbian on the way [DEV]: a mutex is not recursive, a second `Wait` by
its holder waits for ever; `Suspend` counts; the process ends with its main
thread; a chunk's memory is not cleared, and its maximum is rounded up to 1 MB;
`Logon` to a thread that has ended never completes (here it does, at once).

And about files: a relative name may not contain a folder (`a\file.txt` is
refused with -28, `\a\file.txt` is not); writing beyond a file's end writes at
its end; a folder that is not empty cannot be removed (-14), a missing folder is
-12, a missing drive -18; a read-only file cannot be written, replaced or
deleted, but renamed; names of temporary files come back in capitals.

What programs use, counted in the emulator while Symbian ran them [DEV]:

| Program | Different calls | Servers |
|---|---|---|
| `main()` that returns | 11 | Loader |
| an SDL game drawing triangles | 48 | not recorded |
| an SDL game, Celeste | 51 | Loader, FileServer, Windowserver, Fontbitmapserver, MediaServer |

Celeste made about 30 different requests to these servers in its first half
minute. It takes the address of the screen from the kernel (call 0x7C) and
tells the device `Lcd` when a picture is ready. These are home-made games; the
commercial ones were not measured.

The steps from here [HYP], each of use by itself:

1. **Threads, semaphores, mutexes, chunks, timers** and handles for them: done,
   see above. Not there: chunks that grow at both ends, and memory of its own for
   each process.
2. **Files**, with the memory card as E: (done, see above).
3. **Screen and keys**, for programs that draw on the whole screen themselves
   (done, see above).
4. **Sound**: MediaServer, or the audio stream's library, replaced.
5. **Programs with Symbian's user interface**, which commercial games are too:
   the phone's own servers for it run (see above). More games have to be tried,
   and the version with the telephone needs a place for the window server.

Other firmwares: only the way the ROM lies in the flash chips is taken to be V4.03's,
or a QD's V4.60's.
What is in it is found by content: the ROM's header has at
0x94 where its folders are, and with them `euser.dll`; the calls are the only place with
200 SWI instructions or more in a row; the page for address 0 is the one that begins
with seven times `ldr pc, [pc, #40]`. If the calls have other numbers than in V4.03, or
there are not 229, the log says so. [EMU] Tried with V4.03's flash, changed so that ENOS
is not known and the folders and the page for address 0 are elsewhere: four games
started, without sound. **No other version was tried**, as there was none at hand.

Open points: calls, messages and sound still need V4.03, for ENOS's addresses. A Linux with the telephone has the flash's addresses in the
kernel's part of the address space (`VMSPLIT_1G`), so there the kernel has to
let programs read it and answer the calls. Memory: Symbian's libraries stay in
the flash, so a program needs its own only.

### Updates that have only what is different

Every build has another `image.bin`: the kernel in it is packed, and after the first
byte that differs hardly one is the same. Unpacked, two builds are much the same but
for addresses that moved. So a patch is for the unpacked data, as steps in the way of
bsdiff: so much of the old system, with these changes, then these new bytes. Between
neighbouring builds that was 4 to 40 KB, over half a day of changes 160 to 170 KB,
instead of 1.7 MB. Patches of pieces that are the same (as rsync and zsync do it) would have needed
95 to 257 KB for some neighbours and all of the system for others.

ngboot and the kernel want the packed system, and an update is only right if its
checksum is that of the build. So the phone has to pack as the build did, to the last
byte. gzip cannot promise that, and `ui/pack.h` does: the build gives it to the kernel
as `KGZIP`, and the phone uses the same source. It looks at fewer
places than gzip -9, as that took the phone two minutes, and the kernel is 1.3 % larger
(1684310 bytes to zlib's 1662356). [EMU] An update takes the phone 42 s now: 14 to unpack
the old system, 28 to pack the new one. [DEV] A NEM-4 was updated by `update.py` with a
patch in 50 s, all but the restart, and runs the system that it made. Whoever changes what it writes makes the next update a whole
one, once.

CI makes the patches, from the systems of the last ten builds (`tools/patches.py`), and
tries each. They are in `nglinux-patches.zip`, called after the checksums of both
systems. `update.py` asks the phone for the checksum of its system and sends the patch
for it; a phone that updates itself finds it in the server's `patches.txt`. `/bin/patch`
unpacks the old system into a file on the card, makes the new one and compares its
checksum before it takes the old one's place. If anything is wrong, or there is no
patch, all of the system comes as before.

Both models' systems are in `nglinux.zip`. A phone gets only its own.

## Which kernel

Use a long-term release, 6.18 or 7.3. Linux is dropping old 32-bit ARM
platforms: they were marked in 7.3, the removal of board files follows in 7.4
and 7.5, and processors that no platform uses any more go a release later
([patch series of July 2026](https://lwn.net/Articles/1080964/),
[of September 2026](https://lwn.net/Articles/1093211/)). OMAP1, the platform
that uses the ARM925 code, is exempt from the board file removal. Neither
series says anything about ARMv4T itself. That `proc-arm925.S` is the same in
6.18 and 7.3 as in v6.19-rc8 has not been checked.

An out-of-tree port on a long-term release is the realistic aim, not mainline.

## Emulator and N-Gage QD

The emulator needed no change to run Linux; what the phone taught is in it now.

The QD should work the same way [HYP]: same ASIC family, core and memory size,
and the card way in needs no flashing. **Nothing of this has run on a QD.** The
same kernel goes into `qd.bin` with a device tree of its own, `ngage-rh29.dts`.
What it does differently (HARDWARE.md, "N-Gage QD (RH-29)"):

- **Display.** Another panel, with MIPI's commands. Its pixel format 3 takes
  pixels of 12 bits, packed as the NEM-4's, so all programs draw as before, with
  4096 colours of the 65536. [HYP] The pin functions are the NEM-4's.
- **Keys.** One matrix with the rocker in it, and no GPIO 19.
- **Clocks.** Bus and timers run at 34.67 MHz; at 123, 130 and 147 MHz the bus has
  a quarter, a fifth and a fifth of the processor's clock.
- **Memory card.** The pin of its supply is not known, so it stays as it was.
- **Light.** Only UEM register 0x2F, which goes to 0 at the end, as a QD's own firmware
  does it; not tried on a phone.
- **DMA.** The steps that the drivers use mean the same on both controllers.

ngboot takes `qd.bin` on any machine but the NEM-4, whose UID it knows, and its
driver then asks for the ASIC revision that a QD has. What is missing:

- Calls and messages: ENOS's addresses are those of V4.03 for the NEM-4. Sound
  and charging do without it, see below.
- Symbian's games have run only on an emulated QD whose flash held the NEM-4's
  V4.03, laid out over two chips as on a QD (`ROM` to 0x50EFFFFF in the first, the
  rest in the second), as there was no firmware of a QD at hand. There [EMU] FIFA
  2005 played a match and eight others started, without sound.
  Before, `epoc.c` took the flash for three chips, and a game ended with signal 11
  at its first library. The game's clock ran a third too fast, too: it now measures
  how fast the counter goes.
- Repair, which has not been tried there.

`ngage-emu run --linux qd.bin` starts it on an emulated QD: the name in the
device tree decides.
There [run] it looks and answers keys as on the emulated NEM-4, and reads and
writes the memory card.

### Sound on the QD

[EMU, with V4.60's own start] Symbian has started the cellular DSP before ngboot takes
over, and it goes on. `mach-ngage/dsp-sound.c` talks to it as ENOS does, over the two rings
in the shared memory at 0x0C100000; the DSP wakes by the write to the index
(HARDWARE.md). The messages are those of a ring tone: resource 0xE8 for the stream,
0xF3 for the way out. Its answer 0x24 says that it plays; then GENIO 8 and the UEM's
registers 0x37 and 0x2A switch the amplifier on, and all goes off at the end. What the
two phones have in common, `/dev/sound` and its samples, is in `sound.c`. A tone was heard
as on the emulated NEM-4. Not tried on a phone.

### Charging on the QD

The switch between charger and battery is in the UEM (0x2D = 0x1C closes it, 0x1F opens
it, with 0x2E = 1 or 0), and nothing known opens it when the battery is full. In the
emulator the switch was still closed when Linux took over with a charger connected, and some
800 mA went on without an end [EMU]; earlier versions did that. Now `uem.c` opens it first
thing, at a restart and when the phone goes off, and `mach-ngage/charge.c` charges:

- Each second it opens the switch, measures the battery without the charger's current, and
  closes it again if the battery is below 4050 mV. Nokia's limit is 4100 to 4195 mV; the
  default factors used here can read 90 mV too little.
- After 60 s in a row without need the battery is full, and is charged again below 3950 mV.
- The charger has to have 5250 to 9550 mV and give 170 to 930 mA, ENOS's own limits [IMG].
  After three tries it is refused until it is taken out.
- The battery has to have 2900 mV and some 0 to 45 degrees Celsius.
- After six hours it stops. If the work is more than 5 s late, a timer opens the switch.

[EMU] A battery at half went on charging and stopped when the charger went; one near the end was
held at 4050 to 4060 mV; chargers of 4.5 V and of 1500 mA were refused; a warm battery
waited until it was cool. Not tried on a phone. ENOS does all this on a NEM-4.

## Suggested order

1. Done: ngboot's test system on a NEM-4, for the watchdogs and the takeover.
2. Done: the Linux image that runs in the emulator, from the same card.
3. ENOS beside Linux in the emulator: it runs; next the messages, up to a
   registered SIM card. This decides whether it gets a phone.
4. Sound, battery, sleep.
5. Calls and messages in the user interface.
6. The QD: starts on a real one [DEV], to be tried further.
7. Linux from flash: the loader first in the emulator, then on a phone that
   Michael names for it.

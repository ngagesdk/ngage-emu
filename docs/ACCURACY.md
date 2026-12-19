# Accuracy ledger

Every behaviour that is not yet exact, or that rests on an assumption, is
listed here. An item leaves the list only when it is implemented from a
primary source or measured on a real N-Gage.

## Live hardware findings (ngpeek)

Read-only dumps and timing-channel reads made with `device/ngpeek` on the
paired N-Gage (NEM-4). The 32-bit dumps and 16-bit ranges below are direct
observations; the timing channel can leave an uncertain nibble.

| Address | Observed value(s) | Meaning |
| --- | --- | --- |
| virtual 0x58000000 | exception vectors `E59FF028` through `E59F802C` | CP15 V is clear; vectors are at virtual zero |
| virtual 0x58120014 / 0x58120018 | `2A118480` / `2A118480` | clock control pair, exact dump and timing read |
| virtual 0x58120020 / 0x58120024 | `3E103FF4` / `00000001` | clock status and trailing status word |
| virtual 0x58148000 | low 16 bits `2492` | DPLL 0 control; repeated reads at +0 and +0C |
| virtual 0x58149000 | low 16 bits `2213` | MCU DPLL control, locked and x4 = 104 MHz |
| virtual 0x5814A000 | low 16 bits `2C02` | accessory DPLL control |
| virtual 0x5814B000 | `0082` at offset 0 | chip revision (16-bit register) |
| virtual 0x581500B8 / 0x581500BA, 0x58150100-0x58150108 | `1002`, `0800`, `0220`, `0001`, `0002`, `2011`, `0400` | live pending-bit snapshot for second-level groups 0-6; values identify asserted bits, not their sources |
| virtual 0x58115000-0x5811501C | low 16 bits `0006` | 32-bit-dump pattern at this window; not a 16-bit interpretation |
| virtual 0x58120A00-0x58120AA0 | timers 0-5 | exact 32-byte blocks; timer0 mode 2, counter `0x00062A0F`, reload `0x000632EA`; timer5 mode 1; in-run timer5 samples `0xFFFE5226` → `0xFFFBC477` → `0xFFF926D8` over coarse-log spans of 5.109375 s and 5.218750 s give apparent rates 32,752 and 32,848 Hz, consistent with nominal 32768 Hz [DEV]. Five paired intervals used timer5's nominal 32768 Hz rate: timer5 deltas `166980, 170904, 6251, 10073, 7850`; corresponding timer0 decrements modulo reload 406250 were `54615, 323819, 84409, 274431, 134513`. These differ from 26 MHz predictions by `+660, +89, -490, +689, -374` timer0 cycles, all within one timer5 tick (~793 timer0 cycles), strongly supporting a 26 MHz timer0 mode-2 input and 64 Hz period at nominal rates [DEV]. Earlier coarse wall-clock comparisons were inconclusive and are superseded by this correlated measurement.
| CP15 D-TLB lockdown | `01E00000` | live timing read; earlier `01D00000` was the timing uncertainty |
| CP15 I-TLB lockdown | `03C00000` | confirmed by the live timing read |

### Timer 1 activation probe

A read-only baseline with three timer-block dumps showed timer 1 mode 0 and
prescaler 0. To test its active state without writing hardware registers,
`ngpeek` gained a `hold MILLISECONDS` directive that schedules an ordinary
kernel `RTimer::After` request. With a 5-second request pending, five snapshots
completed within 0.71 s; timer 1 remained in mode 0, and its counter values
were `0x0017C658`, `0x0017C651`, `0x0017C794`, `0x0017C65C`, `0x0017C67D`
[DEV]. The non-monotonic values do not yield a timer rate.

A second read-only probe scheduled a 5-second absolute `RTimer::At` request
with `holdat`. Five timer-1 snapshots completed from 0.109375 s to 1.140625 s
after the run began. All showed mode 0, served 0, and prescaler 0; the counter
values were `0x0017C663`, `0x0017C642`, `0x0017C7A0`, `0x0017C661`, and
`0x0017C66B` [DEV]. These non-monotonic values also do not yield a timer rate.

A `holdlock 1` probe selected `EOneOClock`; its request was pending after
scheduling. By the end of the roughly 0.55-second capture, timer-1 mode
(`0x58120A24`), served (`0x58120A28`), and prescaler (`0x58120A2C`) were all 0;
the counter at `0x58120A30` was `0x0017C73C`, and the four words at
`0x80006628`..`0x80006634` were all 0. A valid walk of queue object
`0x80404804` captured 10 nodes (status 0). Before the tool's explicit cancel,
the request status was `KErrCancel` (-2) [DEV]; no queue node was attributed to
this request.

A follow-up read-only probe sampled four words beginning at `0x80006628`, the
ROM callback list head and adjacent queue state. Five baseline samples and five
samples during each 5-second `RTimer::After` and `RTimer::At` request were all
zero. Both requests reported `KRequestPending` (`-2147483647`) after scheduling
and after their roughly 1.8-second sample sequences [DEV]. ROM insertion code
at `0x5032EA0C` uses `0x80006628` as the list head [ROM]. The sampled callback
list therefore remained empty during the snapshots; brief changes between
samples cannot be excluded. These requests did not expose timer-1 mode 1; the
public consumer of this callback list and its live hardware rate remain unknown
[HYP].

Static tracing of the RTimer SWI handlers identifies separate queue-head globals:
`RTimer::Inactivity` uses `0x80006C1C`, `RTimer::At` uses `0x80006C20`, and
`RTimer::After` uses `0x80006C24` [ROM]. `RTimer::Lock` also routes through
`0x50343C74` to `0x50343020`, which schedules on `0x80006C24` [ROM]. The
`TTimerLockSpec` lookup at `0x50346CF0` maps the 12 enum values to offsets
5, 11, 16, 21, 27, 32, 37, 43, 48, 53, 59, and 64 in the 64-Hz tick domain
[ROM]; these are not wall-clock hours. The live Inactivity head pointer
resolved to `0x80404824`; its baseline queue held two nodes. A pending
86,400-second request added node `0x80456274` with delta `0x00546000`
(86,400 x 64 ticks), directly corroborating the 64 Hz queue base [DEV]. The
request remained `KRequestPending`; timer 1 remained mode
0 with served and prescaler 0, and the separate `0x80006628` callback-list words
remained zero [DEV].

The `At` head object at `0x8040464C` was self-linked at baseline and linked to
one node (`0x80456258`) during pending 5-second and 30-second requests; its node
delta was respectively 5 and 30 [DEV]. The sampled global head pointer did not
change; fractional-second behavior remains untested. The `After` head object at
`0x80404804` was already populated at baseline. Bounded queue walks found the
pending request node at `0x80456238` for both 5-second and 30-second `After`
requests [DEV]. Summing relative deltas from the head through that node gave
311 and 1911 ticks; another 5-second capture gave 307 ticks [DEV]. ROM converts
positive `After` intervals using a fixed-point division by 15,625 microseconds
at `0x50323EF0`, then adds one tick at `0x50342F84` [ROM], yielding 321 and 1921
ticks for 5 and 30 seconds. Captured remaining deltas were 10 or 14 ticks
below those scheduled totals, consistent with elapsed time before the snapshot
[DEV/HYP]. The 25-second span is exactly 1600 ticks, corroborating 64 ticks/s
[DEV/ROM]. This confirms middle insertion despite unchanged head endpoints. The
shared EUser import resolves to `TDeltaQueBase::DoAddDelta` (ordinal 337,
implementation `0x503BBBC0`), whose ROM code inserts into a delta-ordered queue
[ROM]. ROM tracing of synchronous `User::After` (SWI `0xC000005E`, handler
`0x503376F0`) follows `0x5034217C` to `0x50343BC0`, then the `0x80006C24`
queue through `0x50342FB8` [ROM]. It uses the same queue as `RTimer::After`.
Live `ngpeek` worker-thread probes held `User::After` pending for 5 and 30 s.
Queue snapshots about 0.5 s after launch contained nodes `0x80452FA0` and
`0x80456520`; cumulative relative-delta totals through them were 278 and 1,874
ticks, consistent with the requested intervals in the same 64-Hz domain after
elapsed time [DEV/HYP]. A no-worker snapshot had 9 nodes; the pending captures
had 10 and 11, while unrelated node deltas also changed, so counts alone are
not diagnostic. In both pending snapshots timer-1 mode, served, and prescaler
were 0; the counter was `0x0017C70E` and `0x0017C716`, and all four words at
`0x80006628` were 0 [DEV]. This confirms `User::After` did not activate timer 1
at the sampled instants; brief transitions between samples remain unexcluded.
The callback list is distinct from all three RTimer queues.

[ROM] Disassembly shows the selector-`0x20` timer routine at `0x50322A64`
sets mode 1, loads `0x7FFFFFFF`, and clears served; `0x50322AA0` selects mode
0. The scheduler at `0x50322B2C` adds requested ticks to the current counter,
clamps the deadline to 256..`0x7FFFFFFF`, and programs it through
`0x50322B10`. The millisecond converter at `0x50322B74` multiplies by 26,000.
The direct call at `0x5032EBE0` branches to the wrapper at `0x50322BBC`.
Nearby code inserts requests into a delta-ordered list at `0x5032EA0C`; the
handler at `0x5032EC0C` removes due entries, invokes their callback, and
reprograms or disables timer 1 for the next deadline. This callback list is
separate from the three RTimer queues above. A concrete kernel client at
`0x5032E684` builds a timed event on its stack, initializes it at `0x50331D08`,
and submits it through `0x50331D34` to the timer-list scheduler at
`0x5032EB1C`. Its callback at `0x5032E674` sets the stack completion flag while
the caller spins until it changes [ROM]. The public API or kernel entry point
that reaches this path, and the live timer-1 rate, remain unknown [HYP].

The direct dumps confirm that full-page register reads can cross unsafe or
unmapped areas and may restart the phone. Narrow, known-mapped ranges are
therefore the preferred ngpeek path for undocumented registers. During memory-
controller mapping work, virtual `0x80074000` returned repeated `0x55555555`,
but this is not confirmed as the active TTB alias; reading virtual
`0x0A074000` restarted the phone before any data was returned. Neither probe
establishes a usable memory-controller alias, so no controller register has
yet been experimentally read. Values from failed or restarted probes are not
recorded as hardware measurements.

## CPU (ARM920T)

| Item | Current behaviour | Source / plan |
| --- | --- | --- |
| Instruction timing | ARM9TDMI TRM issue cycles, load-use interlocks per register | values tagged [CAL] in `timing.h` need measuring |
| Multiply timing | base + Booth steps of Rs | [CAL] |
| LDM/STM timing | max(n, 2) cycles, +4 when PC is loaded | [CAL] |
| STR/STM of PC | stores PC + 12 | believed correct for ARM9TDMI, to verify |
| STM with the base in the list (writeback) | stores the base as it was, wherever it is in the list (ARM9TDMI: written back after the transfer; an ARM7TDMI stores the new base unless it is first); LDM: a loaded base overrides the writeback | [GAME] Glimmerati's span renderer saves and restores sp with STMDB/LDMIA sp!, {r4-r12, sp, lr} and works on the phone only so |
| MULS / MULLS C flag | left unchanged (ARMv4: UNPREDICTABLE) | verify on hardware |
| MSR writing T | ignored and logged (UNPREDICTABLE) | verify |
| Unaligned LDRH | aligned read, logged | verify |
| Registers at reset | zero (UNPREDICTABLE on hardware) | deterministic by choice |
| CP14 debug channel | reads 0 (no debugger) | correct without JTAG |
| CPU ID | 0x54029152 (TI ARM915T r2), cache type 0x05109149 [DEV] | live `ngpeek` confirms both values; the ARM915T matches TI's ARM925T (ARM9TDMI core, 16 KB I / 8 KB D caches, 2-way) [EXT]: cache maintenance operations are still to model from the ARM925T reference |

## Memory system

| Item | Current behaviour | Plan |
| --- | --- | --- |
| I-cache / D-cache | cacheable accesses cost no memory cycles ("always hit"); maintenance ops are no-ops | full 64-way model with round-robin/random replacement, lockdown and cache-visible effects (stale data, self-modifying code) |
| Write buffer | bufferable writes cost nothing at issue | 16-entry buffer draining at bus speed |
| FCSE | applied whether or not the MMU is on | verify |
| Page table walk cost | two bus reads, uncached | correct in principle; costs depend on SDRAM timing |
| TLB replacement | round-robin from the lockdown base | ARM920T TRM |

## Machine

| Item | Current behaviour | Plan |
| --- | --- | --- |
| Physical map | [ROM] from the firmware files and the bootstrap's region table for the three-chip layout: flash chips at 0x00000000, 0x02000000, 0x04000000; SDRAM 16 MB at 0x0A000000; memory controller 0x08000000; peripheral window 0x0C000000 (2 MB, kernel virtual 0x58000000) | 0x06000000 (probed, no chip) and 0x0D000000 not identified yet |
| Flash | all three chips filled from the Nokia firmware files, AMD command interface (reset, autoselect, word program, chip and 64 KB sector erase [HYP sector size]) and the Intel lock/status commands the Symbian driver uses. A sector erase takes the data sheet's typical 0.4 s [DS]; while it runs, its bank (2 MB [DS]) reads the status bits medint.pdd polls (DQ7 0, DQ6 and DQ2 toggling, DQ3 1), and erase suspend (0xB0) and resume (0x30) work. The phone's writes are kept between runs: blocks that differ from the installed firmware go to FLASH-CHANGES.BIN (`--fresh` ignores and keeps nothing; installing firmware deletes it). Burst mode not yet Erase Suspend (B0) and Erase Resume (30) are ignored when no erase is running or suspended [DS]; the Symbian driver suspends an erase that has just finished (0x50384D58) [ROM]. | measure erase and program times; the real sector map (the C: driver uses 16 KB blocks in the top 64 KB of chip 1); [HYP] the 50 µs erase-start window (DQ3 0) |
| Flash chip identification | [ROM] the bootstrap accepts 257E/2502/2500 or 267E/2602/2600 with word 03 bit 0 clear for the NEM-4 layout; the emulator answers 257E/2502/2500, 0010 [HYP] | read the chip IDs on a real NEM-4 |
| On-chip RAM | [HYP] 64 KB at 0x0C000000; the bootstrap runs its memory-retuning code from 0x0C004748 | confirm the size on the device |
| Flash / SDRAM / on-chip RAM wait states | 4/2, 4/1, 1/1 cycles, placeholders | from the memory-controller registers the bootstrap writes |
| Memory controller | [ROM] registers +00 +04 +08 +10..+1C stored; their effect on wait states not modelled. The kernel also reads +40 (a reset-cause value: ekern export 0x50321CE8 keeps bits 1 and 7-9, EStart asks for it), reads and clears +44, and writes four 6-bit fields to +50. [HYP] All read 0 (no reset cause, as after a plain power-on) | first establish the controller's mapped virtual address, then safely read +00..+1C, +40, +44 and +50; current guessed TTB aliases are unverified |
| Interrupt controller | [ROM] 3 banks of 32 sources at 0x0C120100 (IRQ) and 0x0C1201C0 (FIQ): +08 enable (write 1s), +0C disable, +10 pending, +14 lowest pending + 1; drives the CPU's IRQ/FIQ lines. Reading +14 acknowledges a timer source; a source held by an interrupt group stays until the group's handler clears it [HYP], because ENOS's idle loop polls +14 with interrupts masked [ROM] | source numbering, acknowledge, priorities |
| Interrupt groups | [ROM] 7 groups of 16 lines (pending, disable, enable registers at 0x0C1500xx/0x0C1501xx). Groups 0 and 1 hold FIQ source 26, groups 2 to 6 hold source 25 [HYP: from the kernel bindings ENOS makes]. Live ngpeek pending snapshot for groups 0-6: 1002, 0800, 0220, 0001, 0002, 2011, 0400 [DEV]. Group 2 bits 12, 13 and 14 (ids 0x403, 0x402, 0x401) are ENOS's software interrupts for deferred calls [ROM: ENOS enables the bit to request one, its handler disables it again] and read as always pending [HYP]. Bit 12 carries the Symbian helper driver's requests to ENOS (EStart's start-up query) | correlate pending-bit changes with individual sources and confirm group-to-INTC wiring and acknowledgement |
| Interrupt numbering | [ROM] bank 0 sources follow the kernel's interrupt name list (ekern 0x5032366C): Timer0-5 = 0-5, DMA0-7 = 6-13, FlashCopyRdy 14, LCDBuffer 15, Ir4M 16-20, MMCDataIdle 21, MMCDataRdy 22, MMCCmdIdle 23, MMCCmdRdy 24, CTSI_IRQ 25, CTSI_FIQ 26, APIIOAbort 27, APIMissAlign 28, GPIO0Low 29 onwards. Kernel interrupt ids are 93 + source for IRQs (dispatch 0x5032287C) | none needed |
| MMC controller and card | [ROM] registers from epbus.dll (see mmc.h): command +1C, argument +20, control +04, data length +08, status +18, data port +24, responses read from +20 most significant word first. Control bits 2-5: 0-4 the response format (none, R1, R3, R2, R1b), 5/8 a transfer with a command towards / from the card (R1), 6/9 the next block of a multiple-block transfer (no command, no response: the driver expects none, 0x503F4F78), 7/10 the stop command. Interrupts: the driver posts CmdIdle, DataIdle, CmdRdy and its DMA channel as events 2, 4, 8, 0x10 and reads an R2 one word per CmdRdy, failing if CmdIdle comes without it; so an R2 is readable 1000 cycles before the bus is idle [HYP: real FIFO timing]. A command takes 2000 cycles [HYP]. The card: identification (0, 1, 2, 3, 7, 9, 10, 13, 15, 16), CMD17/18 reads and CMD24/25 writes at byte addresses, CMD12; a CSD built from the size (v1.2, 512-byte blocks) and OCR 80FF8000h, or a real card's own CSD (its size, at most the blocks there are, and write protection) and OCR from an AaruFormat image, the CID from the CID setting or the image; write protection (CSD TMP/PERM_WRITE_PROTECT) for ECP games and as a real card's CSD has it; out-of-range and write-protect errors in the R1; 20000 cycles of programming after a written block [HYP]. Data reaches memory through DMA channel 0 (port 0x10120624, step 0): [HYP] the port gives the bytes four at a time, the first in the low byte, and the card paces the channel (it copies once the card has data or takes it). The card is a FAT16 image made by the host from a folder or zip file (README); with it the phone reads the MBR, the boot sector, the root directory and folders, and the FAT with multiple-block reads [run with the phone, a self-made card] | real data timing (the card clock in +0C-+14), CRC errors, SD cards, cards over 2 GB |
| LCD interface | [ROM] 0x0C121200: +00 configuration (0x0920xxxx command, 0x0924nnnn nnnn+1 parameter bytes, 0x8924nnnn picture data, 0x0784xxxx/0x0780xxxx read-back), +04 control (bit 2 idle), +08 data. Read-back of +08 returns 0xFF [HYP], which gives lcd.ldd its own defaults (setting 72, status bits). The commands look like an Epson controller's (0x15/0x75 column/page address, 0x5C write memory, 0x94 sleep out, 0xAF display on). [EXT] picture words carry two 4:4:4 pixels in their low 12 bits, low half first; [ROM] 0x15 (columns) and 0x75 (pages) each take one parameter word: end in bits 20-31, start in bits 0-11 (full screen: 0x0B100002 and 0x0D000000, one row: pages 0x00100000 with 88 words). Pixels fill the window row by row from its top left after 0x5C. [HYP] pages run start to end - 1, columns start to end, and panel column 2 is screen x 0 | check the window ends and the column offset on a phone (picture data is 12-bit: 0xD680 bytes for 176x208) |
| DMA controller | [ROM] seven channels of 16 registers at 0x0C120300 + 0x40·n (the kernel refuses channel 7 and up), 4 bits per channel at 0x0C120060 (set +64, clear +68). Programmed by lcd.ldd for the picture: +14 source, +20 destination (0x10xxxxxx = the peripheral at 0x0Cxxxxxx [EXT]), +18/+24 steps, +2C count, +08 = 2 starts. [EXT] +2C is 32-bit words minus one towards the LCD, bytes minus one for the card port (epbus.dll reads a block with +14 = 0x10120624, +18 = 0, +24 = 4, +2C = 511) [ROM]; [HYP] the copy happens at the end, 150 ns per word later, then +08 reads 0 and bank 0 source 6 + n (the kernel's DMAn) is raised; a channel on the card port waits, at no cost, until the card has data for it or takes data | the other registers (+04, +10, +1C, +28), byte and halfword transfers, real transfer timing |
| C: drive | [ROM] medint.pdd and ELocal.fsy keep C: (LFFS) in flash chip 1 from 0x400000 (0x02400000). When it will not mount, EStart (0x503EEB40) asks ENOS for the "AUX start-up reason" and formats C: only for 105; otherwise it puts a RAM drive on C:, and Starter then stops because C: is not flash. ENOS keeps that reason in its permanent memory (item 0xD4/3), which is blank in the firmware files, so it uses 100. [HYP] stand-in: while the C: area is erased, that default reads 105 (machine.c), so the phone formats C: itself on its first boot; the result is kept (see Flash) | dump C: and the permanent memory (chip 0 0x770000-0x7FFFFF, blank in FLASH.BIN; the phone writes 0x7F0000) from a phone and compare |
| FBUS events | [ROM] 0x0C150514: euart1.pdd waits for bit 2 after emptying the transmit FIFO, with interrupts off. [HYP] bit 2 = transmission finished, always 1; written 1s clear | the rest of the port, when a serial cable is modelled |
| Software reset | [ROM] ENOS's reset routine (0x514C1138) and the Symbian kernel's restart (0x50324240) store a reason byte at 0x0C00428E (the kernel: 26), write 4 (ENOS: 8 for its reason 12) to 0x0C150000 and loop. [HYP] that write resets the phone; the emulator stops there and prints the reason | model the reset itself (and power-off) |
| Bluetooth (LPRF) chip | [ROM] serial bus device 5 (registers 0xA0-0xBF, cbus.dll logical 0x25-0x2C) and interrupt group 3 bit 4, as btldd.ldd drives them: reset release, wake, header register 8, data register 0, message length register 1, status register 6 (see asic.c). [HYP] stand-in, no chip model: it finishes the reset, answers every HCI command with Command Complete (fixed version, features, buffer sizes and address) and Nokia's test command 0xFC03 with a passed result, so SelfTestServer's Bluetooth test returns and ENOS's LCD self-test passes. Status clearing and timings are guesses | run the chip's own firmware (NEM-4 folder) for real Bluetooth |
| SIM interface | [ROM] the UART at 0x0C150800 as ENOS's driver uses it: status +00 (write 1 to clear: 0x04 send more, 0x08 sent, 0x10 receive count reached; [HYP] 0x04 when the last byte written starts out on the line, 0x08 when it has gone out, a character before the card can answer: the driver turns the line round on 0x08, and with a receive count of 1 (a one-byte UPDATE BINARY) an answer arriving first puts it out of step with the card), receive count +08 (minus one; once reached, [HYP] the receiver counts on in blocks of 16 until +08 is written again, as the driver reads 16 bytes per event in long responses), data +0C; one character every 12 ETU of 372 clocks at 3.25 MHz [SPEC]. Card power and pins through UEM register 8: [HYP] top bits 01 = pins (bit 1 clock, bit 0 reset); 10 starts the UEM's SIM timeout timer, which is not modelled. +06, +0E and +10 read 0 [HYP] | the error bits (0x23), the +0E counter, parity and convention changes; the UEM timer |
| SIM card | A made-up test card (simcard.c): test-network IMSI 001 01, PIN off, 1.8 V and 3 V technology, the GSM 11.11 files ENOS reads at start-up. Its service provider name (EF SPN, service 17 in EF SST) is "EmuTel", which the home screen shows once registered. RUN GSM ALGORITHM answers with fake values, so no real network would accept it | more files if the phone asks for them |
| DSP | Not emulated. A stand-in plays the DSP's side of the MDI mailboxes: it registers as PhoNet device 0x7C once ENOS has set up the mailboxes, takes and logs ENOS's messages, and answers ENOS's link check (resource 0xDA: without an answer ENOS resets the phone, reason 9) with the frame turned around and message id + 1 [HYP]. [ROM] ENOS's mailbox task (0x514C47A4) sends at most 5 messages until interrupt 0x406 (group 2 bit 9) reports that the DSP has read them (handler 0x515BF21C); the stand-in raises it after taking messages [HYP: timing]. Key tones: ENOS sends resource 0xF3, message 0x29 with the key's DTMF pair (in quarter hertz; one frequency for other beeps) on the press and again on the release [IMG]; the stand-in plays the two sine waves itself (tone.c, 48 kHz, timed by the CPU's cycles) until the release, at the message's amplitude [HYP: flag bit 0 starts and stops it, 5FFFh is the amplitude; the frames' other fields are not understood]. DevSound's samples (ring tones, MIDI): Symbian's SoundDevice.mda sends resource 0xE8 through isimsg.dll; 0x20 opens a stream with the sample buffer's physical address, 0x23 starts it with the samples per request, the DSP asks with 0x26 and the phone answers 0x27 once it has written them, 16-bit little-endian [run with the phone]. MiniBAE.dll mixes at 16000 Hz (rate setting 3, 0x50B22E00) [ROM]; the stand-in answers 0x20/0x23 with id + 1, status 0, plays the stream at 16000 Hz (tone.c) and asks for more when one request's worth is left [HYP: the reply format, 0x26's payload, pacing]. Volume: ENOS's Audio_control.c sends resource 0xF3 sub-block 1 with bytes 12-13 following the profile's ringing volume (level 3: 02 04, 4: 03 06, 5: 04 08, 7: 06 0A) [run with the phone]; the stand-in takes byte 12 as the level less one and plays the stream 3 dB lower for each level below 10, silent when byte 13 is 0 [HYP: the DSP's real gain curve; the audio path, resource 0x0B, is not applied]. GSM cell (cell.c): the stand-in answers ENOS's layer-1 commands (resource 0xF0) as a DSP near one cell would: F0/0x56 (synchronise) with F0/0x86 0x80 once and a sub-type 0x40 frame message carrying SCH information at the next SCH frame; F0/0x02 (serving-cell set-up) with F0/0x89 echoing the set-up's toggle (payload byte 12 bit 6); F0/0x0C (access burst) with F0/0x84 at the next frame, carrying a random access value the stand-in draws under F0/0x1F's cause bits and the burst's frame number; once camped, SI1-SI4 by TC (sub-type 0x50) and empty paging blocks (0x60) on a TDMA frame clock of 3/650 s from the DSP's release. It answers the access with an immediate assignment to an SDCCH/8, then sends its downlink LAPDm frames as sub-type 0x80 blocks and asks for uplink frames with F0/0x86 0x80, which ENOS sends as F0/0x1B; the network's side of LAPDm and of the location update (UA, location updating accept, channel release, UA to the DISC) is played in cell.c [run with the phone, with ENOS's code; HYP: the meaning of the unread bytes, DSP timing; there is no SACCH]. While camped it reports the received level with F0/0xA0 once per 51-multiframe: bytes 2-3 the level in dBm, -60 (full bars) [run with the phone, with ENOS's code; HYP: the measuring period, bytes 0, 1, 4-7]. A test network (MCC 001, MNC 01) on ARFCN 0; ENOS camps, registers (it writes the new location area to the SIM's EF LOCI) and camps again | **To do:** emulate the DSP core and run its real code (loaded by ENOS from flash 0xA000); needed for the call audio and anything else the DSP does |
| Audio DSP (ADSP) | Emulated, with `run --adsp-firmware` next to the main processor and with `ngage-emu adsp` on its own: the TI TMS320DA250 (a C5509 in all the firmware uses) boots its flash (the 4.03 image is E403A400H450.USB in the Phoenix data package; `install` keeps it as ADSP.USB) into a C55x core (c55x.c, from TI SPRU371F and SPRU374G) with the C5509's peripherals (c5509.c, from SPRS205K and the peripheral guides SPRU317K, SPRU587E, SPRU592E, SPRU595C, SPRU146D). With the phone the real firmware starts, sets up the codec over I2C, sends its start-up messages over McBSP1 to the ADSPComm serial port at 0x0C150500 and answers adspserver.exe's requests (see HARDWARE.md). Modelled: the core's software and hardware interrupts (TI's context save and priorities; taken between instructions, all repeats interruptible), every C5509 I/O register with its reset value, CLKMD's lock (100 us, TI's rule of thumb [HYP]), the timers (PSC/TIM counting, TINT, auto-reload, TLB), the watchdog (key sequence, write protection, prescaler, time-out to WDTINT), the I2C master transmitter (bit timing from the clock dividers, address and data bytes, ACK/NACK, ARDY, STOP, I2CISRC), the DMA controller (SPRU587E: element and frame synchronization, latched and dropped events, address modes, auto-initialization, the channel interrupts; an element 2 cycles after its event, TI's best case [HYP]; channels do not compete for ports [HYP]), McBSP1's transmitter and receiver with their clocks, frame syncs, DMA and interrupt events, McBSP0 on the codec's bit clock and frame syncs (a word in each slot of a frame, the next free one; a receiver out of reset takes a word at the end of each of its slots), the codec (TI SLWS106: its register defaults and reset; as master in USB mode it clocks McBSP0 at 12 MHz with a frame every MCLK/fs bit clocks, fs from SR and BOSR; its DAC turns each frame's left and right words into a sample, mixed to mono and resampled to the host's 48 kHz, and plays them when selected, powered and not muted), the flash's read array and signature (0020h/0090h, the M28W160BT entry of the image's own part table [IMG]). The MMC/SD controllers (SPRU593A): commands timed from the clock dividers, R1/R2/R3 responses into MMCCIDX/MMCRSPn, response time-outs (MMCTOR), block reads into MMCDRR (first byte in the high half, Figure 1-7) with DRRDY, the receive DMA event, the clock stopped while MMCDRR is full (DRFUL), DATDNE and MMCNBLC, and their interrupts; MMC/SD2 reaches the memory card slot the main processor's controller uses too [SCH], so the real firmware initialises the card and reads its partition and boot sector (Nac 2 clocks [HYP]). The DSP's GPIO inputs read the board's pull-ups (GPIO0, GPIO1) [SCH], GPIO7 ("ADSP USB detect") low, no cable; the ID words at 3800h-3802h read 0 [HYP]. The link: the DSP runs while the UEM lets it (register 0x10 bit 5 [ROM]) in slices of at most 50 us of the main processor's time, its CPU cycles converted from the main clock; each McBSP1 word it sends is decoded into a byte for the serial port, each byte the port sends becomes a frame sync and 9 words of samples. Hypotheses: the boot ROM copies the load table at flash 0x1000 to RAM and takes the reset vector it loaded (TI's bootloader format is not checked yet); one cycle an instruction (no pipeline, no wait states); a parallel pair's second instruction sees the registers as they were before the pair; loop context in CFCT as this model keeps it; CLKX1 at 115200 Hz and the bytes from the phone arriving at the DSP's own sampling rate, whatever the port's 57600 bit/s, which leaves the line's real bit rates open; the codec at I2C address 1Ah (a TLV320AIC23) with a 12 MHz MCLK; its ADC sends 0 (no microphone); the DAC's level is taken before the headphone volume (registers 2-3); a frame slot with no word ready is skipped (the chip sends the last word again). Strict: McBSP digital loopback and a side shifting data on its own clocks, 8-bit DMA elements, a DMA address off its port, the I2C module as receiver or slave, a watchdog time-out to NMI or reset, MMC writes and stream transfers, and the RTC, USB and ADC stop the DSP with the reason. Not yet: the codec's normal clock mode, other interface formats and different ADC and DAC rates; the flash's program, erase and status commands (an unknown request to the test object, 3Ch, makes the firmware clear the flash's status, 50h, which stops it); circular and bit-reversed addressing, dual 16-bit arithmetic, the dual-memory (Xmem/Ymem) and coefficient (Cmem) multiplies, IDLE. Without `--adsp-firmware` a stand-in plays its side [ROM: adspserver.exe, euart1.pdd, adspctrl.ldd]: it runs while UEM register 0x10 bit 5 is set, then sends PhoNet resource 0xD0 message 4 over the serial port (the server answers with message 5), acknowledges every frame that asks for it, and answers each resource 0x82 request with message id + 0x60 and the same body [HYP], which covers ENOS's start-up self-test (ST_ADSP_RUN_REQ 0x2B, St_product.c 0x516A6218; without ST_ADSP_RUN_RESP 0x8B within 3 s the phone restarts, reason 26). The answer's result halfword (message offset 6, which the request leaves at 0x5555) is set to 0, passed [ROM: 0x516A629A]; a failed ADSP test is one of the faults behind "Device start-up failed". Serial port: receive FIFO and interrupts (group 1 bits 3, 5, 4) as euart1.pdd uses them; 57600 bit/s byte timing [HYP] | finding what makes the firmware play (nothing up to the home screen or a key press does: key tones are the cellular DSP's, resource 0xF3 to device 0x7C; requests 00h-7Fh with zeroed data get no answer, the firmware checks their data), to check the audio path against it; the line's bit rates; making the real firmware the default once it is fast enough. Checked: ENOS's start-up self-test (0x2B) passes with the real firmware |
| Current sensor (Zocus) | [ROM] serial bus device 4 (registers 0x80-0x9F; cbus.dll logical 0x2D-0x45). 0x80 chip id 0x0400 [HYP], 0x8D read/write (ENOS's ST_ZOCUS_CBUS_IF_TEST writes 0x55/0xAA), other registers storage. ENOS's current measurement (0x51653CA4) answers the start-up test ST_CURRENT_CONS_TEST (resource 0x17): it needs 0x8F (reference) in 1140-2650 and 0x95 (sample) not 0, else it reports error 32765/32766 and the test fails, which also shows "Device start-up failed"; the current is about (0x95 / 0x8F - 0.5) x 2200 mA. [HYP] no sensor model: 0x8F reads 2200 and 0x95 1000 (about -100 mA) | read the registers on a phone; model the measurement |
| RF chip id self-test | [ROM] ST_RF_CHIP_ID_TEST (0x516A60C0) asks ENOS's resource 0x1B for the RF chip's id and expects "T..03"; nothing answers, so it ends with 0x0D after 1 s, which the start-up tolerates | model the RF chip behind the DSP |
| Real-time clock (UEM) | [ROM] rtc.dll (0x5034DE20) reads the time of day from UEM registers 0x11-0x13 (seconds, minutes, hours) and a day counter from UEM 1 (8 bits), which it adds to a date it keeps itself (sent to ENOS, which keeps it in its permanent memory in flash: records 0xD4A4/0 and /1); UEM 4 must be non-zero (rtc.dll writes 0xC0 once the time is set), else it treats the clock as never set. The clock runs on the 32 kHz clock from the host's local time at start-up and through resets; UEM 2-4 (alarm, "set") are kept through resets. [HYP] power-on as a phone whose battery kept its clock running: UEM 4 = 0xC0, no alarm. The start-up app asks for the time and date on the first boot after C: is formatted (until C:\system\bootdata\FirstBoot.dat exists), as a phone does; afterwards the home screen shows the host's time of day and the date the user set, advanced by the days the host's clock has moved on. The date is software state, so the host's date is not given to the phone: the 8-bit day counter cannot reach today from the firmware's default date (13 Jan 2003) | the alarm; how rtc.dll and ENOS fold the day counter into the kept date before it wraps |
| Keypad | [ROM] ekeyb.dll (0x50418DD0): a matrix between pin ports D (0x0C150400) and E (0x0C15040C), with GPIO 19 as a fifth column; the rocker on GENIO 1, 2, 10, 11, 13 (active low); power on UEM 0x1F bit 1. Port registers: +0 data (read: pin levels), +2/+4/+8/+A set (low byte) / clear (high byte): +2 drives a pin, +4 enables its interrupt. A pressed key joins its two lines; a line reads low when driven low or joined to a low line, so ghosting follows. Interrupt 25 (IrqCTSI_IRQ): group 2 bit 2 for the matrix, group 3 bits 1, 2, 3, 5, 7 for the rocker. [HYP] Interrupts on a line going low; pins not driven read high (pull-ups); the set/clear registers read back their state. Checked on the V4.03 ROM: the start-up questions, the home screen and menus answer the keys | the music key (GENIO 28) and the key at E1/D1 (code 0xB6) have no host key; the power key raises no interrupt; key bounce |
| Set / clear latch 0x0C150034 | [ROM] only written: the bootstrap writes 0x20, then 4 to +34; ENOS writes bit 4 or 10 to +34 or +36 by its argument, its audio driver (Hw_audio.c) bit 4 to +36 before writing 0x3C00 to 0x0C15043A, and bit 7 to both around the 0x0C150B00 block. [HYP] one latch like 0x0C150030: +34 sets, +36 clears, both read it back; 0x0C15043A is storage | what the bits switch (clocks or resets of the audio interface and the 0x0C150B00 block?) |
| GPIO | [ROM] 0x0C120C14 is the direction register, 1 = input (sit.dll makes pin 0 an input and drives pins 1 and 18). Output pins read back their own level [HYP]. Inputs read 0, except pin 0, which follows pin 1 while pin 1 is driven (the audio DSP's start handshake in adspctrl.ldd) [HYP], and pin 9, the USB cable, low: no cable is modelled [ROM: adspctrl.ldd samples it every millisecond and reports a cable while it is high; adspserver.exe then sets the System Agent state 0x101F5CE1, which shows the USB icon and keeps the memory card unmounted] [SCH: VBUS drives "WD2 USB detect" high, pulled down without a cable] | the other chips on the pins (keypad lines, Bluetooth, MMC detect) |
| Timers | [ROM] 6 timers at 0x0C120A00 + 0x20·n: mode +04, served +08, prescaler +0C, counter +10, postscaler +18. Live ngpeek dumps show timer0 mode 2 (`0x00000002`) with counter `0x00062A0F` and reload/postscaler `0x000632EA`; timer5 mode 1 (`0x00000001`) [DEV]. The timer-0 handler at ekern 0x503225B0 increments the kernel tick count, with each tick representing 15625 µs [ROM]. Five timer0 phase intervals correlated with timer5 at its nominal 32768 Hz rate strongly support a 26 MHz timer0 input and a 64 Hz period: each observed modulo-reload decrement agrees with the prediction within one timer5 tick (~793 timer0 cycles) [DEV]. ROM timer-event code configures selector 0x20 in mode 1 and scales milliseconds by 26000 (ekern 0x50322A64-0x50322B74) [ROM]; a pending 5-second RTimer request still left live timer1 mode 0 in five snapshots, with non-monotonic counter values [DEV]. The 26 MHz timer1 rate remains a hypothesis, and the activation path is unknown. Other mode-1 timers are assumed to use 32768 Hz [HYP] | identify what invokes the ROM timer1 mode-1 path, then measure its rate and remaining timer transitions/prescaler behavior |
| UEM ADC | [ROM] channel in bits 11-15 of UEM register 0x19, result in 0x1A. Channel 13 (battery BSI resistor) reads 0x1E0, a normal Nokia battery: 5-93 is the factory test jig and puts ENOS in LOCAL mode with no user interface [ROM]. Channel 25 (battery voltage) reads 0x28A, 3.9 V at the 6.0 mV a step ENOS uses [ROM]. Other channels read 0 [HYP] | real readings from a phone; temperature and charger channels |
| Power key | [HYP] UEM register 0x1F bit 1 reads 1 (key held) for the first 1.5 s after reset, the bootstrap's check that the user is still holding the key; then released | wire to a host key so the phone can be switched off and on |
| UEM loop-backs | [ROM] for ENOS's power-on self-tests: with a loop bit set, a GENIO output comes back on an input. AUX_DA A0 to A1 (UEM 0x0A bit 3), EAR_DATA A2 to A3 (UEM 0x1B bit 10), TX_IQ_DP and SIM_CLK B0 to B1 (UEM 0x0C bit 5, only while B2 is high). Any failure makes ENOS stop with SELFTEST_FAIL:FATAL | none needed |
| Clock register pair | [ROM] 0x0C120014 / 0x0C120018, written together by the kernel; the registers Pulse changes. Live ngpeek reads `0x58120014` / `0x58120018` as `2A118480` / `2A118480` [DEV]; status at `0x58120020` / `0x58120024` is `3E103FF4` / `00000001` [DEV] | decode the remaining DPLL fields (see PULSE.md) |
| CPU clock | 26 MHz from reset; MCU DPLL writes derive `cpu_hz` from the 26 MHz reference, multiplier and divider. Live stock register `0x2213` reads locked and x4; Pulse preset values `0x2970` and `0x2A70` decode to 117 and 130 MHz [DEV/ROM/PULSE]. DPLL changes first advance time at the old rate and rebase fractional timer/frame phase. | exercise Pulse on real hardware and verify timer rates through overclock transitions; memory wait-state fields remain unmodelled |
| Everything else in the ASIC | strict mode stops on the first access to an unmodelled register | discovered from the ROM |

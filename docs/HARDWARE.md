# NEM-4 hardware facts

From the Nokia NEM-4 service manual (baseband, parts list, troubleshooting
chapters, issue 1 09/2003) and from the NEM-4 ROM. Each fact says where it
comes from; the ROM findings are also tagged in the source.

## Chips

| Part | What | Source |
| --- | --- | --- |
| UPP_WD2 | Engine ASIC: ARM MCU, DSP and digital control logic. A PDA version of Nokia's DCT4 UPP. Runs Symbian and the GSM stack | manual |
| UEM (D190, UEMK 4.4) | Power management, charging, RTC, 32 kHz sleep clock, watchdog, SIM, part of the external interfaces. Talks to UPP_WD2 over CBus | manual |
| Flash D310, D311, D313 | AMD Am29N643GT70MVAI (marking N643G7MI): 64 Mbit (4M × 16), 1.8 V, burst, multiplexed address/data bus, top boot. Chip enables on UPP_WD2 MEMCONT(2), (7), (9); write-protect on GENIO 17, 18, 27 | schematics, board photo |
| SDRAM D312 | Samsung K4M28163PD-JG1L, 128 Mbit (8M × 16), 1.8 V, 16-bit data bus, 14 address lines, on its own bus | schematics |
| ADSP | TI TMS320DA250 audio DSP (C55x core): MP3/AAC, USB, MMC; its own 16 Mbit flash; 12 MHz clock. Its flash image is the Phoenix data package's AdspFile (4.03: E403A400H450.USB, version ENOS4.00-ADSP4.00-HH4.50), see below | manual, image |
| Bluetooth N430 | LRB-2 module, clocked from the 26 MHz system clock and the 32 kHz sleep clock; has its own watchdog | manual |
| Display | MD-TFD LCD, 176 × 208, 4096 colours, 4 white LEDs | manual |
| Keypad | matrix on UPP_WD2 GPIO: rows 0-5 on GPIO 13, 12, 14, 15, 17, 18; columns 0-5 on GPIO 8, 9, 10, 11, 16, 30. Rocker on GENIO 1, 2, 10, 13, 11 (ROCKER1-5); music key on GENIO 28. 10 LEDs | troubleshooting test points |
| FM radio | Nectar, controlled over I2C | manual |

## Clocks

| Clock | Rate | Source |
| --- | --- | --- |
| System clock | 26 MHz VCXO (through the Mjoelner RF ASIC); off in sleep | manual |
| MCU after reset | runs directly on the 26 MHz clock while the DSP is held in reset | manual |
| DPLLs | three identical: MCU (up to 104 MHz), DSP (up to 117 MHz), accessory interfaces | manual |
| SDRAM interface | 104 MHz | manual |
| Flash interface | 104 / 3 MHz, burst | manual |
| MMC | 8.66 MHz | manual |
| SIM | 3.25 MHz | manual |
| Sleep clock | 32.768 kHz from UEM, to UPP_WD2, Bluetooth and the current sensor | manual |

The emulator starts the ARM at 26 MHz and paces it by `cpu_hz`, which the
guest's DPLL programming will set once that register is decoded.

## Physical memory map (UPP_WD2)

From the V4.03 firmware files and the bootstrap's region table for this
board (V4.03 flash 0x830, chosen by the flash ID, see below):

| Physical | Size | What |
| --- | --- | --- |
| 0x00000000 | 8 MB | flash chip: ROM image 0-7 MB, then 0x00700000 + 960 KB (region table) |
| 0x02000000 | 8 MB | flash chip: ROM image 7-11 MB in its first 4 MB; 0x02400000 is a separate region (the C: drive's flash file system, not in the firmware files) |
| 0x04000000 | 8 MB | flash chip: rest of the ROM image to 0x046B5000, language pack 0x04730000-0x047FFFFF |
| 0x06000000 | | probed by the bootstrap, no chip fitted |
| 0x08000000 | 4 KB | memory controller |
| 0x0A000000 | 16 MB | SDRAM |
| 0x0C000000 | 2 MB | peripheral window, kernel virtual 0x58000000 |
| 0x0C000000 | 16 KB | on-chip ROM the kernel calls into (+0CF4-+0F38); data reads give all ones, contents unknown |
| 0x0C004000 | 2 KB | on-chip RAM, repeated to 0x0C007FFF and again at 0x0C00C000 |
| 0x0C010000 | 960 KB | DSP memory: the kernel copies the DSP code (flash 0xA000 on) to 0x0C030100 and 0x0C06FF00 |
| 0x0C120000 | | clock registers, interrupt controller, timers, pins (see asic.c) |
| 0x0C148000 | | three DPLLs, 0x1000 apart; 0x0C149000 clocks the CPU |
| 0x0C150112 | | 32 kHz frame counter |
| 0x0C150420 | | serial bus to the UEM |
| 0x0D000000 | 16 MB | device region; the kernel writes its debug text to 0x0DE00000 |

## Flash identification

The bootstrap reads the ID of each chip select with both the Intel and the
AMD command sets, and accepts 16 parts (makers 0x01 AMD, 0x89 Intel,
0xEC Samsung, 0x20 ST). Each part has its own row of memory-controller
timing and burst set-up; the boot halts if a chip select answers with an
ID it does not know.

The device word 01 of the chip at 0x02000000 picks one of three memory
layouts (V4.03 code at 0x9B4): 22D1 one 16 MB flash and 8 MB RAM, 257E
or 267E the three-chip layout above with 16 MB RAM. Only the second fits
the NEM-4 and its firmware files. A second check (0x5AD8) reads words 01,
0E, 0F and 03 and accepts 257E/2502/2500 or 267E/2602/2600, each only with
bit 0 of word 03 clear. The emulator answers 0001, 257E, 2502, 2500 and
word 03 = 0010; which of the two the Am29N643G really returns is open
(the Am29BDS643G data sheet lists 227E/2202/2200, which this board does
not accept).

## Nokia firmware files

The service package's MCU file (`nem440.3c1`) and language pack
(`nem440.326`) are what `ngage-emu install` reads. Format:

| Part | Layout |
| --- | --- |
| File header | byte A2, big-endian u32 length, u32 count, then {tag, length, bytes} fields; C2 and C3 are names ("WD2 BT2", "STARSHIP & BT ALGORITHM", "WD2 ALGORITHM") |
| Block 0x25 | MCU file only: the flash loader the phone's boot ROM runs, not flash contents. 15-byte header with its total length at offset 6, then chunks {0x20, u32 length, 0xFF minus the sum of the length bytes, data} |
| Block 0x14 | flash data: u32 physical address, two's complement of the data's byte sum, u24 length, 0xFF minus the sum of header bytes 1-8, data |

All 2268 + 167 blocks of V4.03 pass both checksums. The language pack is
written after the MCU file and replaces nine of its blocks (the ROM header,
with a new checksum, and directory entries for the language files). The
resulting ROM image (linked at 0x50000000, 0x011C0000 bytes) holds 1017
files; `System\Versions\sw.txt` reads "V 4.03, 26-11-2003, NEM-4".

## Bootstrap sequence (V4.03)

What the bootstrap does on the way to the kernel, as far as the emulator
follows it (register details in `src/core/asic.c`):

1. Memory controller set-up, flash identification on every chip select
   (above), burst configuration of the flash (AMD command C0).
2. Clock: control 0x0C120004 = 0C, wait for bit 26 of 0x0C120020; DPLL
   0x0C149000 = 2210 (26 MHz x 4 = 104 MHz), wait for lock; control = 03,
   wait for bit 27.
3. Display: a port line on 0x0C150200 pulses the display reset, then the
   display interface at 0x0C121200 sends an Epson-style command set and
   clears the 176 x 208 screen.
4. Serial bus 0x0C150420 to the companion chips: register writes, and an
   ADC reading (device 15, register 58) that picks a start-up path.
5. Reset cause 0x0C150000 bits 1-3: on anything but power-on the 16 MB
   SDRAM is pattern-tested.
6. Page tables at 0x0A074000 from the layout table at 0x830; MMU on. The
   device measurement 0x09064000 is very likely this value with two
   nibbles read one level low.
7. ROM check (0x356C): MD5 over two ranges, compared with the table at
   0x8F00; a mismatch halts at 0x3290. The ranges are the language pack
   (0x51230000-0x5136BFFF) and the main image (0x50009000-0x511B4FFF).
   [DEV] Both match on a phone. The main range covers flash
   0x0000A000-0x002B2FFF, which the ROM header names at 0x174 (start
   0xA000, end 0x2B3000, then 0xBC4, 0x61232DBC, 0x80044352). The MCU
   file holds that area coded; a phone holds it plain (it looks like DSP
   code, not ARM). Each 16-bit word w at byte address a is stored as
   L(w) ^ Q(a >> 1): L a fixed linear map of the word's bits, Q a
   quadratic function of the halfword address's 21 bits. Found by
   comparing the files with a phone's flash; `install` undoes it
   (nokiafw.c), and the digest then matches.
8. Timer at 0x0C120A00 (0x3200): +04 control 2, +10 and +18 load
   0x0115B5C0, +08 cleared, then 0x0C120108 = 1 and IRQs on; 0x3268
   waits for +08 to become nonzero.
9. After the check (0x33E4) the bootstrap moves ROM 0x5000A000-0x50316FFF
   to flash +0x500000 in the page tables: [DEV] a phone maps 0x5000A000
   to 0x0050A000 and 0x50300000 to 0x00800000 (chip 0 again, the chip
   decodes 23 address bits), and keeps flash 0-5 MB at 0x51400000.

## Measured on a device

Read with `device/ngpeek` on a NEM-4 in supervisor mode (the values come
back through a timing channel, so single nibbles can be off; the on-chip RAM
contents decode to sensible ARM code, which supports the readings).

| What | Value | Meaning |
| --- | --- | --- |
| TTB (second run) | 0x0A074000 | the same as the emulator's bootstrap builds |
| CP15 ID | 0x54029152 | TI ARM915T, revision 2: the CPU is not an ARM920T |
| CP15 cache type | 0x05109149 | 16 KB instruction cache, 8 KB data cache, both 2-way, 16-byte lines, write-back |
| CP15 control | 0x0000127F | MMU, alignment checks, both caches, write buffer and R (ROM protection) on; V off, so the vectors are at virtual 0 |
| CP15 TTB | 0x09064000 | first run; two nibbles read one level low: a second run reads 0x0A074000 |
| CP15 DACR | 0x45555517 | in the file server's context |
| CP15 PID | 0 | no fast context switching |
| CP15 TLB lockdown | D 0x01E00000, I 0x03C00000 | live exact D-TLB result from ngpeek; the earlier D value was a timing-channel uncertainty |
| CPSR in a driver's factory function | 0x8000001B | undefined-instruction mode, interrupts enabled |
| Vectors at virtual 0 | `ldr pc, [pc, #0x28]` for the first seven, `ldr r8, [pc, #0x2C]` for FIQ | |
| 0x58120014, 0x58120018 | 0x2A118480 both | the clock pair, at stock speed |
| On-chip RAM 0x58004758 onwards | the flash routines the bootstrap copied there, including the AMD burst set-up (AA, 55, C0 = set configuration register) | |

Later dumps with `dump` lines (memory copied with interrupts off, so the
values are exact):

| What | Value | Meaning |
| --- | --- | --- |
| 0x58000000-0x58003FFF, 0x58008000-0x5800BFFF | all ones | not readable as data; the kernel runs Thumb code at 0x58000CF4-0x58000F38: an on-chip ROM |
| 0x58004000-0x58007FFF | one 2 KB block, repeated | the on-chip RAM; 0x5800C000-0x5800FFFF repeats it again |
| Timer n at 0x58120A00 + 0x20n | live exact dumps: timer0 mode 2, counter 0x00062A0F, reload 0x000632EA; timer1 counter 0x0017C665; timer5 mode 1; timer5 counter 0xFFFA829E. Repeated in-run timer5 reads: 0xFFFE5226 → 0xFFFBC477 → 0xFFF926D8 over coarse-log spans of 5.109375 s and 5.218750 s (apparent rates 32,752 and 32,848 Hz, consistent with nominal 32768 Hz). Five timer0/timer5 paired intervals, using timer5's nominal rate, show Timer0 decrements modulo 406250 within 689 cycles of the 26 MHz prediction (less than one timer5 count, ~793 Timer0 cycles); this strongly supports a 26 MHz input and 64 Hz period at nominal rates. Earlier coarse-log estimate near 0.8 MHz was a timing artifact. Separate 5-second `RTimer::After` and `RTimer::At` probes left timer1 in mode 0. Their queues are distinct: `After` at 0x80006C24 had pending-node cumulative deltas 311 and 1911 ticks for 5-second and 30-second requests (a repeated 5-second capture gave 307); ROM converts these intervals to 64 Hz ticks. `At` at 0x80006C20 had node deltas 5 and 30 for those deadlines. The separate callback head at 0x80006628 stayed zero | timer0 mode-2 26 MHz rate and 64 Hz period strongly supported; identify the timer1 mode-1 activation path and its live rate |
| 0x58120014, 0x58120018 | 0x2A118480, 0x2A118480 | live exact 32-bit dump of the clock-control pair |
| 0x58120020, 0x58120024 | 0x3E103FF4, 0x00000001 | live exact 32-bit clock-status dump |
| 0x58150112, 0x58150114, 0x58150116 | falling 0x9F..0, 0x9F, rising ~202 per second | a frame counter on a 32 kHz clock (160 ticks a frame) |
| 0x5814B000 | 0x0082 | chip revision (the kernel compares it with 0x107F) |
| 0x58148000, 0x58149000, 0x5814A000 | 0x2492, 0x2213, 0x2C02 | the three DPLL controls; 0x2213 = locked, x4 = 104 MHz |

ROM tracing of synchronous `User::After` (SWI `0xC000005E`) leads through
`0x5034217C` and `0x50343BC0` to the `0x80006C24` queue via `0x50342FB8`.
This is the same kernel queue used by `RTimer::After`; it is static ROM
analysis, not a separate live phone probe [ROM]. `RTimer::Lock` also routes
through `0x50343C74` and `0x50343020` to this queue [ROM]. In a live
`EOneOClock` probe, timer-1 mode, served, and prescaler were zero, the callback
head words were zero, and the request status was `KErrCancel` (-2) by about
0.55 s [DEV].

A separate live probe ran synchronous `User::After` on a worker while the main
thread captured state. At 5 and 30 s, queue walks of `0x80404804` found nodes
`0x80452FA0` and `0x80456520`; cumulative relative-delta totals through those
nodes were 278 and 1,874 ticks, respectively, about 0.5 s after launch. A
no-worker snapshot had 9 nodes and neither address; pending snapshots had 10
and 11 nodes, although other queue entries varied. The captured deadlines are
consistent with the requested intervals in the 64-Hz queue [DEV/HYP]. In both
pending captures timer-1 mode, served, and prescaler at `0x58120A24`..`0x58120A2C`
were 0; the counter was `0x0017C70E` and `0x0017C716`, and the four callback
head words at `0x80006628` were zero [DEV]. `User::After` did not activate
timer 1 at the sample instants; transient changes between snapshots are not
excluded.

A different ROM path uses the timer-1 callback list: `0x5032E684` constructs a
stack timer event, submits it through `0x50331D34` / `0x5032EB1C`, then spins
until its callback sets a completion flag. The API or kernel entry point that
reaches this path is not yet identified, and this is not a live phone result
[ROM].

A pending 86,400-second `RTimer::Inactivity` request added node `0x80456274`
with delta `0x00546000` (86,400 x 64) to queue head `0x80006C1C` (object
`0x80404824`). Timer 1 remained mode 0 and callback head `0x80006628` remained
zero [DEV].

## Audio DSP flash image

E403A400H450.USB (1,506,378 bytes), named by NEM_4.ini's `AdspFile`; not
part of the MCU files. What it shows [IMG]:

| Offset | What |
| --- | --- |
| 0x000000 | 0xAC bytes that look random (a signature or key, [HYP]), then 0xFF to 0x1000 |
| 0x001000 | load table: blocks of { 32-bit word address, 32-bit word count, the words }, big-endian, 17 of them, up to word 0x1FFA4; erased flash (0xFFFFFFFF) at 0x017698 ends it. The first block (0x80 words to word 0x80, byte 0x100) is the interrupt vector table: 32 entries of 8 bytes, the reset vector `CA 44 12 00` (start at 0x441200; bits 29-28 = 0: dual 16-bit stacks, fast return), most others `EA 44 E8 5D` (a default handler in the flash) |
| 0x041200 | the reset code, run from the flash itself at program byte address 0x441200 [flash on CE1, from 0x400000: SPRS205K Figure 3-1]; it calls into the loaded blocks within its first ten instructions, so something (the DA250's boot ROM [HYP]) loads the table first |
| 0x06AB80 | flash driver part names: Intel GT28F160B3T, ST M28W160BT, M28W160CT (16 Mbit, 16-bit, top boot), `dev_flash.c` |
| 0x06CAD0 | TI Chip Support Library: "CSL VERSION 1.05 [Nov  1 2001]" |
| 0x06CD9A | version "ENOS4.00-ADSP4.00-HH4.50" |
| 0x0C0000 | Beatnik sound bank (`IREZ`) for the MIDI synthesiser (`minibae.c`) |

Strings are UTF-16 big-endian (C55x 16-bit words). Source file names give
the program's parts: MP3/AAC/AMR-WB decoders, MIDI, FM radio, AIC23 codec
(`aud_aic23.c`), USB mass storage ("Nokia N-Gage"), the MCU link
(`c_madi_rx.c`, `c_madi_msg_tsk.c`), a downloader (`dloader_tsk.c`),
self-tests (`test_selftest.c`). The emulator puts the file at flash offset
0 [HYP].

What running it showed [IMG]:

- Relative branches count from the next instruction: 652 of 738 relative
  branches in the first 32 KB of code land on an instruction start that
  way, 239 counted from the branch itself. When the branch (or RPTB,
  RPTBLOCAL) is the first of a pair, the next instruction is the one
  after the pair: the link encoder's `RPTBLOCAL || MOV #0, AC0` (0x03FC74)
  only encodes bytes right that way, and the link task's
  `CALL L16 || MOV #1, T0` (0x03FD39) otherwise lands two bytes short.
- XCC's opcode 9Eh (SPRU374G: "the assembler selects the opcode
  depending on the instruction position in a paralleled pair") follows
  the instruction it controls, as its partner: 276 uses, about 100 of
  them before a branch, call or return, which XCC may not control; the
  link's receive decoder (`BAND; OR; XCCPART !TC1; ADD #1, T0` at
  0x004675) only yields the byte this way. 96h controls its partner
  after it, 9Fh the next instruction.
- In a pair the second instruction reads the registers as they were
  before the first wrote them (`MOV #1, AR3 || ADD AR3, AR2` at 0x03FC4F).
- A write to BRC1 also loads BRS1 [SPRU371F 2.9.2]: the firmware sets
  BRC1 once for a nested loop that runs many times.
- The parallel-enable bit is in the second instruction of a pair
  (`CALL P24 || MOV k4, dst`, 606 times: CALL has no such bit).
- TI's opcode table (SPRU374G Table 6-1) has `MOV XAsrc, dbl(Lmem)` at
  `ED ... XSSS 0101`; the image uses `EB ... XSSS 0101` (about 3,900 times,
  with XAR0-3, XSP and XSSP numbers), so RETA's store is `EB ... xxxx 0100`.
  tools/c55x_optable.py applies the correction.
- No chip name in the image; the only library tag is "CSL VERSION 1.05".

### The audio DSP's peripherals

The chip on the board is marked TMS320DA250GHH (the 179-ball GHH package
of TI's C5509), next to the ST M28W160BT flash, the AIC23 codec and a
12.000 MHz crystal [board photo]. The I/O ports the firmware uses all are
the C5509A's (SPRS205K Tables 3-22 to 3-39; `ngage-emu adsp --io` logs
each access by name):

| Port | C5509 peripheral | What the firmware does |
| --- | --- | --- |
| 0x0800-0x0813 | EMIF | clears all, then CE1 (the flash) to 1225h/153Fh/00FFh, EGCR to 0001h |
| 0x0C00-0x0CAF | DMA channels 0-5 (0x20 apart) | clears all six; enables channel 0 (CCR 4BC5h) on McBSP1's receive event: 9 words from DRR1_1 to RAM, auto-initialized, two buffers; sets up channel 2 (CCR 1846h, not enabled yet) for 32-bit words from RAM to DXR2_1/DXR1_1 on its transmit event |
| 0x1000-0x1003, 0x2400-0x2403 | timers 0 and 1 | starts both, auto-reloaded |
| 0x1C00 | clock mode register (CLKMD) | 0290h: PLL on, x5 = 60 MHz from the 12 MHz crystal; polls LOCK |
| 0x2800-, 0x2C00-, 0x3000- | McBSP 0, 1, 2 | resets all three; McBSP1: receive 9 16-bit words a frame, transmit one 32-bit word a frame; PCR 4905h: the receive clock from the DSP's sample rate generator (CPU clock / 29, about 2.07 MHz), the receive frame sync and the transmit clock from the device on the other end, the transmit frame sync on each DXR-to-XSR copy; receiver, transmitter, sample rate and frame sync generators out of reset |
| 0x3400-0x3401 | GPIO | GPIO5 made an output (IODIR 0034h) |
| 0x3C01-0x3C0C | I2C | as master transmitter: writes the device at address 1Ah, two bytes a register (7-bit register number, 9-bit value): registers 15 (reset), 0-9 at start, 2 and 3 when the phone sets the volume [IMG]. 1Ah is the AIC23's address with its CS pin low [HYP] |
| | | The codec's start-up setting [SPEC: TI SLWS106 3.1.3]: register 7 = 043h, master (it drives BCLK and the frame syncs), 16-bit words, DSP format (a frame sync, then the left and right words); register 8 = 023h, USB mode, SR 1000 and BOSR 1: 44.117 kHz from the 12 MHz clock, BCLK = MCLK; register 9 = 1, interface active; register 6 = 06Ch, DAC, ADC and outputs powered down. Request 0x17 sets the headphone volume (registers 2 and 3; 080h mutes); request 0x4B resets the codec and powers it all down (register 6 = 0FFh), then sets it up again with the outputs off [IMG, run with the phone] |
| | | McBSP0, set up by the firmware for the codec (routine at program 0x456DF6) [IMG]: PCR 0003h (bit clocks and frame syncs from the codec's pins), XCR1/RCR1 0140h and XCR2/RCR2 0040h (one phase, two 16-bit words a frame, no data delay), SPCR1 2000h, SPCR2 0100h (free running, in reset); DMA channel 3 is set up from a buffer at data word 0xCE19 (routine at 0x456EF2). Nothing up to the home screen takes it out of reset |
| 0x4000-0x4003 | watchdog | WDPRD, WDTCR 240Ch (time-out to reset, prescaler 2^13), enabled with the 5C6h/A7Eh keys and serviced in its main loop |
| 0x6C00 | external bus selection (EBSR) | reads it |

McBSP1 is a software UART to the main processor: the other end is the
serial port at 0x0C150500 that Symbian's adspserver.exe opens through
euart1.pdd as "ADSPComm" (see the stand-in in asic.c) [IMG, ROM]:

- The DSP is PhoNet device 0x78. Its first frames, built at start-up,
  are resource 0xD0 message 0x11, then, once the phone has acknowledged
  that, message 4: the one adspserver.exe waits for before it talks to
  the DSP. Both carry sequence byte 0x60. After message 5 the DSP sends
  resource 0x82 message 0xE8 to objects FF/FF and answers the server's
  requests (0x17 -> 0x77, 0x4B -> 0xAB, 0x1C -> 0x7C, and ENOS's
  start-up self-test 0x2B -> 0x8B with result 0, passed); its frames count
  one byte more than they hold, so one stray byte follows each, which
  the server's receiver skips while it looks for media 0x20 [IMG, run
  with the phone].
- Sending: the encoder (program 0x03FC68) turns each byte into one
  32-bit McBSP word: high word 0002h (a start pulse), then the 8 data
  bits LSB first, inverted and masked with AAAAh, one two-clock cell a
  bit: a 0 bit is a pulse half a bit long (cell 10), a 1 bit none
  (cell 00), like IrDA SIR (whose pulse is 3/16 of a bit); the word's
  other 14 bits are idle. The sender
  (0x004C6B) points DMA channel 2 at the encoded words, writes the word
  0002 2222h twice by hand (two 0x55 bytes: adspserver.exe starts its
  own frames with two 0x55 bytes too) and waits for XRDY to hand the
  rest to the DMA. Its transmit clock comes from the CLKX1 pin, so the
  bit rate is set outside the DSP [what drives CLKX1 is not known; the
  emulator clocks it at 115200 Hz, HYP].
- Receiving: the start bit is the receive frame sync (FSR1, from
  outside), then 9 words of 16 samples at the sample rate generator's
  clock: 60 MHz / 29 = 2.069 MHz, 16 samples a bit, so 129.3 kbit/s
  [IMG]. DMA channel 0 puts the 9 words of each byte in RAM; its
  interrupt (DMAC0, program 0x01D3DB, decoder 0x00465E) reads 8 of
  them, one data bit each, from the 10 middle samples (bits 3-12,
  BAND 1FF8h): a word with a pulse there is a 0 bit, one without a 1,
  as in the other direction.
- The rate does not match the 57600 bit/s adspserver.exe asks the
  serial driver for [ROM: 0x510ED752]; either the port's clock makes
  that setting another rate on the line or the rate changes later
  [open].

Without an acknowledgement from the main processor the firmware resends
its frame; adspserver.exe restarts the DSP through the UEM when message
4 does not come [IMG, ROM].

Memory [SPRS205K Figure 3-1]: on-chip RAM is bytes 0x000000-0x03FFFF
(128K words), CE1 is bytes 0x400000-0x7FFFFF, where the flash answers
(program and data space). The flash driver reads the chip's signature
(command 90h) and compares it with its part table (file offset 0x6A754):
Intel GT28F160B3T 0089h/8890h, ST M28W160BT 0020h/0090h, each 0x200000
bytes [IMG].

The 5509A boots from its own ROM in one of the modes its GPIO0-3 pins
select (SPRS205K Table 3-3), among them "16-bit asynchronous memory on
CE1", which reads a boot table from the flash. Whether the DA250's ROM
reads the image's load table that way (TI's bootloader note, SPRA375, is
not checked yet) and where it starts reading are not known, so the boot
stays a hypothesis.


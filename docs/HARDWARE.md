# Hardware facts of the NEM-4 and the N-Gage QD

The NEM-4 is meant unless another phone is named. What is known to differ on
the N-Gage QD is in "N-Gage QD (RH-29)" at the end.

From the Nokia NEM-4 service manual (baseband, parts list, troubleshooting
chapters, issue 1 09/2003; baseband, troubleshooting and schematics, issue 2
09/2004, see "Service manual issue 2 cross-check") and from the NEM-4 ROM. Each fact says where it
comes from; the ROM findings are also tagged in the source.

## Chips

| Part | What | Source |
| --- | --- | --- |
| UPP_WD2 | Engine ASIC: ARM MCU, DSP and digital control logic. A PDA version of Nokia's DCT4 UPP. Runs Symbian and the GSM stack. Marking UPPWD2F C V2.5, Nokia code 4370943 | manual, board photo |
| UEM (D190, UEMK 4.4) | Power management, charging, RTC, 32 kHz sleep clock, watchdog, SIM, part of the external interfaces. Talks to UPP_WD2 over CBus. Marking 4370825 PKOH80323 | manual, board photo |
| Flash D310, D311, D313 | AMD Am29N643GT70MVAI (marking N643GT7MI 0317GBB K on all three, the T for the top-boot part): 64 Mbit (4M x 16), 1.8 V, burst, multiplexed address/data bus, top boot. Chip enables on UPP_WD2 MEMCONT(2), (7), (9); write-protect on GENIO 17, 18, 27 | schematics, board photo |
| SDRAM D312 | Samsung K4M28163PD-JG1L, 128 Mbit (8M x 16), 1.8 V, 16-bit data bus, 14 address lines, on its own bus | schematics |
| ADSP | TI TMS320DA250 audio DSP (C55x core): MP3/AAC, USB, MMC; its own 16 Mbit flash (ST M28W160BT); 12 MHz clock (crystal marked 12.000). Marking TMS320 DA250GHH. Its flash image is the Phoenix data package's AdspFile (4.03: E403A400H450.USB, version ENOS4.00-ADSP4.00-HH4.50), see below | manual, image |
| Bluetooth N430 | LRB-2 module, clocked from the 26 MHz system clock and the 32 kHz sleep clock; has its own watchdog. On the module: Infineon PMB4626 V1.1, a Nokia 4370853 and an ST M28R400CB flash (4 Mbit) | manual, board photo |
| Audio codec | TI TLV320AIC23B (marking AIC23BG), next to the ADSP, on the codec I2C bus | schematics, board photo |
| RF | Infineon PMB3346 (marking MJOLNER, Nokia 4370867), the "Mjoelner" RF chip; a Renesas module 08125B beside it, [HYP] the power amplifier | schematics, board photo |
| Display | MD-TFD LCD, 176 x 208, 4096 colours, 4 white LEDs | manual |
| Keypad | matrix on UPP_WD2 GPIO: rows 0-5 on GPIO 12, 13, 14, 15, 17, 18; columns 0-5 on GPIO 8, 9, 10, 11, 16, 30. Rocker on GENIO 1, 2, 10, 13, 11 (ROCKER1-5: up, right, down, left, select); music key on GENIO 28. 10 LEDs | schematics A-13 (issue 1's test point list had rows 0 and 1 swapped) |
| FM radio | Nectar, controlled over I2C | manual |

## Clocks

| Clock | Rate | Source |
| --- | --- | --- |
| System clock | 26 MHz VCXO (through the Mjoelner RF ASIC); off in sleep | manual |
| MCU after reset | runs directly on the 26 MHz clock while the DSP is held in reset | manual |
| DPLLs | three identical: MCU (up to 104 MHz), DSP (up to 117 MHz), accessory interfaces | manual |
| SDRAM interface | 104 MHz | manual |
| Flash interface | 104 / 3 MHz, burst | manual |
| Peripheral bus and timers 0-4 | the MCU clock / (bits 15-19 of 0x0C120014 / 0x0C120018 + 1): 104 / 4 = 26 MHz ("The CPU's clock and what follows it") | device |
| MMC | 8.67 MHz (26 / 3) for data, 181 kHz (26 MHz / 144) while the card is identified; 26 MHz is possible too. Bits 7-10 of 0x0C120014 / 0x0C120018, see "Memory card (ngbench)" | manual, ROM, device |
| SIM | 3.25 MHz | manual |
| Sleep clock | 32.768 kHz from UEM, to UPP_WD2, Bluetooth, the current sensor and the FM radio chip | manual |
| Accessory DPLL (0x0C14A000) | reads 0x2C02 on a phone: bypass, so 26 MHz. The MMC's clocks are fractions of that, but that they come from here is a guess | device |

The emulator starts the ARM at 26 MHz and paces it by `cpu_hz`, which the
guest's DPLL programming sets.

## Service manual issue 2 cross-check

Michael supplied issue 2 (09/2004) of the baseband and troubleshooting
chapters and the schematics. Each statement was checked against the
emulator, the ROM and the phone.

Agrees with the emulator:

| Statement | Emulator |
| --- | --- |
| 26 MHz system clock; MCU up to 104 MHz; DSP up to 117 MHz | MCU DPLL 0x2213 gives 104 MHz. DPLL 0x0C148000 reads 0x2492 on a phone: x9, 234 MHz, [HYP] halved for the DSP's 117 MHz |
| SDRAM 128 Mbit at 104 MHz, 16-bit data, 14 address lines; flash 3 x 64 Mbit, burst, multiplexed, at 104 / 3 MHz | memory map and timing as measured |
| UEM watchdog: 32 s from reset, cannot be disabled, a register sets it; switching off is the power key's interrupt, then software sets the time to zero; the phone also switches itself off that way below the last battery cut-off | UEM register 0x12, a write of 0 switches off at once |
| "Device does not stay on": the most likely cause is the UEM watchdog after about 32 s | the same model |
| A shorted BSI line boots TEST or LOCAL mode | BSI ADC 5-93 puts ENOS in LOCAL mode [ROM] |
| UEM ADC: 10 bits, 11 channels, ends with an interrupt | readings are 10-bit |
| SIM clock 3.25 MHz, 372 clocks a character time by default | SIM_CLK_HZ |
| Keypad matrix, rocker and music key wiring (page A-13) | ekeyb.dll's matrix (see ACCURACY.md, Keypad) |
| Flash D310, D311, D313: CLK MEMCONT(6), AVD (5), CE (2) / (7) / (9), RESET (3), OE (1), WE (0), PS (4), RDY (8); WP on GENIO 17, 18, 27 (page A-10) | not modelled as pins |

Corrected in the emulator:

| Statement | Before | Now |
| --- | --- | --- |
| MMC: CLK, CMD and DAT0 only, 8.66 MHz | a card block moved at 150 ns a word, about 25 times faster than the bus allows | a block takes its bits on one line at 26 MHz / 3: 475 us for 512 bytes |
| (phone) MMC controller +00 reads 0x00A500A5 | read 0 | reads 0x00A500A5 |

Found on the phone with the help of the schematics: GENIO port B's latch
reads 0x0007, so GENIO 17 and 18 (write protect of two flash chips) are
high and GENIO 27 (the third chip's) is low. On the AMD part a low WP#
protects the two outermost boot sectors. The chips are not on the chip
selects in their order [SCH, pages A-3 and A-10]: FLCS0X is MEMCONT(7) and
goes to D311, FLCS1X is MEMCONT(2) and D310, FLCS2X is MEMCONT(9) and D313.
So the protected one is D313. [HYP] With chip select n at n x 0x02000000 it
is the one at 0x04000000. The emulator does not model WP#.

GENIO direction bits are 1 for an output, the opposite of the GPIO
register's [DEV, SCH]: the phone reads 0xD371 and 0xEE37, in which every line
that only the UPP drives (display reset 4, amplifier 8, card level shifter 12
and 15, supplies 14, 16 and 25, write protects 17, 18 and 27) is 1, and the
joystick's and the music key's (1, 2, 10, 11, 13, 28) are 0.

Errors and inconsistencies in the manual itself:

- The troubleshooting chapter's test point table has J197 (GPIO13) as keypad
  row 0 and J196 (GPIO12) as row 1; pages A-11 and A-13 have them the other
  way round. It has J567, the audio DSP flash's CE1#, at the DSP's pin C3;
  page A-8 has it at C5, and C3 is ARDY.
- The same chapter expects 2.85 V of VMEMA and 1.5 V of VAUX2. Page A-5 has
  a 1.8 V part for the first and a 3.1 V part (N264, LP3985-3.1) for the
  second. It measures VADSP at C267, which is VMEMA's capacitor; VADSP's is
  C293.
- The baseband chapter calls the SDRAM "128Mbits (4M x 16)"; 4M x 16 is
  64 Mbit. The schematics' K4M28163PD is 8M x 16, 128 Mbit.
- The troubleshooting chapter writes the sleep clock as "32.678kHz" once;
  it is 32.768 kHz everywhere else.
- The baseband chapter feeds the sleep clock to UPP_WD2, Bluetooth and
  ZOCUS; the troubleshooting chapter to UPP_WD2, Bluetooth and the FM
  radio chip. Both are listed above.
- The keypad schematic has an "FM radio" key (S134) at row 1, column 1;
  ekeyb.dll knows it as key code 0xB6. N-Gages have that key (reported by their
  owners, 2027-01-01), and the music key on GENIO 28.

Not modelled, from the manual: the power key watchdog (its register is
unknown), charging (see "Charging") and the backup battery (the RTC
keeps time about 7 hours without the main battery). Battery removal and the
2.8 V hardware cut-off are modelled, see "Injected faults".

## Physical memory map (UPP_WD2)

From the V4.03 firmware files and the bootstrap's region table for this
board (V4.03 flash 0x830, chosen by the flash ID, see below):

| Physical | Size | What |
| --- | --- | --- |
| 0x00000000 | 8 MB | flash chip: ROM image 0-7 MB, then 0x00700000 + 960 KB (region table) |
| 0x02000000 | 8 MB | flash chip: ROM image 7-11 MB in its first 4 MB; 0x02400000 is a separate region (the C: drive's flash file system, not in the firmware files) |
| 0x04000000 | 8 MB | flash chip: rest of the ROM image to 0x046B5000, language pack 0x04730000-0x047FFFFF |
| 0x06000000 | | probed by the bootstrap, no chip fitted |
| 0x08000000 | 4 KB | memory controller, kernel virtual alias 0x59E00000 [ROM] |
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
bit 0 of word 03 clear. The chips are the first kind (below), and the
emulator answers 0001, 257E, 2502, 2500 and word 03 = 0040 (the
Am29BDS643G data sheet lists 227E/2202/2200, which this board does not
accept).

[DEV] The service loader, run on a phone from the Twister box, reports
0001 257E 2502 0040 for each of the three chips (FLASHING.md 8). [HYP] The
fourth is word 03: 0F would be 2500, and bit 0 is clear.

[DEV] ngbench wrote the AMD autoselect sequence to each chip through the
kernel's mappings and read words 00, 01, 0E, 0F, 03 and 02, then reset with
F0 (device/ngbench/tests/flashid.txt). The phone ran on afterwards, but the
answers are not IDs:

| Chip (address used) | Words 00, 01, 0E, 0F, 03, 02 | After F0 |
| --- | --- | --- |
| 0 (0x50600000, cached ROM) | 0001 in every word | 0001 |
| 2 (0x50B00000, cached ROM) | 0001 in every word | 0001 |
| 1 (0x59800000, the C: mapping) | 0000 0000 0040 0A0E 0000 0000 | 00F0 |

The emulator gives 0001 257E 2502 2500 0040 0000 for all three.

The chips' marking, N643GT7MI, is the package marking of the
Am29BDS643GT7MVAI (data sheet 25692A2, ordering information: top boot, 70
ns, 54 MHz burst with handshaking, industrial). That data sheet gives the
ID 0001 227E 2202 2200 and handshaking word 43h. The emulator was booted
with exactly those answers: the bootstrap stops at 0x60C and the phone
never starts, so the real chips answer something else, one of the pairs the
bootstrap accepts [run]. Nokia's parts evidently carry their own device
IDs.

They answer 257E/2502/2500 [DEV]. The bootstrap turns the answer into a
type (0x50005AD8: 4 for 257E/2502/2500, 5 for 267E/2602/2600, 0 or 2 for
227E/2202/2200, 6 for 22D1), and ENOS keeps the chips' type in a byte at
0x8000CEB4. A phone reads 4 there (`device/ngbench/tests/flashtype.txt`);
the emulator reads 4 with 257E/2502/2500 and 5 when it answers
267E/2602/2600, so the byte follows the chips. [HYP] The cached reads are line fills, which the chips answer in burst mode, and a
burst in autoselect repeats word 00 (the manufacturer, 0001 = AMD) at
every address; the reset then did not reach the chip before the next
fill. The C: mapping returning the value last written suggests the bus
kept it, not that a chip answered. A clean reading needs an uncached,
non-burst mapping of each chip; this was not tried, because the phone
runs from these chips.

## Nokia firmware files

The service package's MCU file (`nem440.3c1`) and language pack
(`nem440.326`) are what `ngage-emu install` reads. Format:

| Part | Layout |
| --- | --- |
| File header | byte A2, big-endian u32 length, u32 count, then {tag, length, bytes} fields; C2 and C3 are names ("WD2 BT2", "STARSHIP & BT ALGORITHM", "WD2 ALGORITHM") |
| Block 0x25 | MCU file only: the Bluetooth module's firmware, not flash contents of the main processor. 15-byte header with its total length at offset 6, then chunks {0x20, u32 length, 0xFF minus the sum of the length bytes, data}. V4.03 and V3.30 carry the same 0x2DD94 bytes [IMG]: ARM code (ARM and Thumb) linked at 0x8010, peripherals at 0x00060000-0x000609FF, RAM 0x00040000-0x00047FFF (not the UPP_WD2 map), with the strings bt_hw_specific/dev_flash.c, eeprom_emul/dev_eeemu.c, a flash part table naming STM28R400CB (the LRB-2 module's flash), the version FLL_01_43_00 and the text "V 4_06 / 28-09-00 / LPRF / (c) NMP." The link address follows from the code: its exception handlers (0x81A8-0x81C0) and its table of 7 task stacks (0x35024) only line up at 0x8010. See "Bluetooth module" below. The N-Gage QD's MCU file carries the same kind of payload as a block 0x21. The header's other bytes are not a plain CRC-32 or byte sum of the data |
| Block 0x14 | flash data: u32 physical address, two's complement of the data's byte sum, u24 length, 0xFF minus the sum of header bytes 1-8, data |

Header fields, from the service package's loader and algorithm files
(SarasSoft UFS, which reuses Nokia's FPS-10 files) [IMG]: C2 names the
secondary boot loader the flashing tool sends first ("WD2 BT2": w2_2nd.fia
for ASIC ID 0x0082, w3_2nd.fia for 0x1080 and 0x1081), D4 lists the ASIC
IDs the file accepts (NEM-4: 0x0082 and 0x1081), C3 names the flash
algorithm, and C8 lists the address ranges the file programs, exactly
those of its 0x14 blocks. CB (32 bytes) has the layout of the plain
prefix of the loader files and [HYP] is the memory controller set-up for
flashing: its words 0x0485/0xBAAF and 0x0037 sit where a phone's
controller reads +04 = 0xBAAA0589 and +08 = 0x37. CD, CE, CF and D1 hold
100000, 333000, 2167000 and 51000 in every NEM-4 and QD file ([HYP]
time-outs); D3 is 64 bytes that differ in every file ([HYP] a digest).
The WD2 loaders and algorithms are encrypted after that prefix, so the
boot ROM decrypts them with a key in the chip [HYP]. Every file writes
chip 0 0x0000-0x012B and 0x0164-0xFFFF and skips 0x012C-0x0163, which
holds the phone's own security record.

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
   (nokiafw.c), and the digest then matches. [DEV] 2026-12-22, a V3.46
   NEM-4: the flash itself holds the area coded, as the file does, and
   reads give it plain only below 0x00800000. Through chip 0's alias at
   0x00800000 (ROM 0x5030A000-0x50314FFF there) user mode read flash
   0xA000-0x14FFF coded, equal to the V3.47 MCU file, while supervisor
   mode read it plain through ENOS's window; the two differ by exactly
   L and Q above. The same L and Q decode V3.47's file (its area ends
   at 0x2B1000 as its 0x174 says), and its main MD5 then matches: the
   coding does not depend on the key words at 0x174. [EMU] The emulator
   holds the area plain and gives it plain through the alias too.
   [OPEN]
8. Timer at 0x0C120A00 (0x3200): +04 control 2, +10 and +18 load
   0x0115B5C0, +08 cleared, then 0x0C120108 = 1 and IRQs on; 0x3268
   waits for +08 to become nonzero.
9. After the check (0x33E4) the bootstrap moves ROM 0x5000A000-0x50316FFF
   to flash +0x500000 in the page tables: [DEV] a phone maps 0x5000A000
   to 0x0050A000 and 0x50300000 to 0x00800000 (chip 0 again, the chip
   decodes 23 address bits), and keeps flash 0-5 MB at 0x51400000.
   The emulator maps chip 0 a second time at 0x00800000 for that
   (machine.c); before, a user-mode read of ROM 0x50300000-0x50316FFF
   (device/ngromdump) stopped it with an unmapped physical access.
   The end of the moved part is the end of the layout table's entry that
   starts at 0x300000 (0x317000 in V4.03; other versions differ, and
   their bootstrap holds the matching value at 0x3438).
   [DEV] User code on a phone can read 0x50000000 and 0x51230000 but not
   ENOS's window at 0x51400000. [EMU] Its sections are in domain 1
   (client) with AP 01, supervisor only. The emulator once checked
   permissions as a user's only for LDRT and STRT, so user code could read
   and write supervisor-only memory; it now checks every access made in
   user mode, and ENOS's window faults there as on a phone.

## Measured on a device

Read with `device/ngpeek` on a NEM-4 in supervisor mode. Most values below
came through a timing channel, so single nibbles can be off; exact dumps are
identified in the table. The on-chip RAM contents decode to sensible ARM code,
which supports the timing-channel readings.

| What | Value | Meaning |
| --- | --- | --- |
| TTB (second and latest runs) | 0x0A074000 | matches the emulator's bootstrap page-table base; the latest timing-channel read had 29% maximum error, so treat it as tentative |
| CP15 ID | 0x54029152 | TI ARM915T, revision 2: the CPU is not an ARM920T |
| CP15 cache type | 0x05109149 | 16 KB instruction cache, 8 KB data cache, both 2-way, 16-byte lines, write-back |
| CP15 control | 0x0000127F | MMU, alignment checks, both caches, write buffer and R (ROM protection) on; V off, so the vectors are at virtual 0; RR off (random replacement). Exact: ngbench reads it as `0x127F` [DEV] |
| CP15 TTB | 0x09064000 | first run; two nibbles read one level low: a second run reads 0x0A074000 |
| CP15 DACR | 0x45555517 | in the file server's context |
| CP15 PID | 0 | no fast context switching |
| CP15 TLB lockdown | D 0x01E00000, I 0x03C00000 | live exact D-TLB result from ngpeek; the earlier D value was a timing-channel uncertainty |
| CPSR in a driver's factory function | 0x8000001B | undefined-instruction mode, interrupts enabled |
| Vectors at virtual 0 | `ldr pc, [pc, #0x28]` for the first seven, `ldr r8, [pc, #0x2C]` for FIQ | |
| 0x58120014, 0x58120018 | 0x2A118480 both | the clock control register, at stock speed: writes to the first set bits, to the second clear them |
| GPIO virtual 0x58120C04 / 0x58120C14 / 0x58120C18 | five identical exact samples over about 7.9 s: 0x00820008 / 0x00800B01 / 0x0775F2FC | levels, direction, and configuration; configured inputs were 0, 8, 9, 11, 23, with pin 23 high and the others low; pin 24 was an output with its level bit low |
| On-chip RAM 0x58004758 onwards | the flash routines the bootstrap copied there, including the AMD burst set-up (AA, 55, C0 = set configuration register) | |

The UPP_WD2 pinout on schematic sheet A-3 separates `GPIO(37:0)` from
`GENIO(28:0)`: GENIO23 and GENIO24 connect to `FM RADIO SCL` and `FM RADIO
SDA`, while UPP GPIO23 is package ball R9. Sheet A-14 routes the VBUS-derived
`WD2 USB detect` net to GPIO(37:0) bit 20 [SCH]. The correspondence between
this UPP vector and the sampled 0x0C120C register bits has not been traced;
in the captured direction mask bit 20 is an output, while ROM `adspctrl.ldd`
polls bit 9 as cable state. Do not equate these numbering schemes until the
register-to-pad mapping is established.

A read-only dump of the bootstrap region table at `0x50000830` captured the
memory-controller row at `0x50000920` as `0x33400023, 0, 0x08000000, 0x1000`
and the SDRAM row at `0x50000930` as
`0x30000023, 0, 0x0A000000, 0x01000000`. The leading fields are not decoded;
they do not prove aliases by themselves. The live TTB read again gave
`0x0A074000` (29% maximum timing error). A 4 KiB read of known kernel data at
`0x80000000` contained none of the aligned words `0x0A074000`, `0x08000000`,
`0x30000000` or `0x33400000`; it revealed no alternate TTB alias. At virtual
`0x80074000`, 997 of 1024 words in a 4 KiB read were `0x55555555`. If that were
the TTB alias, addresses `0x80075600` and `0x80076000` would hold the entries
for virtual `0x58000000` and `0x80000000`; their four words were instead all
`0x55555555` and all zero, respectively, so this hypothesis is unsupported. A
read at candidate RAM alias `0x30074000` stopped at its first access and dropped
the phone connection; no data was returned.

Static analysis of the hash-matched live `ekern.exe` shows the kernel's generic
read helper at `0x5032464C` loading virtual base `0x59E00000` from `0x50324658`
and reading `[base + offset]`; the write helper at `0x5032465C` uses the same
base. The reset-cause path reads offset `0x40` [ROM]. A read-only `ngpeek`
capture through virtual `0x59E00000` returned `+00=0x70371040`,
`+04=0xBAAA0589`, `+08=0x00000037`, `+10=0x10222132`,
`+14=0x00022132`, `+18=0x00222132`, `+1C=0x00202112`, and zero at
`+40`, `+44`, and `+50` [DEV].

Static disassembly of a read-only capture of the live bootstrap ROM adds
write-side evidence. Routine `0x50000B6C` writes `+00=0x7037F800`,
`+04=0xB2950489`, `+08=0x37`, and `+10/+14/+18=0x20202112`. The setup path
at `0x500039C0` calls helpers that later write `+00=0x7037F800`,
`+04=0x00050245`, `+08=0x27` (`0x500036DC`), then `+04=0xBA800649`,
`+08=0x37` (`0x50003920`), and `+04=0xBAAA07C9` (`0x50003978`) before
additional read/modify/write operations. This is code and control flow, not a
live trace of writes; the written constants do not by themselves decode field
meanings or explain the different live readback values.

ROM routine `0x50005D74` then writes per-chip-select configuration words to
`0x08000010 + 4*n` for `n=2,1,0`, using a 16-entry lookup indexed by the
bootstrap's flash-ID classifier. Mapped selectors: 0, 4, 5, and 6 ->
`0x10202132`; 8 -> `0x30203122`; 9 -> `0x20202112`; 11 -> `0x20202132`;
14 and 15 -> `0x10202122`. Helper `0x5000551C` computes both
flash base `n * 0x02000000` and controller address `0x08000010 + 4*n`,
confirming that `+10`, `+14`, and `+18` correspond to the three fitted flash
selects. `+1C` is the fourth slot, corresponding to `0x06000000`, which the
region table identifies as unpopulated. Flash-mode helpers temporarily alter
bits 16-17 and 20-21 of a selected word while executing copied code from
on-chip RAM; the field meanings and resulting wait-state cycles remain
undecoded [ROM].

A read-only `UserHal::RomInfo` call returned the same eight entries in two runs
[DEV]. The supplied SDK 6.1 `e32hal.h` defines `iSize` in bytes, `iWidth` in
bits, `iSpeed` as wait states, and type 1 as flash [SDK]:

| Entry | iSize (bytes) | iWidth (bits) | iSpeed (wait states) | iType |
| --- | ---: | ---: | ---: | --- |
| 0 | 40,960 | 32 | -1 | 1 (flash) |
| 1 | 1,007,616 | 32 | -1 | 1 (flash) |
| 2 | 2,097,152 | 32 | -1 | 1 (flash) |
| 3 | 94,208 | 32 | -1 | 1 (flash) |
| 4 | 954,368 | 32 | -1 | 1 (flash) |
| 5 | 3,145,728 | 32 | -1 | 1 (flash) |
| 6 | 1,048,576 | 32 | -536,870,913 (`0xDFFFFFFF`) | 1 (flash) |
| 7 | 3,145,728 | 32 | -1 | 1 (flash) |

The returned negative `iSpeed` values provide no usable wait-state count; their
meaning is unknown. All entries report a 32-bit width, while the schematic
identifies 16-bit flash devices. The API entries have not been mapped to
physical chip selects, so this is not evidence that the physical flash bus is
32 bits wide. These are OS-reported metadata, not measured bus cycles and do
not decode the controller fields.

No controller registers were written; the `+50` read does not establish that it
is normally readable. The temporary `ranges.txt` was removed and the original
`ngpeek.txt` restored with a matching SHA-256. Existing dumps and kernel driver
files were untouched; the phone-side executable was restored from a build of
committed HEAD and its deployed hash verified. The controller alias is
established. The page-table alias was found later: virtual `0x41000000` (see
CPU and memory timing below); `0x30074000` and `0x0A074000` are not mapped
and must not be read.

Later dumps with `dump` lines (memory copied with interrupts off, so the
values are exact):

| What | Value | Meaning |
| --- | --- | --- |
| 0x58000000-0x58003FFF, 0x58008000-0x5800BFFF | all ones | not readable as data; the kernel runs Thumb code at 0x58000CF4-0x58000F38: an on-chip ROM |
| 0x58004000-0x58007FFF | one 2 KB block, repeated | the on-chip RAM; 0x5800C000-0x5800FFFF repeats it again |
| Timer n at 0x58120A00 + 0x20n | live exact dumps: timer0 mode 2, counter 0x00062A0F, reload 0x000632EA; timer1 counter 0x0017C665; timer5 mode 1; timer5 counter 0xFFFA829E. Repeated in-run timer5 reads: 0xFFFE5226 -> 0xFFFBC477 -> 0xFFF926D8 over coarse-log spans of 5.109375 s and 5.218750 s (apparent rates 32,752 and 32,848 Hz, consistent with nominal 32768 Hz). Five timer0/timer5 paired intervals, using timer5's nominal rate, show Timer0 decrements modulo 406250 within 689 cycles of the 26 MHz prediction (less than one timer5 count, ~793 Timer0 cycles); this strongly supports a 26 MHz input and 64 Hz period at nominal rates. Earlier coarse-log estimate near 0.8 MHz was a timing artifact. Separate 5-second `RTimer::After` and `RTimer::At` probes left timer1 in mode 0. Their queues are distinct: `After` at 0x80006C24 had pending-node cumulative deltas 311 and 1911 ticks for 5-second and 30-second requests (a repeated 5-second capture gave 307); ROM converts these intervals to 64 Hz ticks. `At` at 0x80006C20 had node deltas 5 and 30 for those deadlines. The separate callback head at 0x80006628 stayed zero | timer0 mode-2 26 MHz rate and 64 Hz period strongly supported; identify the timer1 mode-1 activation path and its live rate |
| 0x58120014, 0x58120018 | 0x2A118480, 0x2A118480 | live exact 32-bit dump of the clock-control pair |
| 0x58120020, 0x58120024 | 0x3E103FF4, 0x00000001 | live exact 32-bit clock-status dump |
| 0x58150112, 0x58150114, 0x58150116 | falling 0x9F..0, 0x9F, rising ~202 per second | a frame counter on a 32 kHz clock (160 ticks a frame) |
| 0x5814B000 | 0x0082 | chip revision (the kernel compares it with 0x107F) |
| 0x58148000, 0x58149000, 0x5814A000 | 0x2492, 0x2213, 0x2C02 | the three DPLL controls; 0x2213 = locked, x4 = 104 MHz |

A read-only attempt to dump `0x58004700` for `0x800` bytes returned no local
capture: after `ngpeek` exited, the link was lost before its output could be
fetched. The phone was reachable again on the next status check, and all nine
pre-existing ngpeek files were restored and SHA-256 verified. The cause of the
interruption is unknown; the range was not retried [DEV].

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
reaches this path is not yet identified [ROM].

A live read of the kernel export directory at `0x50347F48` (506 entries)
places the client at `0x503486AC`, zero-based slot 473 (the 474th entry)
[DEV/ROM]. The phone's `Z:\system\libs\ekern.exe` is byte-identical to the
saved image. A raw scan of the 393 module-like files in that directory
(8,994,172 bytes) found the literal `0x5032E684` only in `ekern.exe` (offset
`0x27710`); no other returned file image contains it. This excludes direct
literals in those files, not indirect dispatch or references in runtime
DLL-reference tables [DEV/ROM]. A live `EUser.dll` ROM header points to
`iDllRefTable=0x503CC5B8`; its single reference resolves to the `Econs.dll`
image at code `0x50643164` (UID3 `0x100039E7`, table `0x50644DE8`). The SDK
`econs.lib` names its sole export as `NewConsole`, and the phone image's single
export entry is `0x50644721`. The full `0x1C84`-byte Econs code image contains
no literal timer-client address. This is a console-library link, not an
identified timer trigger; the public trigger remains unknown [DEV/ROM/SDK/HYP].

A pending 86,400-second `RTimer::Inactivity` request added node `0x80456274`
with delta `0x00546000` (86,400 x 64) to queue head `0x80006C1C` (object
`0x80404824`). Timer 1 remained mode 0 and callback head `0x80006628` remained
zero [DEV].

## CPU and memory timing (ngbench)

Measured with `device/ngbench` on Michael's NEM-4 (December 2026): test code
runs in supervisor mode with interrupts off, timed by timer 0 (26 MHz). The
MCU DPLL read `0x2213` (104 MHz) in every run, and a loop of 32 NOPs took
36.00 cycles per iteration (32 + SUBS + a taken BNE), which confirms the
1:4 ratio of timer 0 to the core clock. Each figure is the difference of two
loop lengths, so call and set-up costs cancel; most are exact to a hundredth
of a cycle. The test lists are `device/ngbench/tests/cpu*.txt` [DEV].

Instruction timings with every access hitting the caches (cycles):

| Instruction | Cycles | Notes |
| --- | --- | --- |
| Data processing | 1 | +1 for a register-specified shift (ARM and Thumb); a failed condition 1 |
| ALU op writing PC, MOV PC | 3 | |
| B, BL, BX (ARM and Thumb) | 3 | untaken B 1; Thumb BL pair 4 (1 + 3) |
| LDR, LDRB, LDRH, STR (hit) | 1 | result latency: word 1 cycle, byte and halfword 2 (an immediately dependent instruction stalls 1 or 2) |
| LDR PC | 5 | |
| LDM / STM, n registers | max(n, 2) | only the last register loaded has a result latency (1), and not when n = 1 |
| LDM with PC | n + 4 | n counts PC: {pc} 5, {r1, pc} 6, {r1, r2, pc} 7 |
| SWP, SWPB | 2 | result latency 1 |
| MUL, MLA, MULS | 2 + steps | steps 1-4 from Rs, signed: 1 if bits 31-8 are all 0 or all 1, 2 for bits 31-16, 3 for bits 31-24, else 4. The accumulate is free; the result has no extra latency |
| UMULL, UMLAL | 3 + steps | steps from Rs, unsigned (top bits all 0 only) |
| SMULL, SMLAL | 3 + steps | steps from Rs, signed |
| Thumb MUL Rd, Rm | 2 + steps | Rd's value sets the steps |
| MRS (CPSR or SPSR) | 1 | no result latency |
| MSR CPSR flags | 1 | |
| MSR CPSR control | 3 | |
| MSR SPSR (flags or control) | 3 | |
| MRC p15, any register | 1 | result latency 1; an MRC right after another to the same register waits a cycle more (round 11) |
| MCR p15: DACR, drain write buffer | 5 | a drain waits until the buffer has started its last write (below) |
| MCR p15: clean D-cache entry | 8 | a dirty one 15 |
| MCR p15: clean and invalidate D entry by index (c7, c14, 2) | 8 | dirty 15 |
| MCR p15: invalidate D entry by address (c7, c6, 1) | 5 | |
| MCR p15: clean entire D-cache (TI, c7, c10, 0) | 8 | + 8 for each dirty line |
| MCR p15: invalidate I-cache | 24.5 | with the refill of the lines the next instructions need |
| MCR p15: invalidate a TLB entry | 5 | |
| MCR p15: invalidate a whole TLB | 49 | with the walk the next fetch then needs |

Instruction results:

| Case | Result |
| --- | --- |
| MULS, MLAS, UMULLS, SMLALS | C (and V for the long forms) keep their old values, set or clear |
| STR PC, STM with PC | store the instruction's address + 12 |
| STM with the base in the list and writeback | always stores the base as it was, first or not (STMIA, STMDB, Thumb STMIA) |
| ARM LDM with the base in the list and writeback | the base holds the written-back address, unless it is the last of two or more registers (PC counting), when it holds the loaded word; checked for IA, IB and DB, with 1 to 4 registers and with PC after the base |
| Thumb LDMIA with the base in the list | the base always holds the loaded word |
| LDR PC, LDM {pc}, MOV PC with bit 0 set | stay in ARM state (ARMv4T: no interworking but BX) |
| MUL with Rd = Rm, UMULL with RdLo = RdHi | Rd = Rm x Rs; RdLo = RdHi gets the high word |
| Unaligned LDR, LDRH, STRH, LDM | data abort: CP15 control A (bit 1) is set in the running system, so alignment faults are on |
| Storing over an instruction 8 bytes ahead | the old instruction runs (it was already fetched); 1 KB ahead the new one runs, from memory |

The caches (cache type `0x05109149`, control `0x127F`, random
replacement since RR is clear): 16 KB instruction cache and 8 KB data cache,
2-way, 16-byte lines. The data cache is write-back and allocates on reads
only: user chunk pages are C=1 B=1 (page descriptors `...55E`), and a store
to a line not in the cache costs as much as a store to uncached memory,
while stores after a load of the same line cost 1 cycle.

| Access | Cycles | Notes |
| --- | --- | --- |
| D-cache line fill from SDRAM (16 bytes) | 21.2 | an LDR that misses; an LDM4 of one line 24.3 (fill + 3); same for byte loads and for 32-byte strides |
| D-cache line fill from flash (16 bytes) | 47.0 | ROM at 0x50100000 / 0x50200000 (C=1 B=1 sections), whatever the stride; an LDM4 of one line 50 |
| Store through the write buffer to SDRAM | 6.09 per word, 5.08 per byte or halfword | the sustained rate of stores that miss the D-cache: STR, STRB, STM of 1 to 12 words; the core runs on while fewer are pending; sequential addresses are no faster |
| Uncached read after buffered stores | waits for the write buffer to drain | 8 stores, then a timer read: 48.8 + 32 cycles |
| Memory controller 0x59E00000 (uncached) | 5 | |
| 0x0C120000 block: timers, clock control, GPIO | 32 (8 ticks of 26 MHz) | any width; an LDM4 is 4 reads (128); the last 4 cycles overlap with following instructions |
| On-chip RAM 0x0C004000 | 36 (9 ticks) | any width |
| Chip revision 0x0C14B000 | 44 (11 ticks) | |
| DPLLs 0x0C148000 / 0x0C149000, interrupt groups 0x0C150000, 0x0C115000 | 52 (13 ticks) | |

Every uncached peripheral read is a whole number of ticks of the peripheral
bus's clock, 26 MHz at stock speed. That clock is the CPU's, divided by 4,
and not the 26 MHz reference as first thought here ("The CPU's clock and
what follows it"). The costs in ns are 308 (8 ticks) to 500 (13 ticks).

### Memory system (rounds 4 to 8)

`device/ngbench/tests/cpu4.txt` to `cpu8.txt` measured the write buffer,
SDRAM, the caches' misses and the cache operations [DEV]. B is the test
buffer, at physical `0x0A48F000` to `0x0A4AEFFF` in these runs (read from the
kernel's page tables, below); the page directory is uncached SDRAM at
physical `0x0A074000`, virtual `0x41000000`.

| What | Measured | Notes |
| --- | --- | --- |
| Write buffer depth | 16 entries | 16 stores to SDRAM run at 1 cycle each, the 17th waits; a word, byte or halfword store takes one entry, an STM one per register |
| Write buffer drain to SDRAM | 6.1 cycles a word, 5.1 a byte or halfword | the sustained rate; stores to the same or to sequential addresses alike |
| SDRAM rows | 1 KB | stores alternating between two rows of a bank: 34 cycles a pair instead of 12 (a row change costs about 11 on a write, 8 on a read) |
| SDRAM banks | address bit 22 selects the bank [DEV]; [HYP] bits 23-22, four banks | bits 10 to 19 change rows within a bank (B against B + 0x400 ... 0x8000, B against pages 0x10000 to 0xF0000 below it, page directory offsets 0x400 to 0x3000); B (bit 22 set) against the page directory (bit 22 clear) never changes rows. A 16 MB 4-bank SDRAM with 1 KB rows fits |
| Uncached SDRAM read | 14 cycles a word, 13 a byte or halfword | the page directory alias; an LDM is 14.1 a word (no bursts) |
| Uncached read after a store | waits for the store to finish | a store then a page-directory read: 22.3 |
| D-cache line fill after stores | waits for the write buffer | 4 stores then a fill: 26.6 cycles longer than the fill alone |
| D-cache fill evicting a dirty line | + 33 cycles, synchronous | the write-back is not buffered |
| Critical word first | no | a fill stalls for the whole line whichever word was asked for |
| On-chip RAM 0x0C004000 store | 31.75 cycles back to back | 8 ticks of the bus; the core runs on after 24 cycles ("Every test at Pulse's clocks") |
| On-chip RAM load | 35.75 back to back; a load and 8 NOPs 40 | 9 ticks of the bus; the core runs on after 28 cycles; an LDM4 is four loads (143.75) |
| A load right after a store | + 1 cycle | LDR or LDM, cache hit or miss, any address; with an instruction between them, no cycle |
| I-cache line fill from SDRAM | 16-17 cycles | sequential code called cold (`sdram_cold`, `loop_cold`) |
| I-cache line fill from flash | 66-68 cycles | a ROM function called cold (`rom_cold`), against 46 for a D-cache fill from flash |
| I-cache sweeps | 8, 12 and 16 KB loops hit; 24 KB costs 14.1 more a line, 32 KB 16.3 | random replacement would miss a third less often at 24 KB than at 32 KB, round robin at the same rate; the phone is in between |

The ROM words at `0x50328428` read on the phone match the dump
(`FLASH.BIN`) [DEV].

The kernel's cache maintenance seen in the emulator: a clean and invalidate
by index loop at `0x503283C8` (set in bits 11-4, way in bit 31, run about 8000
times during boot), drains (c7, c10, 4), invalidate D by address loops at
`0x503865E4`, one invalidate of both caches, and the bootstrap's clean of the
whole D-cache, drain and I-cache invalidate at `0x53B0` [ROM].

The kernel keeps the page directory (physical `0x0A074000`, the TTB) mapped
uncached at virtual `0x41000000`, and its page tables at virtual
`0x42000000`: the first table there (physical `0x0A072000`, the
level-1 entry `0x0A072051` for `0x42000000`) maps the pages that hold the
tables, its own first, so table n of page k is at `0x42000000 + k * 0x1000 +
n * 0x400`. The table for the user chunk at `0x00700000` was physical
`0x0A3F4400`, virtual `0x42018400` [DEV]. The emulator's page walks gave the
alias; an exact 16 KB dump on the phone confirms it, decoding to the
expected sections:
`0x58000000` -> `0x0C000432`, the ROM sections at `0x50400000` onwards,
`0x59800000` -> flash `0x02400000` with C=1 B=0. The phone's and the emulator's
page directories at the home screen agree in every global entry; they differ
only in process and chunk tables [DEV].

Register values the same runs read on the phone, for comparison with the
emulator (the emulator's in brackets where they differ): MCU DPLL
`0x0C149000` `0x2213` (`0x2211`), DPLL `0x0C148000` `0x2492` (`0x2491`), clock
`0x0C120014` `0x2A118480` (0), GPIO `0x0C120C04` `0x00820008`
(`0x00020008`), `0x0C150100` `0x0220` (`0x7200`), `0x0C1500B8` `0x1002` (0),
`0x0C115000` `0x0006FFFF` (0), memory controller `0x08000000` `0x70371040`
(`0x7037F800`). Bit 1 of all three DPLLs reads as set, in bypass too
(`0x2C02`), whatever was written: the emulator now returns it, and the clock
pair's `0x2A118480` as its reset value, and pin 23 high. The rest are
interrupt and DSP state of the moment.

The DPLL at `0x0C148000`, the DSP's, reads `0x2492` when Linux takes over from
Symbian and does not lock again when ENOS's start sets it anew: bit 0 was still
clear after 3 s, and after each of `0x1000`, `0x0C`, `0x03`, `0x80` and `0x400`
to +120004 and setting it again [DEV]. ENOS waits for that bit without a limit
(flash 0x27F9F0). The DSP sleeps then, while after power-on it runs.

**The DSP sleeps most of the time in Symbian, too** [DEV]. Read on a phone at
its menu (ngpeek, 2026-12-28), awake once and asleep in all of five later
samples:

| | awake | asleep |
| --- | --- | --- |
| DPLL `0x0C148000` | `0x3493`, locked | `0x2492` |
| `0x0C120000` | `0x0101367F` | `0x0001267F` |

Linux finds the values on the right after the takeover. While the DSP sleeps
its memory (0x0C010100) keeps nothing that is written, and the DPLL does not
lock. Nothing tried brings it back, but it can be stopped and started anew: see
"Stop, clock and memory" at the cellular DSP.

The DSP's program has two ways to idle [IMG, EMU: its own code, traced while it
ran]. Between tasks it executes `IDLE` with 0x000B in the idle configuration
register (port 1): processor, DMA and peripherals stop, the clock runs on. For the
deep sleep (code at byte address 0x01BDE2) it saves and masks its interrupts,
writes 0x001F, which stops the clock generator, too, and after waking waits
0x1965 turns for the clock. In the emulator, with a network, it goes there once,
0.2 s long during the start, and then only idles, some 8000 times a second. [HYP] The
phone above was in its offline profile, so its DSP had nothing to stay awake for.
The emulator's registers read as in the table then; what is written to the DSP's
memory during the sleep it still keeps.

The other words, awake: +120004 `0x0001367F`, +120008 `0x0101367F`, +12000C
`0x0001267F`, +120010 to +12001C `0x2A118480`, +120024 1, +120028 and +12002C
all ones, +120030, +120034 and +12003C `0x0B`, +120038 `0x0010000B`. The
emulator returns these, but for +120004, +120008, +120034 and +120038, which
read back what was written.

### Interrupt controller (ngbench)

`device/ngbench/tests/intc.txt` read every word of the three IRQ banks
(0x0C120100 + 0x40 n) and the three FIQ banks (0x0C1201C0 + 0x40 n) but
+14, which was thought to acknowledge:

| Word | IRQ banks 0, 1, 2 | FIQ banks 0, 1, 2 |
| --- | --- | --- |
| +00 | 0x20 | 0x20 |
| +04 enable mask | 0x02000001, 0x00114000, 0x00000800 | 0x0C000000, 0, 0 |
| +08, +0C, +10, +18, +20 to +2C | 0 | 0 |
| +1C | 0xA0AB3FF4, 0x2AAAAAB2, 0x3082B2AB | the same as the IRQ bank |

[HYP] +00 is the number of sources in a bank. +1C is one register per
bank, seen from both halves: two bits a source, perhaps edge or level, or a
priority. The emulator now reads all of these as the phone does and keeps
+1C as written. Its enable masks match the phone's, except for IRQ source 51
(bank 1 bit 19), which the emulator has enabled at that moment and the
phone not.

**Acknowledging.** Reading +14 only reports. [ROM] When ENOS may not
sleep, its idle loop (flash 0xAF5C8) polls +14 of all six banks with IRQ
and FIQ masked, leaves on the first value that is not 0 and expects the
interrupt to be taken afterwards. The emulator used to take a timer or DMA
source away on that read: the kernel's tick and event timer were lost and
Symbian stopped at the white Nokia screen as soon as FBUS traffic kept ENOS
awake [run]. [ROM] The kernel's handlers of timers 0 and 1 (0x503225C0,
0x50322AC0) and of DMA channel 0 (through 0x50324BC8) start by writing 0 to
the timer's or channel's +08. For a channel that acknowledges nothing: its
source is up whenever the channel is idle [DEV: `dma3.txt`], see "DMA
controller and LCD interface". For a timer [DEV: `timers2.txt`,
`timers3.txt`] the source is its served flag, +08 itself, and what a write
there does depends on the mode; see "Timers (ngbench)". Writes to the controller's +10 do nothing. A source
that is not enabled does not show in +10, and shows again when it is.

### The display's lines and commands

[DEV] A NEM-4's display took no picture from other code than Symbian's until two
things were right:

- **Pin functions.** lcd.ldd sets bit 1 of 0x0C14F008, bits 4 and 6 of
  0x0C14F010 and bit 13 of 0x0C14F018 before each picture and clears the last
  two afterwards [EMU, from a trace]. With them clear nothing arrives.
- **Parameters.** A word carries 24 bits, so the four parameter bytes of the
  commands 0x15 and 0x75 take two words, the second one 0. After a single word
  the next picture is ignored.

- **On and off.** lcd.ldd turns the display off with 0xAE, waits 70 ms, sends it to
  sleep with 0x95 and waits 50 ms; 0x94, 60 ms and 0xAF turn it on [ROM: 0x504004E0,
  0x50400508-0x5040053C].

With both, reading the display's memory back (0x5D) gave the color just drawn.
The emulator asks for the same two things.

### DMA controller and LCD interface (ngbench)

`device/ngbench/tests/dma.txt` read all 16 words of the seven DMA channels,
the channel setting register and the LCD interface's +00 and +04 [DEV]:

| Word | Phone | Notes |
| --- | --- | --- |
| +00 | 0x1B | every channel |
| +04, +08, +24 | 0 | +08 (start) reads 0 once a transfer ends |
| +0C, +10 | values never written by the drivers on channels 2-6 | [HYP] storage left as it powered up |
| +14 source | the transfer's end: 0x0AFE6EB4 for the card channel, 0x0A002540 for the LCD channel | the card channel's start plus 0x200 bytes; the LCD channel's 27 lines (9504 bytes) on from 0x0A000020 |
| +18 | 4 on channels 0 and 1 | as written |
| +1C, +28 | 0xFFFFFFFF | every channel, whatever was written (lcd.ldd writes 0x20): write only |
| +20 destination | as written | the card port 0x10120624, the LCD port 0x10121208 |
| +2C count | 0xFFFFF after a transfer, 0 on unused channels | counted down through 0 in 20 bits |
| +30 | 1 on channels 1 and 6, else 0 | unknown |
| +34 to +3C | 0xFFFFFFFF | |
| 0x0C120060 | 0x97643272 | its set (+64) and clear (+68) words read the same; the drivers set channels 0 and 1 (2 and 7) |
| LCD +00, +04 | 0x49200000, 0xFFFFFFFD | |

The emulator now reads these the same way: the card channel's registers
match the phone's word for word after a transfer. The LCD channel ends
where the last screen update ended, which differs from run to run.

`dma3.txt` ran channels 2 to 6 in every way the registers suggest [DEV]:

| Register | What it does |
| --- | --- |
| +04 | bit 0 enables the channel. While it is 0 the channel ignores writes to every other register. 3 reads back as 1, 2 as 0 |
| +08 | starts: with bit 0 set (1, 5) the channel runs freely, a memory copy; with bit 1 set (2, 3) each unit waits for the peripheral's request. 0 and 4 start nothing. Reads 0 at the end; 0 written stops the channel |
| +14, +20 | source and destination. They move on during the transfer, and +2C counts down |
| +18, +24 | what is added to them per unit; bits 0 and 1 are ignored |
| +1C, +28 | width of the source's and the destination's accesses in bits: 8, 0x10 or 0x20 |
| +2C | units of the narrower width, minus one |
| 0x0C120060 | 4 bits per channel, the request it waits for: 2 the card, 7 the LCD, 0xF none. A channel whose request never comes waits for ever |

If the widths differ, the wider side takes several narrow units, the first
in the low bits. A narrow write to SDRAM writes the whole word, the rest 0.

[ROM] The kernel copies memory this way (set up at 0x5032130C, started at
0x503213C4 with 1). `dma2.txt` had found that nothing moved, and that was the
test's fault: it wrote the addresses before +04, so the channel did not take
them, and it started with 2 on channels whose request never comes.

**Addresses.** To the controller the peripherals are at 0x10000000: the
display's port is 0x10121208. PhantomOS gave it the CPU's address, 0x0C121208.
On a NEM-4 [DEV] that transfer never ended, and it took others with it, also
after it had been stopped: the card's channel moved nothing any more, and the
cellular DSP's loader waited for ever for its first word from the flash.
Without that transfer the card was there and the DSP started, twice in a row.
The emulator does the same [HYP]: any address at 0x0C000000 stops all channels
and the DSP's flash until the next reset.

**Interrupt.** Bank 0 source 6 + n is a level, not an event: it is up while
the channel is idle, drops when a transfer starts and rises at its end. No
write to the channel or the interrupt controller takes it away; the kernel
enables the source after it has started the channel. After a transfer is
stopped it rises only a moment later.

**Speed.** All of it follows the CPU's clock and the bus divider. With the
CPU at 104 MHz and the bus at 26 MHz, in bus clocks per 32-bit word:

| Copy | Clocks |
| --- | --- |
| SDRAM to SDRAM, two rows of one bank | 34.2 (1.3 us) |
| SDRAM to SDRAM, one row, or two banks | 30.4 |
| flash to SDRAM | about 39 |
| SDRAM to the LCD | 8 (308 ns) |

A formula that fits every clock measured, within about 6 %: 18 bus clocks
and 50 CPU cycles for a word read and written, 16 bus clocks more between two
rows of one bank, 36 more from flash; 6 bus clocks for each further narrow
write, 6 and 6 CPU cycles for each further narrow read. For the LCD, 4 bus
clocks and 14 CPU cycles, rounded up to a whole bus clock. The CPU copies
faster (see "CPU and memory timing"), so a DMA copy only saves its time.

A further narrow read takes the same whether the source moves on by 4 or
stands still. The N-Gage QD's controller is a later one that differs in this,
in its steps and in its addresses ("N-Gage QD (RH-29)", DMA).

A DMA read of the on-chip RAM at 0x0C004000 froze the phone [DEV]. It stayed
frozen for more than five minutes and the UEM's watchdog did not switch it
off, though interrupts were off all that time. [OPEN] Why.

### Memory card's supply

GENIO 12 (output latch 0x0C150202 set, 0x0C150204 clear) switches it on a NEM-4
[DEV]: with the pin low the card answers nothing, with it high again it can be
started as usual. Symbian sets it; ENOS clears it when it starts, before Symbian's
driver is there. The QD's pin is not known.

The audio DSP reads music from the same card by itself. Before that Symbian
clears GENIO 12, sets GENIO 15 and then bit 2 of UEM register 0x10; afterwards it
clears 15 and the bit, sets 12 and starts the card again [run with the phone].
So 15 is the card's supply for the DSP [HYP].

### Memory card (ngbench)

`device/ngbench/tests/mmcbench.c` (built by `mkmmc.py`) drives the MMC
controller itself, in the order epbus.dll does, on Michael's phone with its
32 MB card [DEV]. Times are from the write that starts a command, in ticks of
26 MHz. The emulator gives all of them within about 2 %.

| | Ticks | Time |
| --- | --- | --- |
| Response to a command (SEND_STATUS) | 330 | 12.7 us: 104 clocks of the card's bus and 0.7 us |
| Read: first byte, in the 64 KB of the card read last | 3400 | 131 us |
| Read: first byte, elsewhere | 6110 | 235 us |
| Read: 512 bytes | 12288 | 473 us: 24 ticks a byte, 8.67 MHz |
| Read: from the last byte until the bus is idle | 56 | 2.2 us |
| Next block of a multiple-block read, whole | 12420 | 478 us |
| Write: a block, until the controller is idle, in the 64 KB written last | 20370 | 783 us, 294 us of them the card storing it |
| Write: the same, elsewhere | 598000 | 23 ms |
| Next block of a multiple-block write, not the last | 12480 | 480 us |
| Last block of one (2 or 4 blocks), until idle | 33600 | 1.29 ms |

The 64 KB are 64 KB of the card's addresses: a write at 0x57FE00 after one at
0x577000 was quick, the next at 0x580000 slow. They will be this card's
erase groups, so another card differs [HYP].

**Clock.** The response's time at each setting of bits 7-10 of the clock
control register gives the card's clock:

| Bits 7-10 | Response, ticks | Card clock |
| --- | --- | --- |
| 0x400, 0x600 | 122 | 26 MHz |
| 0x480, 0x680 | 330 | 8.67 MHz, 26 / 3 (0x480: the driver's, for data) |
| 0x500, 0x580 | 15040 | 181 kHz, 26 MHz / 144 (0x580: the driver's, for identification) |
| 0x700, 0x780 | 18690 | 145 kHz, 26 MHz / 180 |
| bit 10 clear | - | the phone restarted twice in a list that had these; not tried one by one |

At 26 MHz the card's blocks came back right in three reads. A block then takes
5330 ticks (205 us), the DMA channel's own speed, and not 4096, so about 2.4
MB/s against 1.08; the access time stays. A card made for 20 MHz is
overclocked by that, and writes were not tried.

**Status (+18).** Bit 4 is up while the data port has data, or takes some.
Data busy (bit 2) rises once a command that carries data has gone out, before
its response, and after a write it stays until the card has stored the block.
The response bit and command idle come together. CMD12 after the last block
of a write answers 0xC00 (receiving, not ready for data).

**Control (+04).** Kinds 5 to 7 are towards the card and 8 to 10 from it. A
read command started with kind 5 is answered, then the port asks for data and
the card waits to send, for good. Writing 2 ends the controller's side of
that; the card needs CMD12. A read after one broken off half way got no data
until the driver had used the card again. [OPEN] What it does to cure that.

[OPEN] The data port: 128 word reads by the CPU did not empty a block of 512
bytes, so a word read does not take four bytes. The DMA channel reads it a
byte at a time. The emulator gives four bytes to a word.

### Memory controller and interrupt groups (ngbench)

`device/ngbench/tests/memctl.txt` read the memory controller's first 0x80
bytes and the seven interrupt groups' words [DEV].

| Memory controller | Phone | Emulator |
| --- | --- | --- |
| +00 | 0x70371040 | the same, now (written 0x7037F800) |
| +04 | 0xBAAA0589 | the same after the first deep sleep, 0xBAAA0D89 before |
| +08, +48 | 0x37 | the same |
| +0C | 0xBABF6DFF | the same, now |
| +10 (chip select 0) | 0x10222132 | the same |
| +14, +18 (chip selects 1, 2) | 0x00022132, 0x00222132 | the same, now: bits 28-30 read 0 there, though the bootstrap writes 0x10202132 (0x50005E64) |
| +1C (empty chip select), +5C | 0x00202112 | the same, now (nothing writes it: the reset value) |
| +2C, +6C | 0x001D4CFF | the same, now |
| +3C, +7C | 0x001FF5FF | the same, now |
| +4C | 0x003D6DFF | the same, now |
| the rest | 0 | 0 |

The bootstrap's chip-select table (0x50005D74) gives one word to chip
types 0, 4, 5 and 6 alike, so these readings do not tell the flash IDs
apart.

+04 bits 10-11 carry the SDRAM commands the bootstrap issues (0x50003794
and the routines after it set them to 11 for each command, then put 0x200
back, always by read-modify-write). Its last write leaves 0xBAAA0D89, and
ENOS's wake from deep sleep leaves 0xBAAA0589 [ROM] [run], so +04 is plain
storage: an N-Gage QD read each of the two at a time [DEV].

+00's low half is not storage: the bootstrap writes 0x7037F800, and a phone
reads 0x1040 there. Both places that wait for its bit 11, the bootstrap
(0x500037F8, it stops when the bit is 0) and ENOS's wake from deep sleep
(V4.60 for the RH-29, flash 0xB0008), set +04 bit 6 just before and clear it
after. [HYP] The low half is a status, and bit 11 is set while +04 bit 6 is.
The emulator does that, and gives 0x1040 otherwise.

Each group's enable word reads its mask and its disable word the inverse,
in all seven groups (group 2 0x8586 and 0x7A79, group 3 0x00FE and
0xFF01). Pending read 0x1002, 0x0800, 0x0220, 0x0001, 0x0E02, 0x2000 and 0
for groups 0 to 6. The emulator reads the same: the inverse from the
disable word.

The only disable-word reads in a boot and a Glimmerati launch [run] come
from hw_mbus (flash 0x1B9E38), which tests bit 5 of group 2's, the MBUS
interrupt, and reports the interrupt enabled when the bit is clear. The sleep check at 0xC2B54 takes an enabled MBUS
interrupt as a veto, and the idle loop at 0xBD010 asks every such check
before the phone may sleep. With the mask in the disable word the emulator
read the MBUS interrupt as enabled and never let the phone sleep. ENOS
switches the MBUS event, group 0 bit 0, on (0x515B9D58) before it binds a
handler to it (0x514C2560) [ROM]; one that is pending then is never cleared
[DEV: seen when ENOS was started a second time, beside Linux]. An
earlier attempt with the inverse seemed to stop Glimmerati from starting,
but Glimmerati starts with it now, with the launch keys at their usual
times and with them 0.3 G cycles later [run].

### UEM registers over the serial bus (ngbench)

`device/ngbench/tests/uem.txt` read the UEM's registers through the serial
bus controller at 0x0C150420 (+00 frame length - 1, +02 address with bit 8
for a read and bit 10 done, +06 data), with interrupts off, polling the
done bit [DEV]. It left out 0x28, 0x34 and 0x3D-0x3F, which interrupt
handlers read.

A transfer takes time: the done bit came after 34-36 polls for an 8-bit
frame and 50-51 for a 16-bit one, about 11 us plus 1 us a data bit ([HYP]
a 1 MHz bus clock). The emulator finished transfers at once; it now takes
that long, and polls the same count.

cbus.dll's table (0x50383574, 20 bytes an entry: device, access, register,
-, bits) gives each register its frame: UEM registers 1-0x13 are 8 bits,
0x14-0x1F 16. A 16-bit frame on an 8-bit register returns the value shifted
up by 8 with 0xF0 below (0x85F0 for 0x85).

| UEM register | Phone | Emulator |
| --- | --- | --- |
| 0x01 | 0 | 0x47 |
| 0x04 | 0x85 | 0 |
| 0x06 | 0x03 | 0xFF |
| 0x07 | 0xFF | 0xFF |
| 0x09, 0x0B, 0x0D, 0x0F, 0x10 | 0 | 0, now (were 0 or 8, 0xA1, 0x1B, 0x0F, 0x60) |
| 0x11-0x13 (RTC seconds, minutes, hours) | the time | the emulated time |
| 0x16 | 0xCC27 | 0xDC27 |
| 0x1A (ADC result, 16-bit frame) | 0x2200 | 0 |
| 0x1B, 0x1C | 0x3315, 0x2501 | 0x0A00, 0 |
| the rest | 0 | 0 |

The emulator keeps what was last written in each register; the phone
does not for some and returns state of its own in others. 0x0B, 0x0D, 0x0F
and 0x10 read 0 although the drivers write them, so the emulator now treats
them as write-only; it still boots, and Glimmerati still starts [run]. 0x01
is the RTC's day counter and 0x1B-0x1C the IMEI, which differ by state, not
by kind. Which bits of 0x04, 0x06 and 0x16 are the UEM's own state is not
known; finding out would take writing to a power-management chip, which
these tests avoid.

The UEM's watchdog [HYP: register 0x12]: from 2.9 s after power-on the
phone writes 0x20 there every 2.9 s (a trace of every serial bus write in
a 20 G cycle boot; the only register written on such a steady beat), from
the kernel side through cbus.dll's write at 0x503822BC, and never writes
anything else to it. The emulator takes 0x20 as 32 units of 1.13 s
(36.2 s, the measured unit below) and, when it runs out, switches the
phone off; a 16-bit frame switches it off at once. From a reset an 8-bit
write can only shorten the time; after the UEM 0x16 sequence below each one
starts it again [HYP] (see ACCURACY.md). A phone with a full C: keeps writing it in the emulator.

Register 0x11 drives the vibration motor when it is written; reading it gives the
clock's seconds. ENOS (Hw_vibra.c, flash 0x29CA68) writes the strength, 0 to 15,
into the high four bits and 0x0A into the low ones, and clears bit 3 to switch it
off [ROM]. Its server for accessories makes 6 to 15 of a strength in per cent,
100 at first.

Register 0x17 sets the loudness of what the cellular DSP plays: the low four
bits are 15 less the volume, 2 at Symbian's volume 9 and 13 at volume 1 [ROM,
EMU]. The DSP gets the volume, too, and does not use it for this. [HYP] 3 dB a
step, and 15 is silence.

[DEV] `device/ngbench/tests/watchdog.txt` wrote 1 to UEM register 0x12
once from kernel mode (the transfer finished after 35 polls, as in the
emulator) and the phone switched itself off: it still answered over
ngage-link 1 s after the test and no longer 22 s after it. So register
0x12 controls a switch-off; the time it took and the value's unit are
still open (an ngage-link check takes about 5 s, too coarse to tell). On an
N-Gage QD the same write had no effect twice, [HYP] because the phone's own next
one came first, and switched it off the third time: it did not answer 5 to 18 s
later.

**The ASIC has a watchdog of its own**, 16 bits at 0x0C150006. ENOS writes 0x28
there every 2.9 s (flash 0xC1104) and 0xFF before it switches the phone off
[ROM]. [DEV] A NEM-4 whose Symbian had been replaced by other code
(PhantomOS's ngboot) that fed only the UEM's started again after 6.4 and 6.7 s,
which is 6.7 to 9.3 s after Symbian's last write; with 0x28 every 3 s it stayed
on for minutes. [HYP] The value counts units of 0.2 s, nothing runs before the
first write, and the restart leaves bit 1 in the reset register 0x0C150000. The
emulator does the same.

**The light** [EMU, from a V4.03 trace]: UEM 0x0F holds the brightness, UEM 0x13 = 0x80, and UEM
0x10 = 0xC0 is on, 0x40 off. A key press writes 0xFF, 0x80, 0xC0 to them. After
15 s Symbian dims from 0xFF to 0xF0 in 0x0F, then writes 0x40 to 0x10; so the
low four bits are the display's [HYP]. [DEV] 0xFF, 0x80, 0xC0 turn a phone's
light on; 0x40 in 0x10 alone, without the dimming, leaves it on.

[DEV] On a phone (FLASHING.md 12.3), from our own code at the kernel's
entry: register 0x12 needs an 8-bit frame (frame length 7; a 16-bit frame
switched the phone off at once). Value 2 switched it off about 2.5 s after
the first write, value 10 about 11.4 s after a single write, so the unit
is close to 1 s. Writing 0x20 every 3 to 23 s, or 0x1F and 0x20 in turn,
did not keep a phone on past 36 s after power-on, while stock firmware,
which also writes only 0x20 there, stays on. So a write of 0x20 alone does
not restart the 32 s time; what else stock
firmware does to stay on is open.

[EMU] What stock firmware writes there besides: every serial bus write of
a V4.03 boot in the emulator (a scratch build that logs index, frame and
value; `run --headless --fresh`, the first 38.5 s, 666 writes). The
bootstrap writes at 0.39 s, before the kernel's entry, so the phone runs
of our code had these too: 0x3B (17- and 16-bit frames), 0x2B (9 and 8
bits), 0x139, 0x35, 0x30 = 0x04, 0x2F = 0x0F. Everything else comes from
2.86 s on, after the kernel's entry, so our code never had it. At 2.86 s,
in this order: 0x36 (UEM 0x16) = 0xAAAA, 0x0000, 0xFFFF; 0x26 and 0x27
(UEM 0x06, 0x07) = 0xFF; the first 0x20 to 0x32 (UEM 0x12); 0x2B = 0x81;
0x39 = 0x0080; 0x3B = 0x28, 0x68; 0x82 = 0xFFFF and 0x8D = 0x55, 0, 0xAA,
0 (Zocus); 0x139 = 0x6880; 0x30 (UEM 0x10) = 0x44. Then 0x2B = 0xA1 and
0x2F (UEM 0x0F) = 0xFF at 2.89 s, the ADC (0x39, 0x36) all along, 0x28
(UEM 0x08) 182 times and 0x34 (UEM 0x14) = 0xF999 115 times up to 26 s,
and 0x20 to 0x32 every 2.9 s (14 writes). A QD's V4.60 [EMU] makes its light with 0x2F
alone: 9, then 0xF9, and at the end down to 0xF0 and 0; 0x30 stays 0x44. [HYP] The high
four bits are the keys' light: with 0xF0 left there a QD's keys stayed lit (a user's
report). [HYP] So stock firmware's 0x12
writes may count only after one of: the 0xAAAA, 0, 0xFFFF sequence on UEM
0x16 (it looks like an unlock or a test pattern), UEM 0x06 and 0x07 =
0xFF, UEM 0x0F = 0xFF, or UEM 0x10 = 0x44. A phone test that replays the
2.86 s burst before the first 0x12 write would tell which.

[DEV] The SIM card's switch, UEM 0x08 (8-bit frames): with 0x3B (UEM 0x1B) at 0x28
or 0x68 it reads back what was written. After that burst with 0x3B = 0 and 0x40
instead it stays at 2. Each step of the burst alone, with Symbian's values, leaves
the switch working. [HYP] Bits 3 and 5 of UEM 0x1B switch the card's supply or its
reference on.

[DEV] At the kernel's entry (about 2.6 s after power-on) the FBUS UART at
0x0C150500 runs at about 0.68 of the rate its divisor is meant for (ENOS's
115200 entry gives about 78 kbaud, its 230400 entry about 156,800): it is
still clocked from 13 MHz there, not 19.44 MHz (FLASHING.md 12.5).

### FBUS service port

[ROM] ENOS's Hw_fbus.c (flash 0x1BA200-0x1BB900) uses channel 1 of the
serial block at 0x0C150500; channel 2 is the audio DSP's.

| Register | Use |
| --- | --- |
| +00 | write: two bytes to send, bits 8-15 first |
| +02 | read: the last byte received, in bits 8-15 |
| +04 | status: bits 4, 5 receive errors; bit 8 (and 7) transmitter free |
| +08 | divisor: rate = clock / (bits 0-12 + bits 13-15 / 8) |
| 0x0C15004A, 0x0C15004C | 0x10 written on waking and before sleeping: [HYP] disarm and arm the wake-up interrupt |
| 0x0C1500BA (group 1) | bit 0 byte received, bit 1 half word sent, bit 2 the line woke the sleeping port |

The divisor's clock is an eighth of 13, 19.44, 16.8 or 19.2 MHz for system
types 0x40, 0x20, 0x10 and 8: decoded from the tables at flash 0x2E64F0 and
0x2E651C, which fit it within 1 % at every rate. [OPEN] What moves the UART
from 13 MHz at the kernel's entry to the table's clock.

[run] The emulator (`run --fbus`) answers as a phone does [DEV] for: the
power-up frame `55 55 1E FF 00 D0 00 03 01 01 E0 00 FF 2D`, acknowledgements,
the mode read (`65 05 05` in local mode, `65 01 01` after a normal start),
the change to normal mode (`64 00 00`, then a restart), the unasked mode
report in local mode (`27 00 C0 05 04`) and a version answer.

### UEM ADC channels and how service software reads them

[SCHEMATIC: NEM-4 schematics issue 2, page A-6, UEM D190] The UEM has the
phone's only general ADC, 10 bits, 11 channels. External inputs on
SLOWAD(6:0): 0 BSI, 1 BTEMP, 2 KEYB1, 3 KEYB2, 4 LS (light sensor), 5
VCXOTEMP, 6 PATEMP, with 100k pull-ups (R217-R220, R130) and 1 nF filter
capacitors (C226-C228). Internal: VBAT, charger voltage, charger current,
[HYP] VBACK (the backup cell on UEM P3).

[ROM] Software puts a channel number in bits 11-15 of UEM register 0x39
(or 0x139) and reads the result from 0x3A (src/core/asic.c). Numbers
seen: 13 BSI (bootstrap 0x3138, kernel 0x503831E0), 25 VBAT (ENOS's
battery check, 6.0 mV a step), and 3, 5, 12, 23, which the kernel reads
at start-up. The register field holds UEM channel x 2 + 1 (the low
bit set: 13 = UEM channel 6, 25 = 12).

[ROM] ENOS (code at virtual flash + 0x51400000) reads the ADC by
logical channel: 0x515B7FE8 (logical 0-15; 14 and 15 are not ADC
channels), 0x515B8078 (the average of n readings), 0x515B80B8 (the
same, converted). 0x515B7F40 maps logical to UEM channels and
0x514C0FC0 does the read (writes UEM channel x 2 + 1 to bits 11-15):

| Logical | UEM | Read by [ROM] | NEM-4 on the Twister [DEV]: raw, converted |
|---|---|---|---|
| 0, 1 | 12 | ENOS's battery check: VBAT | 735, 4601 (mV) |
| 2 | 9 | | 1, 22: charger voltage, mV [ROM], no charger |
| 3 | 10 | the charger code (Em_chr_info.c) | 14, 15: charger current, mA [ROM] |
| 4 | 6 | bootstrap and kernel: BSI | 14, 16: local mode (the box's 68k) |
| 5 | 1 | | 288, 301: [HYP] battery temperature in K (28 C) |
| 6 | 5 | the accessory code (Acc_local.c) | 5, 14 |
| 7 | 13 | | 1002, 2757: [HYP] VBACK in mV |
| 8 | 4 | | 682, 1874 |
| 9 | 2 | | 1007, 0 |
| 10 | 3 | the radio code (Radio_func.c) | 1010, 215: [HYP] a temperature (VCXO or PA) |
| 11 | 7 | | 505-546, 493-534 |
| 12 | 8 | | 328-375, 325-372 |

[OPEN] which of 2, 6-12 are KEYB1/2, LS, VCXOTEMP and PATEMP. The
emulator returns these raw values (the smaller of a range), with a
Nokia battery's BSI (461, read on a phone) and 3.9 V for VBAT instead of
the box's.

What ENOS makes of a raw reading [run]: set with `run --adc`, asked over
FBUS (message 0x11, below) on the emulated phone, which has no real phone's
calibration:

| UEM | Converted value |
|---|---|
| 12 | battery voltage, 2562 + 2.6278 x raw, mV |
| 9 | 15.6396 x raw, charger voltage in mV |
| 10 | 1.41736 x raw, charger current in mA |
| 6 | 1000 x raw / (1023 - raw): the BSI resistor in 0.1 kOhm against the 100k pull-up; 32767 from 1008 on |
| 4, 5, 7, 8, 13 | 1.31958 x raw |
| 1, 3 | a temperature in K, not linear: 0 gives 0, 1 551, 64 348, 128 326, 256 305, 512 282, 768 261, 896 247, 960 236, 1008 217, 1023 0 |
| 2 | about 935 - 0.99 x raw, 0 from 946 on; unit not known |

Against the NEM-4 on the Twister, the table above: channel 12 gives 4493 for
its raw 735 where the phone said 4601, channels 1, 3, 6, 9 and 10 differ by
at most 7, channels 4, 5 and 13 are lower by a factor of about 2.1, and 7 and
8 higher by one of 1.34. The
phone's own calibration values make the difference ("Battery and charger
voltages, checked", below). The emulator's battery
raw 650, chosen as 3.9 V at the 6.0 mV a step of ENOS's battery check, is
4270 mV in this conversion.

Battery voltage at the start [run], through that conversion: at 4270, 3899,
3665 and 3481 mV the phone starts, with fewer bars in its battery meter the
lower it is; at 3218 and 2824 mV ENOS stops feeding the UEM's watchdog and
the phone switches off 3.5 s after power-on. Lowered on a phone that is at
the home screen to 3350 or 3200 mV, ENOS has Symbian end its programs and
stops feeding the watchdog; the phone is off about 41 s later. The levels
between were not tried.

[ROM] Over FBUS, ENOS's energy management server is resource 0x17 (its
dispatcher at 0x515937E0 keys on resource << 8 | message id). Message
0x0F (payload: utid 0F channel n) answers 0x10 with the average of n raw
readings; 0x11 answers 0x12 with the converted value. Answer payload:
utid, 10 or 12, status (1 ok, 2 error), 00, value (s32 big-endian).
Before reading, both reset the server's measurement mode to 0
(0x515C69F4). `ngflash.py diag` reads channels 0-12 this way.

[FILE: UFS's code in its memory dump] UFS has no ADC, battery or
self-test function at all: none of those strings and no such handler.
Calibration values (ADC offset and gain, BSI gain in the service
manual's limits) live in the PM and are not read.

[DEV] Over FBUS, resource 0x17 answers gnokii's DCT4 battery-level
request (00 06 00 0A 02 00) with message 0x0B and six bytes, 01 01 16
04 07 07 on a NEM-4 powered by the Twister: [HYP] 7 of 7 bars; 0x17 is
the energy management server (above). The Twister's own status
bytes (f3, d3, 9400ff, a372 and the rest, FLASHING.md) say nothing of
the supply voltage or current that UFS shows.

**With ngbench** [DEV]. `adc.txt` ran on the NEM-4 with its own battery and
the charger (5.7 V) connected. Register 0x19 (0x39 on the bus) always reads
0. Right after a channel is written the result register reads 0; the next
read, about 27 us later, has the value with bit 13 set, and so have all
later ones. ENOS reads each result once, 36 us after the write, and does not
look at bit 13 [run]. So a conversion takes between 27 and 36 us; the emulator
takes 32 [HYP]. With 40, which it had for some hours, ENOS read 0 at each
battery check and showed one bar at any charge.

| UEM | Raw | | UEM | Raw |
|---|---|---|---|---|
| 0 | 40 | | 8 | 434 |
| 1 | 334 | | 9 | 365 (5.7 V by ENOS's 15.64 mV a step: the charger) |
| 2 | 1016 | | 10 | 1 |
| 3 | 1021 | | 11 | 13 |
| 4 | 659 | | 12 | 13 |
| 5 | 296 | | 13 | 1018 |
| 6 | 461 (BSI) | | 14 | 279 |
| 7 | 490 | | 15 | 79 |

In an earlier run, which wrote 0 to the control register's low bits instead
of the 0x5A4 it should have, channels 0, 5, 7, 8, 14 and 15 read 21, 6, 527,
538, 530 and 2, the others much the same. Channel 12 reads 13 here because the test left out what ENOS does before a
battery check.

**Battery and charger voltages, checked** [DEV: `volt.txt`; December 2026,
the NEM-4 with its battery, on the charger]. [ROM: 0x514C1014] Before it reads
channel 12, ENOS writes 0 to UEM register 0x09 and then 0x19 with bit 8 set,
and afterwards 8 to 0x09 again. On the phone channel 12 gives the battery's
voltage only after both writes: with either left out it stays at 13, and with
0x09 back at 8 it reads 17 or 18. Once set, conversions from 0.2 to 9 ms later
agree to 6 steps, but the first of a run can still be low. Channel 11 follows
too (12, then 567), and 7 and 8 change (494 and 437 to 318 and 279): [HYP]
0x09 switches loads or a divider at the ADC's inputs. Channels 6 and 9 do not
care. 0x09 always reads 0. The emulator does the same for channel 12.

ENOS converts with values that it keeps in RAM from 0x800225DC, taken from the
phone's own calibration, or defaults without one:

| | This phone | Default, as in the emulator |
|---|---|---|
| 0x800225DC: offset, then gain x 10000 | 1, 27613 | 0, 13196 |
| VBAT, mV | 2502 + 2.8872 x raw | 2562 + 2.6278 x raw |
| Charger voltage, mV | 16.299 x raw | 15.6396 x raw |
| Charger current, mA | 1.1227 x raw | 1.41736 x raw |

(the two small offsets of the charger's rows left out). So the phone's
readings, by its own values:

| | Raw | Value |
|---|---|---|
| Battery, 112 mA drawn | 564-570 | 4.13-4.15 V |
| Battery, 253 mA drawn, some minutes earlier | 556-562 | 4.11-4.12 V |
| Charger | 367-369, mostly 368 | 6.00 V |
| Charger current | 1 | 1 mA |
| BSI | 461 | 82 kOhm |

The charger's label says 5.7 V at 800 mA; it gave no current then, so 6.0 V
is its voltage without a load. The charger was seen (UEM 0x1F read 0x092C, bit
3 set) but the phone was not charging, with a battery near 4.15 V. The current
sensor agrees: its positive reading is current out of the battery, as the
emulator takes it. The two battery lines give 26 mV for 141 mA, 0.18 Ohm; the
battery model has 0.14 at once and 0.10 more within minutes. That is one
pair of readings, minutes apart, so a check of the order and no more.

These are the phone's own readings. No meter was on the battery.

Regulator outputs (page A-5: VCOREA, VAUD, VAUX2, VADSP, VMEMA, VHPA) are
not ADC inputs. A tool can only check them indirectly, by whether the
parts they feed answer: DSP and cellular servers (ngflash diag's normal
mode check), SDRAM (the firmware runs at all).

### Zocus current sensor (ngbench)

`device/ngbench/tests/zocus.txt` read the current sensor's registers
(serial bus device 4, 0x80-0x98) with 16-bit frames, interrupts off,
ngbench running and no charger [DEV]:

| Register | Phone | Emulator before |
| --- | --- | --- |
| 0x80 (chip id) | 0x0442 | 0x0400 |
| 0x85 | 0x0004 | 0 |
| 0x8D | 0x1300 | storage |
| 0x8E | 0x8B64 | 0 |
| 0x8F (reference) | 1437, at every read | 2200 |
| 0x95 (sample) | 786-796, from read to read | 1000 |
| 0x97 | 0x7F00 | 0 |
| the rest | 0 | 0 |

With ENOS's formula, (0x95 / 0x8F - 0.5) x 2200 mA, that is about +120 mA.
The emulator now reads 0x0442, 1437 and 795 there and starts 0x85, 0x8E and
0x97 with the phone's values. Read again with the charger connected, 0x95
gave 887-893, 0x8F 1440 and 0x8E 0x9A05, the rest as above: about +255 mA by
the formula. What it measures, and why the phone needs it to
charge, is in [Charging](#charging).

Which start-up self-tests can stop the phone. ENOS's self-test table
(St_func.c, flash 0x2F7860, 16 bytes an entry: name, a word whose top byte
is a group, flags, function) puts each test in a group. At power-on the
runner (0x5164A914) runs only group 1: the UPP register, UEM serial bus,
EAR_DATA, TX_IDP, SIM clock and I/O, MBUS loop-backs and the backup
battery. The start-up code (0x514C20AC) then stops the phone on a result
of 1 or 12 (MTC:SU:SELFTEST_FAIL:FATAL), takes another path on 2-9
(SELFTEST_FAIL:??, a call to 0x514C10B4 with 0) and goes on for 0, 10 and
11; in states 4, 5 and 13 it
ignores the result. Both current sensor tests are outside group 1
(ST_ZOCUS_CBUS_IF_TEST group 0, ST_CURRENT_CONS_TEST group 2), so they do
not run there [ROM]. With the sensor reading 0 for the reference and the
sample the emulator boots to the home screen and stays on for 20 G cycles
(about 3 minutes) [run].

The phone cannot start without the sensor, though [ROM]. The start-up of
the serial bus driver (cbus.dll, 0x50382EC0) writes 0xFFFF to register 0x82
and reads it back; 0 there is its fault 10. Then it reads the chip id, 0x80
(0x50383038), and an id other than 0x04xx is its fault 25. Either fault
restarts the phone. An earlier version of this page said that the firmware
reads none of the sensor's registers, and that it starts with all of them
reading 0; both were wrong.

A faulty Zocus. A phone with a defective current sensor typically starts,
shows a white screen without the Nokia logo and switches off (owner's
report). The emulator shows what the stock firmware does with three such
faults ([Injected faults](#injected-faults)) [run]:

- The sensor alone does not answer (`cbus zocus low` or `high`, as a dead or
  a removed one would [HYP]): the check above fails and the phone restarts
  every 2.9 s, 33 times in the 96 s of the run.
- The bus is held for the UEM too (`cbus all low`): the start-up waits for
  the UEM before it gets to that check. The screen stays white, without the
  logo, and since nothing can write to the UEM's watchdog, that switches the
  phone off 36.2 s after power-on. This is the reported picture. The UEM
  alone (`cbus uem low`) gives the same.
- The supply collapses: not modelled.

So the report fits a sensor that holds the serial bus [HYP]; it sits on the
system connector sheet with the battery current sense and on the UEM's
serial bus (schematics, page A-16). How long the phone stayed on would tell:
about 36 s for the bus, less for the supply. Replacing the part should cure
it. Removing it should not: the phone would then restart over and over.

The QD's V4.60 has the same check and shows the same three pictures [run]. Its
two faults are the calls at ROM 0x5037DF98 (fault 10, nothing at 0x82) and
0x5037DFB0 (fault 25, the id, with the errors of the reads before it). With
both replaced by MOV r0, r0 (0xE1A00000) and the ROM check's MD5 corrected,
V4.60 starts with `cbus zocus low` and `high` and runs its menus. [EMU] It
does not help while the bus itself is held. Charging without the sensor was only
run with the NEM-4's firmware (the fault table below: it stops at 78 %).
[DEV] On a real QD this cannot work: it does not start with changed code,
whatever the MD5 says (FLASHING.md, section 15).

### More instruction forms (round 9)

`device/ngbench/tests/cpu9.txt` timed the forms the first rounds left out
[DEV]. All accesses hit the D-cache; stores to lines not in it run at the
write buffer's rate (above). Every figure below matches the emulator.

| Instruction | Cycles | Notes |
| --- | --- | --- |
| LDRSB, LDRSH | 1 | result latency 2, as LDRB and LDRH |
| LDR / LDRH with a register offset, pre-index writeback, a negative offset | 1 | the written-back base is ready for the next instruction |
| Any instruction whose condition fails | 1 | LDR, STR, LDM, STM, MUL, UMULL, SWP, BL, BX, MSR, MRC, and a register-shifted ALU op alike |
| RRX, ROR #imm | 1 | |
| CMP, ADC with a register-specified shift | 2 | a dependent instruction after it does not stall |
| STM of user registers (`^`) | as STM | |
| A load right after an STM of one register | no extra cycle | an STM of one register takes 2 cycles with its store in the first; after STM of two (or a STR) the load loses a cycle |
| Thumb ALU, MOV/CMP of high registers, ADD SP, ADD Rd, SP | 1 | |
| Thumb register shift (ROR Rd, Rs) | 2 | |
| Thumb LDR/LDRH/LDRSB, register or immediate offset, SP-relative | 1 | LDRSH then a use: 3 for the pair |
| Thumb PUSH/POP | max(n, 2) | PUSH {r1}; POP {r1} 4; PUSH and POP of four 9 (the POP loses a cycle after the PUSH) |
| Thumb conditional branch | 1 untaken, 3 taken | |
| Thumb MOV PC, PC | 3 | |
| Thumb BX to Thumb | 3 | |

### Cache replacement (round 10)

`device/ngbench/tests/cpu10.txt` loaded lines that fall in the same set of
the 8 KB 2-way D-cache (B, B + 0x1000, B + 0x2000 and B + 0x3000; set 1 at
B + 0x10 ...) in fixed patterns, and counted misses from the time per pass
(a fill 21.2 cycles, 8 more when it opens another SDRAM row) [DEV]:

| Pattern (per pass) | Cycles | Misses | Round robin per set | Random |
| --- | --- | --- | --- | --- |
| A B | 2 | 0 | 0 | 0 |
| A B C | 87.3 | 3 | 3 | 2 |
| A B A C | 88.3 | 3 | 3 | 2.4 |
| A A B C | 88.3 | 3 | 3 | 2 |
| A B C D | 116.6 | 4 | 4 | 3.4 |
| A B A C A D | 132.4 | 4.5 | 4.5 | 4.3 |
| A B A X C | 89.2 | 3 | 3 | 2.4 |
| A X B Y C Z | 151.0 | 6 | 6 | 4.3 |
| A X Y Z | 60.2 | about 2 | 3 | 2 (60.7) |
| A B C X | 61.9 | about 2 | 3 | 2 (60.1) |
| A B X C X | 61.1 | about 2 | 3 | 2 (61.1) |
| A X B Y A Z | 62.1 | about 2 | 3 | 2 (62.1) |
| A X B X C X | 48.0 | about 1.5 | 3 | 2.1 (62.7) |

LRU is ruled out (A B A C would miss twice). Misses that follow each other
alternate between the two ways, exactly as round robin; when a hit to
another set comes between misses, the counts match a random choice to 2 %,
and one pattern (A X B X C X) misses less often than either. [HYP] The
victim comes from a free-running counter (control bit 14, RR, is clear: the
ARM920T's "random" replacement), sampled at each miss, so it alternates
when misses run back to back. The emulator keeps round robin in each set,
which reproduces 9 of the 13 patterns; the I-cache's 24 KB loop sits between
the two policies in the same way (above).

A later search tried more models. The emulator ran the 14 patterns
(`device/ngbench/tests/cpu10.txt`, with A B, X Y Z added) with the victim
taken from one counter for the whole cache advanced on each miss, and
from bits 0-3 of the cycle counter at the miss; a simulation tried about
a thousand counter rules besides (steps for hits and misses, in the same
set or another, either counter bit, every starting phase) [run]:

| Pattern | Phone | Round robin per set | One counter | Cycle bit 0 | Cycle bit 1 |
| --- | --- | --- | --- | --- | --- |
| A A B C | 88.3 | 87.9 | 4.0 | 59.9 | 60.0 |
| A B A C | 88.3 | 88.0 | 87.9 | 59.9 | 59.7 |
| A B C | 87.3 | 87.0 | 45.0 | 87.0 | 45.0 |
| A B C X | 61.9 | 88.0 | 46.0 | 60.0 | 60.0 |
| A B X C X | 61.1 | 89.0 | 47.0 | 61.0 | 75.0 |
| A X B X C X | 48.0 | 90.0 | 132.0 | 62.0 | 90.0 |
| A X B Y A Z | 62.1 | 90.0 | 132.0 | 62.0 | 90.0 |
| A X Y Z | 60.2 | 88.0 | 46.0 | 60.0 | 60.0 |
| A X B Y C Z | 151.0 | 150.0 | 110.0 | 102.0 | 150.0 |

(cycles a pass). None fits all of them. Round robin per set fits every
pattern that stays in one set; the cycle counter's bit 0 fits the patterns
with hits to another set between the misses, but not the ones in one set.
The closest simulated rule (a two-bit counter, bit 1 the victim, stepping
by 2 on a miss after an access to the same set and by 1 after an access to
another set, hits not counting) misses A B A X C (2.5 misses, not 3) and
A X B X C X (2, not 1.5), and has nothing in the hardware behind it. The
phone's own results for the patterns that cross sets vary from run to run
(20-86 ticks, against 2-7 within one set), as a choice that depends on
timing would. The emulator keeps round robin per set.

### Timers (ngbench)

The kernel's busy-wait timer (timer 2) and timer 3, programmed with
interrupts off and timed against timer 0 [DEV]:

| What | Measured |
| --- | --- |
| Rate in modes 1 and 2 | 26 MHz at stock speed / (prescaler + 1): prescalers 0, 1, 2, 3, 7 and 15 give ratios 1, 2, 3, 4, 8 and 16 to timer 0, to the tick over 250000 ticks. Timers 1 and 4 run at the same rate |
| Mode 0 | the counter holds (1000 written, 1000 read 2048 ticks later) |
| Mode 1 | counts down through 0 and on (1000, then -1060 2048 ticks later) |
| Mode 2 | shows 0 for a tick, then loads the reload value: a period of reload + 1 (995 with reload 500, then 443 after 2055 ticks and 360 after 2087 more) |
| Served (+08) | set by the timer on expiry, with interrupts off; cleared by a counter write while the timer runs (modes 1 and 2), not in mode 0, and by starting mode 1 with a count of 0 or more |
| Writing +08 | mode 2: the flag takes bit 0 of the value. Mode 0: 1 sets it, 0 does nothing. Mode 1: does nothing, whether or not the count has run out |
| Interrupt | the source's pending bit is the flag, however it was set: a 1 written to a timer that never expired raises it |
| Mode 2 with reload 0 | expires at once and again on every tick; the interrupt stays pending |
| Register widths | mode 2 bits (0xFF reads 3), prescaler 12 bits (0xFFF) |
| +00, +14, +1C | `0x64`, `0xFFFFFFFF`, `0xFFFFFFFF` in all six timers. In a later session +00 read 0x55555555 in timers 1 and 4 [OPEN] |
| State on a running phone | timer 1 mode 0; timer 2 mode 0, served 1; timer 3 mode 0, counter 164, reload 390; timer 4 mode 2, served 1, counter and reload 0 |

Timer 5 counts at 32768 Hz in mode 1 (above), so its input differs. Timer 3
is used by something outside the kernel's timer code: after a test left its
reload changed, the phone restarted. [ROM] The kernel's tick handler writes 0
to timer 0's +08, which in mode 2 ends its interrupt; the handlers of timers
1 and 4 write 1. Timer 1's interrupt ends with its next deadline, a count
written in mode 1; timer 4's handler disables the source. The emulator
follows all of the table. It raises a timer's interrupt at the underflow, the
tick after 0: with it at 0 the kernel's start-up waits on its event timer
(timer 1) never end.

**Timer 5 is slow to read** [DEV]: a read of any of its registers (+04, +08,
+0C, +10, +18) takes 5 of its own ticks, 153 us, and ends on one. The first
version of `clock.txt` waited for one exact value of its counter, missed it
for that reason and hung the phone until it restarted.

### The CPU's clock and what follows it (ngbench)

`device/ngbench/tests/clock.txt` set the MCU DPLL and bits 15-19 of the clock
register to stock values, to lower ones and to Pulse's (PULSE.md), and timed
the rest against timer 5, whose 32768 Hz does not depend on them [DEV]:

| MCU clock, MHz | Bits 15-19 | Timer 0, MHz | MCU clock / (bits + 1) |
| --- | --- | --- | --- |
| 104 | 2 | 34.67 | 34.67 |
| 104 | 3 (stock) | 26.00 | 26 |
| 104 | 4 | 20.80 | 20.8 |
| 104 | 5 | 17.33 | 17.33 |
| 78 | 3 | 19.50 | 19.5 |
| 117 | 3 | 29.25 | 29.25 |
| 130 | 3 | 32.50 | 32.5 |
| 130 | 4 | 26.00 | 26 |
| 136.5 | 3 | 34.12 | 34.125 |
| 143 | 4 | 28.60 | 28.6 |
| 147.33 | 4 | 29.47 | 29.47 |
| 149.5 | 4 | 29.90 | 29.9 |
| 156 | 4 | 31.20 | 31.2 |
| 156 | 5 | 26.00 | 26 |

- **Timers 0-4 and the peripheral bus run at the MCU's clock / (bits 15-19 +
  1).** They look like fixed 26 MHz only because the stock setting makes
  them so. An overclocked CPU makes the kernel's tick run fast unless the
  timer's reload or the divider changes too.
- The CPU's own clock is 26 MHz x M / D as decoded from the DPLL value, at
  every setting: a loop of 4 cycles took 4 cycles.
- Memory takes the same number of CPU cycles at every clock and divider:
  about 14.3 for an uncached SDRAM word, 21.2 and 47 for cache line fills
  from SDRAM and flash. So the clocks of SDRAM and flash follow the MCU's,
  and bits 15-19 are not the flash clock's divider, as was guessed here.
- Peripheral reads take the same ticks of the bus at dividers 4 to 6: timers
  8, on-chip RAM 9. At divider 3 it is one more, 9 and 10. The DPLL's
  register and some others vary, see the next section.
- After a write to the DPLL its lock bit came at once on none of the
  settings. The lock_* tests count the timer ticks lost over a write: if the
  CPU runs at 26 MHz until the lock [HYP], it takes 11 us at 26 MHz x 4,
  written again, and 20 to 28 us for Pulse's values, whose reference is
  divided by 3 or 4. The emulator runs at 26 MHz for 11 us or 24 us.

The phone ran every setting up to 156 MHz without a fault, for a few
milliseconds each with interrupts off; PULSE.md has longer runs.

### Every test at Pulse's clocks (ngbench)

All of `cpu.txt` to `cpu12.txt` and `periph.txt` ran on the phone at 78, 104,
130, 136.5, 143, 147.33, 149.5 and 156 MHz, with the bus's dividers in
`tests/speeds.txt` [DEV]. Each run was made at its clock with interrupts off,
at 104 MHz in between.

- **Instructions, the caches and SDRAM and flash take the same number of CPU
  cycles at every clock**: hits, misses, line fills, evictions of clean and
  dirty lines, the write buffer, cache and TLB operations. Nothing in the
  core or its memory has a time of its own, up to 156 MHz.
- A few cache tests differed by up to a third (`ifetch_24k`, `evict_dirty`,
  `str_after_fill`, `clean_all_8dirty`, `dset_axbyaz`). With the clocks in
  reverse order the difference stayed with the first runs, not with the
  clock, and `dset_axbyaz` run again took the same at every clock: what the
  caches held before decides.
- Peripheral accesses are the exception, as they go by the bus's ticks.

`tests/bus.txt` timed an access followed by 0 to 20 NOPs at dividers 3 to 6.
When the time goes up tells when the core goes on, and the time without NOPs
when the bus takes its next access:

| Access | The bus is taken for | The core goes on after |
| --- | --- | --- |
| Load, on-chip RAM | 9 ticks | 5 ticks + 8 CPU cycles |
| Store, on-chip RAM | 8 ticks | 4 ticks + 8 CPU cycles |
| Load, timers, clocks, GPIO (0x0C120000) | 8 ticks | 4 ticks + 8 CPU cycles |

At divider 3 the bus is taken for one tick more; the core goes on as before.
So the next access can follow 7 NOPs as soon as none at stock speed, and 15 at
156 MHz / 6.

The blocks above 0x0C130000, and the MDI, take a number of ticks that depends
on the divider:

| Ticks back to back | / 3 | / 4 | / 5 | / 6 |
| --- | --- | --- | --- | --- |
| DPLLs, interrupt groups, load | 15 | 12 or 13 | 12 | 11 |
| 0x0C115000 (MDI), load | 16 | 13 | 12 | 11 |
| 0x0C14B000 (chip revision), load | 12 | 10 or 11 | 10 | 10 |
| 0x0C150030, store | | 11 or 12 | 10 | 10 |

[HYP] A part of the access runs on another clock. At divider 4 the first two
of the "or" rows depend on when the DPLL last locked: with it at 26 MHz x 3 or x
4 both came, sometimes in the same test on another run; with Pulse's values,
which also divide, the DPLLs and the groups always took 12. The emulator takes
13, 11 and 12 with an undivided DPLL, which is what the phone does as it
starts, and 12, 11 and 11 with a divided one.

### CPU, round 11 (ngbench)

`cpu11.txt` and `cpu12.txt` [DEV]:

| What | Phone | Emulator |
| --- | --- | --- |
| MRC of c0, c1, c2, c3, c5, c6, c9, c13 | 1 cycle; 1 more right after an MRC to the same register | the same |
| D-TLB miss, page mapping | 50.2 cycles with the entry's invalidation | 50.0 |
| D-TLB miss, section | 48.1 | 48.0 |
| I-TLB miss, page mapping | 53.1 | 53.0 |
| D-TLB victim | moves on by one with each miss | the same |
| I-TLB victim | over eight misses 0x34, 08, 11, 25, 2E, 02, 0B, 1F: steps of 20 and 9 | by one then; explained and modelled since ("TLB replacement") |
| Unaligned LDR, LDM, STR, SWP, Thumb, with alignment checking off | words are taken from the aligned address and an LDR's or SWP's rotated | the same, all results |
| Flash without the D-cache | 28.4 cycles a word, 25.4 a halfword or byte; in sequence and by LDM no faster, so no bursts | the same (was 24 and 9) |
| SDRAM without the D-cache | 14.2 a word, 13.3 a halfword, 14 a byte | 14.2, 13.2, 13.2 |
| Fetches without the I-cache | an uncached read an instruction, and two more for each jump: the two instructions behind it were fetched | the same; a loop that changes between ARM and Thumb is 7 % too fast |

A call of a kernel routine in flash with both caches on takes 1.4 cycles
longer on the phone than in the emulator [OPEN].

`periph.txt`: writes to timers, the interrupt controller, the clock register,
the DMA setting and the latch at 0x0C150030, alone, with other instructions
and with a read behind them. All 21 match the emulator to 0.1 cycle: a
write takes two ticks less than a read of the same block, as assumed.

### TLB replacement (rounds 13 and 14)

`device/ngbench/tests/cpu13.txt` and `cpu14.txt` read the lockdown registers
(CP15 c10) between misses that were a known number of cycles apart [DEV].
Both TLBs follow one rule:

- A flush of the whole TLB (c8, c5 or c6 or c7, 0) sets the victim to the
  base. A write of the lockdown register sets it as written. Invalidating a
  single entry leaves it alone.
- Each miss replaces the victim's entry and moves the victim on by one.
  Between misses it stands still.
- Once a miss has taken entry 63, the victim is a free-running counter: it
  goes on by one every CPU cycle, from the base to 63 and round again, and a
  miss takes the entry it is at, without disturbing it. The next flush or
  write of the register ends that.

An MRC that follows such a miss and N NOPs reads base + (N + 2) mod
(64 - base):

| Base | N = 4 | 5 | 6 | 12 | 40 |
| --- | --- | --- | --- | --- | --- |
| 0 | 0x06 | 07 | 08 | 0E | 2A |
| 32 | 0x26 | 27 | 28 | 2E | 2A |
| 56 | 0x3E | 3F | 38 | 3E | 3A |

The steps of 20 and 9 in round 11 were time: the misses were 84 and 73
cycles apart, and 84 and 73 mod 64 are 20 and 9. [HYP] The D-TLB seemed to move by
one a miss because it had been flushed shortly before and had not reached
entry 63.

The emulator gives the same values in all of these, in the flush tests and
over misses 0 to 47 NOPs further apart (`ivict_sled`, `dvict_sled`). Where the
counter stands when a test begins depends on what ran before, so there
only the steps compare. [OPEN] In code that is not in the I-cache yet
(`ilock_*`, `dlock_*`) the misses come 84 and 73 cycles apart on the phone;
in the emulator the steps fit 79 and 64: line fills next to a TLB miss
cost a little less there. [HYP] A miss reads the counter at the end of its
page table walk; the tests only read the register.

### The D-cache's data (round 13)

The `dd_*` and `dma_*` tests of `cpu13.txt` store to cached lines and read the
same memory through an uncached alias, with DMA or after cache operations
[DEV]. The emulator gives the same data in every one:

- A store to a line in the cache stays there. Memory keeps the old words
  until the line is cleaned or replaced; then all 16 bytes are written, so
  words that something else changed in memory meanwhile are lost.
- Invalidating a dirty line without cleaning it loses the store.
- A load that hits returns the cache's copy even when a DMA channel has
  written the memory since (`dma_stale`). The new data appear once the line is
  invalidated.
- SWP to a cached line stays in the cache too, and SWP that misses fills the
  line.
- Code still in a dirty D-cache line is not seen by instruction fetches.

### Cache replacement again (rounds 13 and 14)

[OPEN] More is known now, but no rule fits everything, and the emulator keeps
round robin in each set for both caches.

- D-cache [DEV]: within one set, the way used last decides, and the victim is
  the other one, so it is close to LRU. But a hit counts only if the next
  cycle has no access to the D-cache: load A, then at once C, evicts A;
  with one NOP between them C evicts B. That is why A B A C missed three
  times a pass in round 10.
- A hit in another set directly before the miss changes the choice, and in
  some orders (X C, X X A C, C X X D) the result differs from run to run. The rules
  tried so far leave at least 20 of the 103 `dv_*` tests of `cpu14.txt`
  unexplained.
- I-cache [DEV]: the short patterns (`ic_*`) fit "the way other than that of
  the line fetched last, in whichever set". The long loops do not: with that
  rule a 32 KB loop costs 12.8 cycles more a line in the emulator and a 24 KB
  loop 15.3, against 16.3 and 14.1 on the phone and 17.1 and 16.3 with
  round robin.

## Registers found in the ROM, not read on a phone yet

Found by searching the 24 MB ROM for addresses in the peripheral window
(0x0C110000-0x0C15FFFF and the kernel's 0x5811xxxx-0x5815xxxx) and reading
the code around those the emulator did not know. Names come from the source
file names in ENOS's assertions. Everything here is [ROM] unless tagged; the
emulator keeps these words as storage, so that using them no longer stops it.

**GPRS cipher** (0x0C150B00, 16-bit words, `Hw_gprs.c`, flash 0x29CBFC):

| Word | Use |
| --- | --- |
| +00 | control: 8 selects algorithm 1, 0x10 algorithm 2 (GEA2, by the assertion's text; [HYP] 1 is GEA1), then 1 starts, 2 ends. Read: bit 2 set while busy, and before a run it must be clear ("Concurrency problem?") |
| +02, +04 | the 32-bit input, high half first |
| +06 | direction, 0 or 1 (1 is network to phone) |
| +08 to +0E | the 8 key bytes, two a word, first byte high |
| +10 | the key stream, 16 bits a read, high byte first, once bit 2 of +00 is clear; the code XORs it onto the data (3 to 1600 bytes) |

The driver writes 0x80 to +150036 before the set-up, 0x80 to +150034 before
the start and 0x80 to +150036 again at the end, so [HYP] bit 7 of that latch is
the block's clock or enable.

**Deep sleep** (ARM code at flash 0xAEF3C). ENOS first writes 3 to 0x0C120078
and 3 to 0x0C120074 ([HYP] a clear / set pair, like +18 / +14), loads the
TLB entries that the sleep code needs, then:

1. +120008 = 1, then 2; +120004 = 0x80; it gives up if +14 of any of the six
   interrupt banks is not 0.
2. +120008 = 4 and waits for bit 26 of +120020 to clear; +120008 = 0x408;
   clears bits 29, 25 and 20 of the clock control register (0x22100000 to
   +120018); +120004 = 0x408.
3. If bit 28 of +120020 is clear, a delay of 27 loops. +120004 = 4, and waits
   for bit 28.
4. Sets 0x22100000 again (+120014), waits for bit 26; +120008 = 0x80, waits
   for the MCU DPLL's lock; +120004 = 3 and waits for bit 27.

So +120004 asks for clocks, +120008 gives them up, and +120020 says which
run: bit 27 the DPLL's, bit 26 the one before it, bit 28 [HYP] the 26 MHz
oscillator. A running phone reads 0x3E103FF4 there, with all three set [DEV].
The loop runs once without sleeping, which fetches its code into the I-cache.

[ROM] Before that, ENOS asks how long it may sleep (flash 0xADD90 and
0xADE98): 0x0C150040 / 8 - 0x0C150038 / 8, times 25/32, in frame counter
ticks, with 0 in place of +150038 while group 2 bit 8 is pending;
with a difference of 7 or less it does not sleep. Nothing in the firmware
writes the two registers. They count TDMA frames [DEV: NEM-4, V4.03's ENOS
beside Linux]: +150038 / 8 goes up by 10 in 46 ms, and +150040 / 8 stood at 512,
so that more than 31 frames (0.14 s) were left in 94 % of 1200 looks and more
than 255 (1.2 s) in half of them. [HYP] It is the DSP's next time to listen for
calls. The emulator has +150040 at 512 frames and +150038 running up to it,
again and again, 2.36 s a round [HYP].

[ROM] Two bits of interrupt group 2 belong to this. Bit 7 comes when the frame
counter (+150116) reaches the compare value (+150118): its handler (0x514AE1F4)
runs the timers that are due and sets +150118 for the next. Bit 8 comes when the
radio's time reaches +150040: its handler (0x514AE270) sees to the timers that
may wait. There is no interrupt for each frame.

**The emulator** follows these steps. A clock given up by +120008 stops running
once nothing else holds it, +120020 says so, and with 0x22100000 cleared in
the clock control register the oscillator stops with the processor: timers 0 to 4
stand still, timer 5 and the frame counter go on, and an interrupt starts it all
again, the processor at 26 MHz until the DPLL has locked. A warning tells when
DMA, the SIM or a serial line is at work then, and when something uses the SDRAM.
Nokia's software sleeps this way in the emulator now, several times a second at rest
[EMU]. For that the emulated SIM had to allow its clock to be stopped (file
characteristics, bit 0 of byte 14): with a card that forbids it ENOS keeps the
clock and never sleeps deeply [ROM].

[ROM] Who may forbid it. ENOS's idle function (0x514AF3FC) gets the time it may
sleep, in 1/64 s, at most 5048, and returns how long it was. It asks two questions:

- 0x51528F74, any sleep: the count at 0x800CA1B0 is 0 (0x51528FD4 adds one,
  0x51529000 takes one away) and none of the idle loop's checks objects;
- 0x51528FAC, deep sleep: the count at 0x800CA1B4 is 0 (0x51529038 and
  0x51529060), bit 1 of 0x8007DA98 is set, and the time above is enough.

If both agree and more than one tick is left it goes into deep sleep (0x514AEE3C),
else into a light one (0x514AF16C): the SDRAM refreshes itself, and 0x02000000 to
+120018 and then +120014 stops the processor until an interrupt. For the deep one
timer 5 wakes it, at 512 counts a tick, as the other timers stand still; after it
timer 0 gets the time that went by. Everybody else has to correct their own.

Beside Linux, on a phone [DEV]: the first count was 0, bit 1 set and the second
count 1 all the time, so that one user stood in the way. It was the audio server: its
0x8000AF41 has a bit for each reason to keep the sound's path open (0x51658FF4 takes and
gives the count), and read 5, as while a sound plays [EMU]. [OPEN] What kept it open
there; in the emulator it is 0 again a second after a sound. Later, with nothing playing,
the second count was 0 on the same phone, so at rest nobody forbids it. In the emulator 0x800092F4, a
flag of the SIM's task at 0x5151370C, held the count at 1 instead as long as the
card's clock could not be stopped; on the phone that flag was 0.

The set-up also says how the TLBs pick a victim: it writes victim 61 to the
I-TLB lockdown register and 56 to the D-TLB's (leaving the base), then takes
the misses for its pages one by one. That only keeps the pages together if
every miss moves the victim on by one, as it does until a miss has taken
entry 63 ("TLB replacement").

**Others:**

| Register | Use |
| --- | --- |
| 0x0C14D000-0x0C14D010 | the trace port, `Hw_sti.c`: +02 command bits, +04 mode bits, +06 and +08 commands' 16-bit arguments, +0E and +10 read back |
| 0x0C150066, 0x0C150068 | `Hw_sti.c` writes 0x80 or 0x100 here together with the same value to group 5's words 0x0C15001E and 0x0C15001C |
| 0x0C15010E | `Hw_call_timer.c`: a divider, written as a tenth of a table value minus one, or the table value itself (below 16384); its start-up acknowledges bit 0 of interrupt group 2 (0x0C150100), [HYP] its interrupt |
| 0x0C150120 | `Hw_radio.c`, the FM radio's driver: 0 at start-up, then 0x1000 and 0x100 to the latch at +150034 |
| 0x0C15022C-0x0C150232 | a further port in ENOS's pin table (flash 0x2E6A90) |
| 0x0C14F002 | four 2-bit fields in a pin table (flash 0x30CDE8) |
| 0x0C150554-0x0C150588 | a second channel in each direction of the FBUS port: +554 and +57A send a byte (in bits 8-15), +556 and +57C receive one, +562 and +588 hold a receive queue's write (bits 4-7) and read (bits 0-3) pointers, +580 the bytes to send minus one |

`device/ngpeek/ranges/registers.txt` reads every one of these blocks on a
phone without touching the words whose reading changes something;
`gaps.txt` reads the space between them, where a read may restart the phone.
Neither has been run on a phone yet.

## Injected faults

What the emulator's faults (`src/core/fault.*`, USAGE.md, "Fault injection")
rest on, and what the stock firmware did with them. A fault changes only
what a part does; every outcome below is the firmware's own. [PAPER] marks
measurements on another chip. The data an interrupted erase or program
leaves is a fixed pseudo-random pattern, so that a run can be repeated.

| Fault | What is known | What is assumed |
| --- | --- | --- |
| `cbus ... low/high` | The bus, its devices and the lines shared are in the schematics [DOC] | [HYP] A held data line reads as zeros or ones and loses writes, and the phone's side still finishes its transfer, as it drives the clock |
| `flash ... lock` | A protected sector ends a program after about 1 us and an erase after about 100 us, unchanged [DS] | |
| `flash ... fail` | A cell that does not take the operation raises DQ5 after the longest time, 210 us for a word and 5 s for a sector, until a reset command [DS] | |
| `flash ... stuck`, `ram ...` | | [HYP] One cell alone; real wear is seldom so tidy |
| `load BIT RATE` | An ARM926EJ-S run below its voltage failed in loads and instruction fetches from memory only, always 1 to 0, at a bit position fixed for the chip, 1864 times in a million in the range of single faults, with the D-cache off [PAPER] | [HYP] The N-Gage's ARM915T fails the same way. No measurement links a voltage to a rate, so the bit and the rate are to be chosen |
| `glitch ...` | Skipped and changed instructions are what is reported for other processors | [HYP] That this processor can be made to do it, and how |
| `sim open`, `card open`, `key ...` | An open contact gives no answer; a key is a switch in the matrix | |
| `power cut`, `power cycle` | An interrupted program or erase leaves undefined data [DS] | [HYP] The data left, below; RAM all zeros after a power cycle |
| Battery below 2.8 V | The UEM's hardware switches off [DOC] | [HYP] At a raw reading of 90, and at once |

Sources: the flash's data sheet, Am29BDS643G
(https://dtsheet.com/model/776929); the undervolted ARM9, Barenghi et al.,
FDTC 2009 (https://barenghi.faculty.polimi.it/files/FDTC2009.pdf) and HOST
2010 (https://barenghi.faculty.polimi.it/files/HOST2010.pdf).

What the stock firmware did, each fault from power-on unless a time is
given [run]:

| Fault | Outcome |
| --- | --- |
| none | The time dialog by 35 s; still there at 115 s |
| `cbus uem low`, `high`, `cbus all low`, `high` | White screen without the logo, then the watchdog switches the phone off at 36.2 s |
| `cbus zocus low`, `high` | Restarts every 2.9 s with a white screen (see "Zocus current sensor") |
| `cbus uem low` at 48 s | The watchdog switches the phone off at 83.9 s, 36 s later |
| `sim open` | "Insert SIM card" |
| `card open`, from the start or at 48 s | Starts and runs normally without the card |
| `key 5 stuck` | Starts normally |
| `load 7 1864`, `load 7 10` | The start-up hangs; the watchdog switches the phone off at 36.2 s |
| `load 7 1` at 48 s | One restart; the screen is white at 77 s |
| `flash 1 fail 500000`, `flash 1 lock 500000` (the C: drive) | Four restarts, then the phone sets the watchdog to a short time itself and is off |
| `flash 0 fail 7F0000` (ENOS's settings) | Starts normally |
| `flash 1 stuck 500100 3 0`, `ram stuck` at A000100, A48F000 and A800000 | No visible effect in 58 to 77 s |
| `glitch 503245B4 1000 load 7` at 48 s | No visible effect |
| `power cut` at 29 s, and at 59 and 62 s in the erase of a C: sector, kept | The next start is normal |
| `power cycle` at 48 s | Starts again normally |
| `--adc 12 90` | Off at once |

One run each: another bit, address or time can end otherwise.

Not modelled, so do not take a run for an answer: the link from a voltage to
errors, heat and lasting damage, short circuits and a supply that collapses, a
failing 32 kHz clock.

## Battery model

`run --battery` (src/core/battery.c, USAGE.md, "Battery") replaces the fixed
battery reading with a model of a Nokia BL-5C. What it rests on:

| What | Value | From |
| --- | --- | --- |
| Capacity | 1020 mAh | [DOC] Nokia's [RM-305 service manual](https://www.manualslib.com/manual/1330550/Nokia-Rm-305.html?page=101); the [RM-291's](https://www.manualslib.com/manual/2476544/Nokia-Rm-291.html?page=186) says 970, and the first N-Gage was [sold with 850](https://www.gsmarena.com/nokia_n_gage-390.php) |
| Full | 4.2 V | [DOC] NEM-4 and RM-305 service manuals |
| Resistance | 140 mOhm | [DOC] 130-150 mOhm at 0-45 C, RM-305 and RM-291. [HYP] the part of the drop that follows the current at once |
| Voltage without a load, by charge | -1.031 e^(-35x) + 3.685 + 0.2156x - 0.1178x^2 + 0.3201x^3 | Measured on another cell, see below |
| Slow part of the drop | 47 mOhm with 33 s and 50 mOhm with 223 s, more below 10 % | The same cell, times 850 / capacity [HYP] |
| Current | 5 mA idle, 25 FM radio, 80 MP3, 350 in a 2 W call | [DOC] NEM-4 troubleshooting, page 6-6, at 3.6 V |
| Current, processor busy | 120 mA | [DEV] the current sensor with ngbench running |
| Current in Linux | 48 mA at rest without the light, 74 with the processor busy; the light 150 more | [DEV] the current sensor, with a SIM card in a network. Switching the Bluetooth module off saves nothing, the display 2 mA |
| The light's levels (UEM 0x2F) | 15: 196 mA in all, 12: 174, 10: 164, 8: 144 | [DEV] the same |
| Switch-off | below 2.8 V by the UEM, 3.4 V by the software | [DOC] NEM-4 baseband, page 7-8 |

No discharge curve of a BL-5C was found. The curve is that of ten TCL
PL-383562 cells, 850 mAh, from
[Chen and Rincon-Mora](https://rincon-mora.gatech.edu/publicat/jrnls/tec05_batt_mdl.pdf)
(IEEE Trans. Energy Conversion 21, 2006, equations 2 to 7), who give it to
within 30 mV from 10 to 100 % at room temperature; below 10 % the cells
differed more. They charged to 4.1 V. Followed on to x = 1.095 the curve
reaches 4.2 V, so x is 1.095 times the charge here [HYP].

A check that does not use the label's energy: emptied at 0.2 C (204 mA) to
3.0 V, the model gives 1004 mAh and 3.82 Wh. The label says 3.8 Wh.

`load auto` adds up what the phone does:

| Part | Current | From |
|---|---|---|
| the processor works | 74 mA | [DEV] NEM-4 under PhantomOS, light off |
| it waits, or is in light sleep | 44 mA | [DEV] medians of 42 to 48 mA; light sleep makes no difference that can be seen |
| deep sleep | 5 mA | [DOC] the service manual's idle phone; [HYP] that this is deep sleep alone |
| the light at level 15, 12, 10, 8 | 148, 126, 116, 96 mA more | [DEV] the table above; [HYP] in between and below in proportion |

The first three count for the share of the time spent so. Deep sleep has not
been measured on its own; at rest under PhantomOS with it a phone took 25 mA in the median, and 41
without [DEV: NEM-4], more than the model says. Radio, sound, card and Bluetooth are not told apart: what
they took at rest is in the 44 mA, a call takes more than the model says.

The phone reads the result as raw = (mV - 2562) / 2.6278 on UEM channel 12
and, from the current sensor, 0x95 = 0x8F x (mA / 2200 + 0.5), ENOS's own
conversions turned round, with the defaults that ENOS uses without a phone's
calibration.

What the stock firmware (V4.03) does with it [run]:

| Battery | Result |
| --- | --- |
| 100, 60, 30, 15 % at 100 mA (4179, 3847, 3735, 3696 mV) | 7, 7, 3, 2 bars |
| 8, 5, 4 % at 100 mA (3629, 3505, 3423 mV) | 1 bar |
| 3 % at 100 mA (3.35 V) at the start | Off 3.5 s after power-on |
| 5 % at 350 mA, at the home screen | Passes 3.40 V at about 71 s; the firmware stops feeding the watchdog and the phone is off at 103 s, at 3.37 V |
| 9 % at 350 mA, 6 times as fast | The same: 3.40 V at about 79 s, off at 96.5 s |
| 50 % at 350 mA, 60 times as fast | Outruns the firmware: the UEM switches off below 2.8 V |

A charge changed while the phone runs shows late [run, ROM]: ENOS keeps an
estimate of what is left at 0x800229EC (9300 at 100 %, 1266 at 20 %), from
which it makes the bars (0x800229EC + 0x22, 0 to 7; 0x515C4E40), and corrects
it from the voltage in small steps. From 20 to 100 % at 60 s, 2 bars became 7
about three minutes later. From 100 to 20 % the estimate fell to about 6800
within four minutes and stayed there, with 7 bars still 16 minutes after the
change. After a power cycle the bars are right at once.

So the firmware's own limit is where the manual puts it, near 3.4 V. With the
clock's Time question still open (it is asked at each start without a set
clock) the firmware did not switch off, and the UEM did, at 2.8 V.

Not modelled: temperature, age, self-discharge, the protection circuit, the
dip while the regulators start, and the UEM's 3.1 V for a battery put in.

## Charging

`--battery "charger on"` plugs a charger into the emulated phone. The emulator
has the charger, the UEM's charge switch and the current sensor; when to
charge and how is the phone's own firmware. The charger is the original one,
5.7 V and 800 mA (owner's figures, from the charger), and can be set to others.

What the phone does with a charger:

| What | Value | From |
| --- | --- | --- |
| Accepted | 5.3-9.5 V and 200-900 mA, else NOT CHARGING | [DOC] NEM-4 troubleshooting. The firmware wants 5250-9550 mV, then 170-930 mA with the switch closed for 150 ms, and tries three times [ROM: 0x515C39A0, 0x515C3A3C] |
| Charger present | UEM 0x1F bit 3; 0x15 bit 4 when one comes or goes | [ROM: 0x515B7DB4, 0x515C42C1] |
| Charge switch | UEM 0x0D: bit 3 runs it, bit 1 holds it open, bit 0 makes 1 pulse a second instead of 32 | [ROM], its names for them |
| Pulse | UEM 0x0E, of 256; at 1 a second the switch is closed for that long, at 32 it is open | [ROM: 0x515C1F78, 0x515C2412]; the 32 a second then read as they have to for the current check to pass [run] |
| Pulse begins | UEM 0x15 bit 5, once a second | [ROM: 0x515C2E79] |
| Power key pressed (not charging, the same register) | UEM 0x15 bit 9 | [ROM: ekeyb.dll, 0x50419248; the bootstrap clears it too] |
| UEM interrupt | group 2 bit 15; 0x15 and 0x05 pending, a 1 clears; 0x16 and 0x06 mask | [ROM: 0x515B6F54, register table 0x516E52D0] |
| Voltages | up to 4100, 4150 or 4195 mV; 4000 mV when the current is not known or high | [ROM: 0x51681BC0, 0x51681B78, 0x515C2AAC] |

The current sensor measures for it. ENOS writes a length L to the low byte
of 0x8D, clears and sets bit 2 of 0x85, and gets an interrupt (0x81 bit 6,
masked by 0x82, interrupt controller source 46) when the result is in 0x8E:

```text
mA = 1100 x (0x8E - 0x7FFF) / (0x8F x (L + 1))
```

with 50 ms for each of the L + 1 steps [ROM: 0x51653CA4, 0x51653F24]. A step
adds twice 0x95 less 0x8F, so that both of ENOS's formulas give the same. The
phone's registers above fit [DEV]: (0x8B64 - 0x7FFF) / 20 steps is a sample of
791.4, in the middle of the 786 to 796 it read, and the 0x13 in 0x8D's high
byte is the length for 20. A running phone has source 46 enabled, too (0x00114000,
see the interrupt controller). [HYP] Measurements follow one another; [OPEN]
why the phone's result stood still while ngbench ran.

What the stock firmware does [run], with the original charger unless said
otherwise:

| Battery | Result |
| --- | --- |
| 49 %, 5 times as fast | 800 mA without a break to about 85 %; from 4.2 V on ever fewer pulses; the last at 98.8 %, after 59 minutes of the battery's time. Then the charge falls slowly, at the phone's own current |
| 3 %, plugged in before the start | Charges from the start on |
| 30 % | The battery bars run up and down |
| Charger of 4.5 V, or of 1500 mA | Turned away: no current |
| Unplugged | The current ends |
| 59 %, the sensor silent (`cbus zocus low` at 60 s) | Charges to 4.0 V, 78 %, and holds it there |

The last line is a finding about real phones [HYP]: ENOS takes a sensor
that sends no interrupt for broken (0x515C6324) and then keeps to the 4.0 V. So a
phone that starts, but charges only to about three quarters, can have a
defective sensor or line to it.

Assumed [HYP]: 0.4 Ohm between charger and battery, which only matters for a
charger hardly above the battery's voltage; a charger holds its voltage up to
its current limit; a cell takes 5 % more than full before nothing changes any
more. The peaks of the pulses, up to 4.27 V, come from the battery model's
resistance.

Not modelled: the UEM's own limits for the battery's voltage (0x0D bit 2 with
0x24 bit 12; their levels are not known), its start-up charging of an empty
battery while the phone is off, starting the phone by plugging in the
charger, and heat.

## Audio DSP flash image

`E403A400H450.USB` (1,506,378 bytes), MD5
`fdc81bed746245621f1e4cb677aac589`, named by NEM_4.ini's `AdspFile`; not part
of the MCU files. What it shows [IMG]:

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
  0x004675) only yields the byte this way. 96h (not paired) and 9Fh
  (paired with the instruction before) control the next instruction, both
  of them where that is a pair: the MP3 decoder's `XCC TC1 & !TC2; ADD T1,
  T2 || SFTS AC0, T1` (0x031D91) reads the song's numbers wrong if only
  the ADD is.
- In a pair the second instruction reads the registers as they were
  before the first wrote them (`MOV #1, AR3 || ADD AR3, AR2` at 0x03FC4F).
  AADD, AMOV and ASUB are the exception: they are done in the address
  phase, before the other reads its operands. `ASUB #40h, AR4 || PSH AR3,
  AR4` (0x033A88) in the MP3 decoder's synthesis filter must push the new
  AR4: with it the filter's output is the MP3 standard's formula to the
  last bit or so, with the old one a jump comes every 32 samples.
- A write to BRC1 also loads BRS1 [SPRU371F 2.9.2]: the firmware sets
  BRC1 once for a nested loop that runs many times.
- The parallel-enable bit is in the second instruction of a pair
  (`CALL P24 || MOV k4, dst`, 606 times: CALL has no such bit).
- TI's opcode table (SPRU374G Table 6-1) has `MOV XAsrc, dbl(Lmem)` at
  `ED ... XSSS 0101`; the image uses `EB ... XSSS 0101` (about 3,900 times,
  with XAR0-3, XSP and XSSP numbers), so RETA's store is `EB ... xxxx 0100`.
  tools/c55x_optable.py applies the correction.
- NOP_16 is in SPRU374G's text but not in Table 6-1: it is 5Eh 80h, the
  filler before aligned routines (`48 04 | 5E 80 21`: RET, then NOP_16 ||
  NOP).
- Soft-dual pairs. SPRU374G 2.4 describes two memory instructions in
  parallel, both with dual AR indirect operands, but neither its text nor
  Table 6-1 gives the opcode. The image has it in many places, most of
  them in the MP3 decoder: `10001hhh XXXMMMYY YMMMllll`, the second
  instruction's opcode byte, what follows the first's AAAAAAAI byte, then
  what follows the second's. The first's opcode byte is 1hhhllll, its
  operand XXXMMM, the second's YYYMMM, coded as Xmem and Ymem are.
  `8D 49 8F DF 15 05` (0x45301C, shifting a buffer by a byte) is
  `MOV uns(*AR2-), AC1 || MOV uns(*AR3), AC0`; a butterfly at 0x03220D
  has `8E 5D FD EB A2 38`, `SUB dbl(*AR2(T0)), AC2 || MOV AC3,
  dbl(*AR3(T0))`.
- With 1xh as the second opcode byte the same form pairs a memory
  instruction with AADD, AMOV or ASUB: `10001hhh AAAAAAAI FDDDllll
  0001oooo`, the memory instruction's remaining bytes, then PPPPPPPP (or
  FSSSxxxx); oooo is what opcode 14h has in its third byte. Any single
  data memory operand goes, CDP's too: `8E 2B CD 1C 28 3E` is `MOV
  dbl(*AR1(T0)), AC2 || AADD #3Eh, AR4`.
- In the dual multiplies (82h-85h) Table 6-1 writes the uns() bits as uu
  and both accumulators as DDDD. The 32 x 32-bit multiplies at 0x02106E
  only work if the first u is Xmem's and Ymem's, the second Cmem's, and
  the first DD the accumulator of Xmem's product. In 86h the first u is
  Xmem's, the second Ymem's (0x021007).
- MPYMU multiplies two unsigned numbers: the 32-bit multiply at 0x01F78E
  needs that for its low words, though SPRU374G says "sign extended to 17
  bits" there too.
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

- The port's set-up by euart1.pdd [ROM: 0x510E8674, 0x510E876C,
  0x510E8A1C]: 0x0C150510 = 3, +512 = 0410h, +510 = 8, +516 = 0; then
  +560 = 7, a reset of the queues, +560 = 0 and +53C = 2 (+53A = 2 when it
  closes); for the rate +52C = 1Bh, +510 = 4, +518 = 7, +516 = 0. Bit 4 of
  0x0C14F008 is set to receive and clear while the phone sends. Without
  these a phone hears nothing from the DSP; with them its first frame comes
  0.2 s after the start, then again every 150 ms, and after six of them
  message 4, acknowledged or not. Each begins with 55h 55h there [DEV].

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

## Cellular DSP

The DSP of the phone's radio lies inside the UPP_WD2 chip next to the
ARM9. Its program is part of the MCU file. All of this was read from that
program (V4.03) and checked by running it, unless it is
tagged otherwise.

**Core** [IMG]: the first revision of TI's C55x. Its instructions are those
of SPRU374; registers, interrupts and reset are described in US patent
6,658,578, which differs from TI's later manuals:

- AR0 to AR5 share one page register (MDP05, address 2Ch), AR6 and AR7
  another (MDP67, 2Dh); there are no extended auxiliary registers.
- The status registers lie at 06h, 07h, 4Bh and 37h, with their bits in
  other places than later (table in `src/core/c55x.c`).
- An interrupt pushes the return address only. The handlers save the status
  registers themselves.
- Two block repeats may end at the same instruction, and a block repeat may
  end with a repeated instruction; the program does both.

Its clock is not known; the emulator takes 117 MHz [HYP].

**Memory**, in bytes as the DSP sees it:

| DSP address | What |
| --- | --- |
| 0x0000C0-0x01BFFF | on-chip RAM |
| 0x00C000-0x00FFFF | the memory shared with the ARM9 (MDI), there at 0x0C100000 |
| 0x800000-0x85FFFF | 384 KB SRAM, for the ARM9 at 0x0C010000 |
| 0x860000-0xBFFFFF | the phone's SDRAM: byte 0x800000 + X is 0x0A000000 + X for the ARM9. ENOS puts the samples of ring tones there (0x0A061000) |
| 0xC00000 on | the flash; its program is at flash 0xA000-0x5F130 |

**Start** [ROM]: ENOS copies the interrupt vectors and a loader to the
SRAM, clears the mailboxes, writes 1 to 0x0C150002 and gives the DSP 200 ms.

That word reads 0x0343 on a phone with Symbian [DEV], though ENOS wrote 0x40,
2 and last 1 [ROM]. 0x0C150004 clears its bits: 1 there gives 0x0342, 0x300
gives 0x0042, but bit 1 stays set [DEV]. ENOS has a function that writes 1
there (0x515BFAD8) and never calls it [ROM].

**Stop, clock and memory**, measured from Symbian on a NEM-4 [DEV]:

- While the DSP runs it mostly sleeps: its DPLL at 0x0C148000 reads 0x2492
  (not locked), +120000 0x0001267F, and its memory 0xFFFF; what is written
  there is lost. In 65 s of polling at the menu and at start-up it was never
  seen awake; once, just after a restart, 0x3493 and 0x0101367F were read.
- Stopped, its DPLL reads 0x2C02 and bit 29 of +120020 goes off. 0x1000 to
  +120004 then sets bit 12 of +120000 and bit 29 of +120020: the DSP's clock
  is off, and the DPLL does not lock. 0x1000 to +120008 clears both.
  0x2492 to the DPLL then locks: 0x2493.
- Its memory still reads 0xFFFF then. After 0x2A to 0x0C14B004 it keeps what
  is written. ENOS writes that before it copies the loader (0x514C1C30), and
  0x500 when it has. The DSP has that register, too, as its port 5802h: its
  loader writes 0x5911 while it clears the memory and copies the program from
  the flash, and 0x5980 then [IMG]. Symbian leaves 0x5980 there.
- Without the clock the copied loader does not arrive. ENOS sets the clock
  after it has copied, which does for the DSP after power-on, but not for a
  stopped one.
- With its clock on, the loader copied as ENOS does it, the mailboxes cleared,
  0x500 in 0x0C14B004 and the start bit set again, the DSP starts: it changes
  0x0C14B004 to 0x5911 and 0x5980, sends its first message, takes ENOS's
  answer and sleeps.
- A Symbian whose DSP is stopped restarts the phone after a while.

An ENOS that starts a second time, as beside Linux, finds the DSP running and
does not start it again: it waits for device 0x7C and restarts the phone with
reason 24 (0x514C1138, called from 0x515C02B4) [DEV]. PhantomOS stops the DSP
first and gives it its clock. The loader then runs. In
its first versions it stopped at its first read from the flash [DEV]: PhantomOS
had stuck the DMA controller (see "Addresses" there).

[ROM] Its clocks: ENOS writes 0x1000 to +120008 and sets the DPLL at 0x0C148000
to 9 x 26 MHz (0x514C1DFC), and before it starts the DSP writes 0x40 and 0x20
to +120004, waits for bit 26 of +120020 and writes 0x10 (0x514C138C).

**The state ENOS starts in** [ROM]: Symbian's variant gives it (method +0xD0),
ENOS turns 0 into 1, 1 and 2 into 3 (0x514C235C) and keeps the result at
0x0C004206. After a restart (bit 2 or 3 of 0x0C150000) it compares the two,
and switches the phone off when they differ (0x514C2424). A phone with Symbian
has 1 there [DEV].

ENOS restarts the phone through 0x514C1138 with a reason in r0 and switches it
off through 0x514C214C or, asked by a message (resource 0x15, byte 9 of the
message 5: off, 6: restart), through 0x514C64F4, which ends in deep sleep with
one interrupt left on (0x514AF630) [ROM].
The loader (entry 0x820101) copies the rest from the flash with the table at
DSP word 0x60EDE4.

**I/O ports**:

| Port | What |
| --- | --- |
| 802Bh, 802Ch, 805Dh | interrupt controller, bank 0: disable, enable, status (writing 1 clears). The same for banks 1 to 3 at 8031h, 8032h, 8082h; 8033h, 8034h, 8083h; 8035h, 8036h, 8084h. Which CPU interrupt a source raises is in the table `route` of `src/core/cdsp.c` |
| 8072h, 8073h | TDMA timer in quarter bits, and its last value (4999) |
| 8061h-806Ah, 8074h | its compare registers, bank 3 bits 0 to 9 and 10 |
| 805Bh | where a receive window starts, armed by 8037h bit 0 |
| 8059h, 805Ah | where a transmission starts and ends, armed by 8037h bit 2 |
| 8180h-8184h | the Fire code of the control channels (45.003 4.1.2): 1106h makes the parity of 184 bits, 1205h checks 224 and finds a burst of up to 12 wrong bits |
| 821Bh, 821Ch | audio in and out: five samples each 125 us, 40 kHz |
| 8381h, 8382h | the radio chip's registers over its serial bus: number and write bit, value |
| 8388h | the receiver's channel, in the form register 8 of the radio chip has it, written once a frame |
| 8485h, 8488h | modulator: control (bit 10 empties the queue and reads as 0 again: the program writes back what it read while it fills the queue), samples with I in the upper byte and Q in the lower, four a bit |
| 8494h, 8495h, 849Fh | program memory of the sequencers (below) and its address |
| 84A6h, 84A7h | starts and stops them; the code of their last event |
| 848Ah | received samples, I and Q in turn, two pairs a bit, 16 pairs an interrupt |
| 8490h, 8491h, 8493h | serial bus to the UEM |

**Sequencers**: two small programs, one to receive (from word 0) and one to
send (from word 40h), set the radio chip up and time a burst to a cycle of
13 MHz. An instruction has 32 bits, the lower five say what it does: 07h
jump, 0Bh wait so many cycles, 1Eh a word on the serial bus, 1Fh an "out"
instruction. Bits 16 to 31 of the latter: 20h and 40h set and clear control
lines (line 2 is on while the phone sends), 60h end, 80h an event for the
DSP, E0h and 100h wait for the start and the end of a transmission, 120h the
next half of the power ramp [HYP], 160h wait for the receive window, 180h
wait until the DSP has the samples it wants.

**Radio chip**: register 8 is the synthesizer's divider (upper 9 bits times
64 plus the lower 7), in steps of 100 kHz of the carrier in the 900 MHz band
and 200 kHz in the 1800 MHz band. Register 0Dh bits 14 and 15 choose the
band, bits 8 to 11 the receiver's gain in steps of 6 dB from 6 on, and bit 7
takes 30 dB away; the program counts on 66 to 150 dB (table at DSP word
881Eh). The transmitted waveform turns the other way round than on the air:
to the right for two equal bits.

**Messages with ENOS**. Two rings of words in the MDI memory carry PhoNet
frames; `src/core/asic.c` describes them. ENOS waits at its start for PhoNet
device 0x7C, the DSP, and restarts the phone when it does not come [ROM].

Link check [ROM]: ENOS's MDI receive task (0x514C4970) counts its wake-ups.
A supervisor (0x514C4C74, run from 0x514C6738) looks at that count now and
then: when the DSP has been quiet it sends it resource 0xDA, message 0, and
when the DSP is still quiet at the next look it resets the phone with reason
9 (0x514C4C9A).

Sound, resource 0xF3, message 0x29 [IMG, EMU]: sub-block 0 is a tone. Bytes
10-11 of the frame are flags, 00E1h when it starts and 00E0h when it ends,
bytes 14-17 its two frequencies in quarter hertz (key 5: 14E0h and 0C08h, 4 x
1336 and 4 x 770 Hz). Sub-block 1 comes when a sound starts and when its
volume changes: bytes 12-13 follow the profile's ringing volume (level 3: 02
04, 4: 03 06, 5: 04 08, 7: 06 0A), and bytes 14-15 are 00 03 while a call is
answered. The volume itself is set in the UEM, behind the DSP.

Samples (ring tones, digital sounds), resource 0xE8 [EMU]: Symbian's
SoundDevice.mda builds its requests with isimsg.dll (0x503542D2-0x50354928).
0x20 opens the stream; it carries a length and the physical addresses of two
buffers in SDRAM. 0x23 starts it, 0x26 (from the DSP) asks for samples and says
in its last byte for which buffer, 0x27 answers with the count, 0x28 stops and
0x2A closes it. 0x22 and 0x25 from the DSP make the phone close it. The samples
are 16-bit little-endian at 16000 Hz.

What ENOS's layer 1 (Ph_ctrl.c and its helpers) asks of the DSP and
takes back, as far as it is known [EMU: worked out with ENOS and a simple
substitute for the DSP]; ids are PhoNet resource 0xF0 message ids, payload
bytes counted from the first byte after the id:

- F0/0x56 from ENOS: synchronise to a carrier; payload bytes 2-3 the
  ARFCN. ENOS sends it at start-up for the carrier it tries first,
  ARFCN 0 when it has no stored list. The DSP answers once with
  F0/0x86, payload 0x80 (taken as its start-up indication, handler
  0x515DD544), and, after the next synchronisation burst, with a
  frame message (F0/0x80) of sub-type 0x40: byte 2 bit 0 set for a
  failure, 3-5 the frame number, 6-7 the ARFCN (it must be the one
  asked for), 10-13 the SCH information (BSIC, T1, T2, T3'), which
  ENOS decodes at 0x515E1DEC. Bytes 1, 8 and 9 are not read.
- F0/0x57 from ENOS: scan whole bands for carriers, when the cell found
  is not of the SIM's home network. Payload byte 0 the bands, bit 0
  GSM 900, 1 GSM 1800, 2 GSM 1900 (0x515D1FB0; the bits' bands
  [HYP] from the most carriers ENOS keeps of each, 30, 40 and 40, as
  45.008 6.2 has them, 0x515E3F24). The DSP answers with F0/0x8B: from
  byte 2 on 40 entries of 4 bytes, strongest first [HYP], the ARFCN
  in 0-1, 2 not read, 3 the signed level in dBm; ENOS stops at one
  below -104 (0x515E3D8C). How long a DSP takes is not known. That
  the scan wants this answer was pointed out by Project ITERUM
  (RazvanG).
- F0/0x02 from ENOS: the serving cell's set-up, sent when it starts to
  camp and whenever it changes the cell's configuration. Payload
  byte 1 is the BSIC it took from the SCH information; byte 12 bit
  6 is a toggle that flips with every set-up (0x515D1CFC). ENOS
  waits for F0/0x89 whose payload byte 0 bit 0 is that toggle.
- Frame messages of sub-type 0x50 carry broadcast (BCCH) blocks and
  0x60 paging and access-grant (CCCH) blocks: byte 1 the BSIC, 2
  bit 0 a failed decode, 3-5 the block's first frame number, 6-7 the
  ARFCN, 8-9 not read, 10-32 the 23-byte block as sent on the air
  (pseudo-length, protocol discriminator, message type, body).
  0x515DCC0C passes broadcast blocks to RR's decoder.
- F0/0x1F from ENOS, before an access and with each set-up of a channel:
  byte 0 the timing advance, valid with byte 1 bit 0; bytes 2-9 the
  transmit power levels, 0xFF for none, valid with byte 1 bit 2
  ([HYP] one for each timeslot). Before an access byte 2 is the
  cell's limit from its system information.
- F0/0x0C from ENOS: send an access burst; byte 1 is 0 for the first, 1
  for a retry, byte 2 the access value, byte 3 the random number of
  slots to wait, on top of a fixed 0x36 or 0x66. ENOS then waits
  for F0/0x84 (0x514C965C): byte
  0 the access value sent, 1-3 the burst's frame number. Layer 1
  passes them to RR as the request reference (0x515DC5B4), and RR
  keeps it only if the value's fixed bits are the cause it asked for.
- An immediate assignment answering the reference (on a 0x60 block) puts
  ENOS on the assigned channel: F0/0x1F, F0/0x3E and an F0/0x02 whose
  payload byte 8, the downlink block sub-type, is 0x80 (0x60 when
  idle). Blocks of sub-type 0x80 carry its downlink LAPDm frames to
  Lapdm.c. For every uplink block the DSP sends F0/0x86, byte 0 the
  sub-type (0x80); ENOS answers with F0/0x1B (0x515D1168): byte 1 the
  sub-type, 4-26 the uplink LAPDm frame, a fill frame when it has
  nothing to send. (The start-up indication is this same message.)
- F0/0xA0 to ENOS: the serving cell's measurements (Ph_ctrl.c's
  0x514CE070 passes it to Ph_mdh.c, 0x515CE610). Bytes 2 and 3 are
  signed received levels in dBm (-128: none), averaged over the last
  five reports; Cs.c reads the average of byte 3 as the cell's level
  (+111 for RXLEV) and Cs_net.c turns it into the signal bars, which
  it reports to the user interface only while registered (0x515FBCA8).
  The field test display shows byte 5 bits 0-2 ([HYP] the quality,
  RXQUAL). Bytes 0, 1, 4 and 6-7 are not understood.

The packet data channel (GPRS) uses these too [EMU, except as noted]:

- An access value 0x7X asks for it (one-phase access). The immediate
  assignment is as on the air; ENOS then sends F0/0x02 with payload
  byte 8 0x91, and with 0x60 again when it leaves the channel.
- Downlink blocks are F0/0x80: byte 0 0x90 plus the coding scheme (1-4),
  1 the BSIC, 2 bit 0 a failed decode and bits 1-3 the timeslot
  counted from the first one assigned, 3-5 the frame number after
  the block, 10 on the block with its MAC header. Control blocks go
  to PhoNet object 0x03 as the rest of layer 1 does, data blocks to
  object 0x25, RLC's (0x514AF758).
- F0/0x82 to object 0x25: a downlink flow starts; byte 5 bits 0-2 the
  timeslot, counted as above. RLC drops data blocks before it
  (0x5155F0CC and on). [HYP] that the DSP sends it with the first
  block.
- F0/0x81 to object 0x25: the next uplink block is the phone's; byte 0
  0x91, 5 [HYP] the timeslot. ENOS answers with resource 0xFD, id
  0x01: byte 1 0x90 plus the coding scheme, 2 on the RLC data block.
- F0/0x24 from ENOS: a downlink block polled it, and it wants the
  channel's quality for its acknowledgement. The DSP answers with
  F0/0x82 to object 0x03 (0x515E7288): byte 0 bit 7 clear, bits 4-6
  RXQUAL, 1 bits 0-5 SIGN_VAR, 2 the level in dBm, 3 which timeslots
  have an interference level (bit 7 slot 0), 4-11 those levels.
- F0/0x1B from ENOS with sub-type 0x91: the answer to a poll; bytes 2-3
  the low half of the frame number it is to be sent at.

On the way to a traffic channel (a call):

- The assignment command brings F0/0x1F, F0/0x3E and an F0/0x02 with
  payload byte 8 0xC1. ENOS then sends its LAPDm frames for the
  channel's FACCH in F0/0x1B with sub-type 0xB0, without being asked,
  and takes the network's in frame messages (F0/0x80) of that
  sub-type.

## Bluetooth module

The link as a phone's module drives it [DEV: a NEM-4 with V4.03, Linux'
mach-ngage/bt.c, 2026-12-27; ROM: btldd.ldd waits the same times]. Registers are
those of serial bus device 5:

| Step | What the module does |
| --- | --- |
| Reset | register 6 = 0, then 1: 2.4 s later the status is 008Ch, reset over and awake, with reason 8 in register 9 |
| Permission | after 8000h to register 10 it sends header 0208h, which allows all messages up to 520 bytes. It gives no answer to a question 8000h + n after that: the data follows at once, then C000h + n, which it confirms with 4000h + n |
| Status, register 6 | bits 2 and 3 awake, 4 message, 5 going to sleep, 6 header, 7 reset over, 8 waking |
| Sleep | with page or inquiry scan on it wakes every 1.28 s: 0100h, 9 ms later 010Ch, then 0024h, and 0000h asleep. It goes on only when the phone has read the status again at 0100h (Symbian after 9 ms) and at 0024h (after 1 ms); a driver that reads once does not hear from it again. Writing 0 and then 2 to register 6 wakes it |
| ACL data | Read_Buffer_Size says four buffers of 512 bytes. Once, with four packets on their way, it fell silent for good; with two at most, 100 KB each way went through [HYP: that the fourth was the cause] |
| A call to a computer | the other side becomes the master first (Role_Change), then Connection_Complete comes. A Read_Remote_Supported_Features at once after that gets status 0Ch, "command disallowed", more often than not; asked again 0.1 s later it works. Linux hangs up when that command fails, so few calls arrived [DEV, 2026-12-30] |
| Stuck | after some connections that were closed within milliseconds the module takes a Create_Connection and never says how it ended, nor that the time for it is over (5.12 s). From then on each Create_Connection gets status 1Fh, "unspecified error", until the module reports a hardware error by itself or is reset [DEV, the same day] |

The LRB-2 module (N430) runs its own firmware, block 0x25 of the MCU file.
`ngage-emu btfw nem440.3c1` runs it on an ARM core of its own (btcpu.c);
`--io` logs every register access, `--break ADDR` stops at an address,
`--peek ADDR` prints memory at the stop, `--format` gives it formatted
EEPROM blocks (below). What the firmware shows of the module [IMG]:

| Part | What the code shows |
| --- | --- |
| Memory | flash from 0, RAM 0x40000-0x47FFF; the start-up code copies its data from 0x3551C to 0x40040-0x408C8, clears up to 0x46FA0 and fills its stacks at 0x46F50-0x46FA0 with AAAAAAAA |
| Boot block | flash 0x0000-0x7FFF is not in the MCU file: [HYP] the module's boot block. The firmware's own vectors branch to 0x40000 + 4 (n - 1), where it copies its vector table (ldr pc, with IRQ at 0x34CA8 and FIQ at 0x34DF4) |
| Flash | the firmware tells its part by its signature: AMD unlock cycles with 90h, expecting 0020h/00A3h, then 98h expecting 0020h/882Bh, its ST part. The assert handler (0xA3E4) writes "ASSERT failed", the expression, file and line and calls the fatal-error routine (0xEFE0), which writes the code to RAM 0x46FC9, writes 20h to 0x60500 and loops at 0xF000 [HYP: until the module's watchdog restarts it] |
| EEPROM emulation | two 8 KB blocks at flash 0x4000 and 0x6000, inside the boot block area, so not in Nokia's files. Block header: +00h F0F0h, +02h state, +04h 0001h, +0Ch erase count (32 bits), +10h, +12h, +14h (32 bits), +18h 0001h in the block in use. The state word loses one bit per step (A05C finds the highest clear bit): FFFEh formatted, FFF8h in use, FFF0h and FFD0h two steps of moving to the other block (the signatures at 0x34EF4). Formatting a block (0xA120) clears bit 6, erases, writes F0F0h, counts the erase and clears bit 0. If the first two words of both blocks are FFFFh, dev_flash.c line 470 asserts; if no block is in use and neither move can be finished, dev_eeemu.c line 525 asserts. Records start at +20h (0x9870): a header word (length << 10, bits 9 and 8 clear once it is complete, low byte the sum of the data's bytes; FFFFh ends the list), the EEPROM offset if the length is not 0, and the data, filled up to a word; the last record for an offset holds. EEPROM bytes 0-5 are the Bluetooth address, first printed byte first (0x1CF92 turns it round for HCI), byte 6 is 0Fh once an address was given (0xB4C0) [IMG]. `--format` writes one block in use and one formatted, both empty [HYP: what a new module holds before its data is written; the real blocks hold the Bluetooth address and other per-phone data] |
| Interrupts | controller at 0x607C0: +12h sources, enabled onto the core's IRQ by +16h; 0x607DC bit 0 masks IRQ and bit 1 FIQ (the handlers check them again on entry). Handlers sit in lists (0x4181C + 4n), each node {next, handler, mask}: +12h bit 7 the 0x607E0 timer (0xEE6C), bit 6 0x607C4 sources (0xEDCC), bit 5 0x60600 sources under the mask at 0x60602 (0xEDFC), bit 4 0x607C0 +00h sources under the mask at +02h (0xED24), bit 2 0x6080E sources (0xEE3C), bit 12 the clock (0x1A6A8). 0x60600: bit 13 any link request (0x60648, 0xED9C), bit 5 the receive DMA's mark (0x86DC). 0x607C0 +00h: bit 14 send DMA done (0x853C), bit 13 receive mark (0x86C4), bits 0 and 2 (0x129D8). 0x60648: bit 1 a header from the phone (0x85EA), bit 5 a wake (0x8A58) |
| Timers | 0x607E0: three down counters at +00h, +02h, +04h (writing a count starts one, 0 stops it), +06h what is left of the third, +08h mask [HYP], +0Ah which ran out, dropped by reading [HYP]; together bit 7 of 0x607D2. The second runs queued calls from the interrupt (0xEAF4), the third the software timers (0xF94C). A count is 1 us [HYP: the one started at 0xD220 is 1800000000 long, 30 minutes] |
| Slot interrupts | FIQ: sources 0x607D0 (dropped by reading [HYP]), enabled by 0x607D4, written to 0x607DA to drop them. Handlers from 0x1071C: bit 10 a slot's start (0x12F50), bit 11 (0x13D04) also once in a slot, bit 13 (0x13D8C), 14 (0x129D8) and 15 (0x14968) packets. Bit 10 is raised every second tick of the native clock while 0x602A0 bit 0 has the baseband on [HYP: 0x10D4C waits for the same half slot, at most 50 us into it, and then drops bits 10 and 11]. Waiting EEPROM writes are done from it between radio slots (0x10C8C), so the start-up self-test, which records its result, needs it |
| Image header | 0x8000: 55FFh once loaded; 0x8008 the image's length, 0x800C the exclusive or of its words, which self-test 1 checks (0xBA18). The MCU file has both in the 0x25 block's header (2DD94h, 63557D01h in V4.03) [IMG] |
| DMA | 0x60760 receives from the phone: +10h start and +16h next byte as offsets into the RAM, +12h end, +1Ah 0Ch on, +1Ch mark. 0x60780 sends to it: +04h next byte, +08h 0Ch on (bit 3 running), +18h bytes left |
| Bluetooth clock | 0x60240 [HYP: as modelled]: +02h counts microseconds up to +12h (311: a tick of 312.5 us, two to a 625 us slot) and wraps; each wrap steps the 28-bit native clock at +14h/+16h; +18h/+1Ah a second clock read the same way [HYP: the piconet clock, offset by +20h/+22h]. It runs from reset: the link start-up (0x8A0C) waits on it before the firmware writes 1 to +00h. The firmware reads each pair until two reads agree. The idle task (0x40470, in RAM) sets 0x60704 bit 0 and waits for +02h to move [HYP: sleep] |
| Radio link | 0x608C0 [HYP: to the radio, the PMB4626]: +10h data, +14h control, +16h written FFh to send; bit 0 of +16h is busy and the firmware waits for it to clear. Modelled as finishing at once |
| Phone link | 0x60640, from its handlers: +00h header, read the phone's (8000h + n: wants to send, C000h + n: has sent n bytes), write one for it; +02h the reset reason; +04h the phone's wake word; +08h requests (above); +0Ah set-up; +0Ch events to the phone, sent at a set point of the clock (0x8A0C): bit 0 message waiting (from the send DMA), bit 1 [HYP] event, bit 2 header, bit 3 reset done. A message is [type][0][HCI packet] both ways: the receive buffer's byte at +2 picks the pool (1 command, 2 ACL), the send path writes type 2 or 4 and 0 before the packet. At start-up the firmware reports its reset (reason from 0x60508, 8 at power-on [HYP]) only if flash 0x8000 holds 55FFh, which it programs itself once its image is loaded (0xD63A). The copy from the receive buffer to the command pool (0x87EA, from buffer + 2 to 0x4656C) has its source two bytes off word alignment, and the library copy (0x826C) aligns only its source before its LDM/STM loop; an ARM7TDMI-class core drops address bits 1:0 there and would overwrite the type byte. The firmware works on real modules, so the module's core is taken to keep bit 1 and move such a word as two halfwords on its 16-bit memory [HYP] (`block_a1` in arm915t.h). With that, `btfw --hci 030C00 --hci 011000` gets: reset done, reason 8 (what the phone's driver takes for a normal start); a wake answered with header 0208h (go ahead, up to 520 bytes); the command acknowledged with 4005h; and its Command Complete. HCI_Reset goes through the firmware's fatal handler (0xEFE0, code 8): it sets a flag at 46FCAh and writes 20h to 0x60500, which resets the chip [HYP]; start-up (0xF090) reads the cause at 0x60508 (1 and unknown: power-on, RAM state cleared; 2: kept, the cause taken for this reset [HYP]; 4, 8, 10h: codes 21h-23h) and then answers the reset from the flag (0x1D164). Read_Local_Version gives HCI 1.1, LMP 1, manufacturer 1 (Nokia), subversion 0248h; Read_Buffer_Size ACL 512 bytes x 4, no SCO; Read_BD_ADDR all zeros with the formatted EEPROM |

With `--format` the firmware gets through its start-up (EEPROM, clock,
radio set-up), reports its reset over the link and answers commands.
`ngage-emu run --bluetooth module` runs it beside the phone's processor:
it passes the phone's start-up self-tests (vendor command 0xFC03, tests 1
and 12h, results in a vendor event), and Symbian's stack reads its
features (BFh 28h 21h) and its built-in name, "Nokia 3650", sets the
phone's own and switches scanning on and off. The radio is missing: an
inquiry starts but finds nothing and does not end by itself (Inquiry
Cancel ends it).

## N-Gage QD (RH-29)

Sources: the V4.60 firmware files `RH2946.0C1` and `RH2946.0S5` [FILE][ROM],
Nokia's RH-29 service manual (parts list, baseband troubleshooting, system
module) [DOC], and an N-Gage QD with V4.10 (09-09-2004) that ran ngbench and
ngromdump over Bluetooth [DEV]. Nothing was written to its flash. Addresses are
those of V4.60. src/core/model.c holds what the emulator goes by.

### Parts

| Part | N-Gage QD | NEM-4 |
| --- | --- | --- |
| Engine ASIC (D100) | UPP_WD2 V3.2E [DOC]; revision register 0x0C14B000 reads 1081 [DEV] | UPP_WD2 V2.5, 0082 |
| Power ASIC (D190) | UEMK 4.4 [DOC] | the same |
| Flash | 128 Mbit (D311) at 0x00000000 and 64 Mbit (D312) at 0x02000000 [DOC][FILE] | three of 64 Mbit |
| SDRAM (D310) | 8M x 16 [DOC] | the same size |
| Display | 176 x 208, 65536 colours, other commands [ROM] | 4096 colours, Epson commands |
| Audio DSP, FM radio | none | TMS320DA250, Nectar |
| Bluetooth | LRB-4 module [DOC], with the firmware of the LRB-2, see below | LRB-2 |
| Battery | BL-6C, 3.7 V, 4.2 V full [DOC], [1070 mAh](https://cellphone.manualsonline.com/manuals/mfg/nokia/12115i.html?p=85) | BL-5C, 1020 mAh |

The CPU is the same ARM core at 104 MHz (DPLL 2213). The clock register reads
2A110480: the peripheral bus and timers 0 to 4 run at 104 / 3 = 34.67 MHz where
the NEM-4 has 26 MHz [DEV].

### Flash

| Physical | What |
| --- | --- |
| 0x00000000-0x00F8EFFF | the ROM image's first part, seen at 0x50000000 |
| 0x00FF0000 | ENOS's settings, in 8 KB sectors |
| 0x02000000 | the ROM image goes on at 0x50F00000, with the language pack |
| 0x02400000 | the C: drive, 4 MB |
| 0x04000000 | the bootstrap looks for a third chip (0x50005D44) and goes on without one |

[DEV] `flashid_qd` wrote the autoselect command to each chip through the kernel's
mappings, as `flashid` did on the NEM-4, and it read as follows:

| Chip (address used) | Words 00, 01, 0E, 0F, 03, 02 | After F0 |
| --- | --- | --- |
| D311 (0x50600000) | 00EC in every word | 00EC |
| D312 (0x51000000) | F001 FB74 1C05 61A9 2000 6565, code | F001 |

So D311 is Samsung's. As on the NEM-4 its reads are line fills, which repeat
word 00. The phone restarted within seconds of the test, twice of two, and came
up by itself. The emulator does all of that, and shows why [run]: the line is in
the D-cache when the test writes F0, the write stays there, and the test then
throws the line away. The bank goes on giving its ID [DS: the other banks give
their contents] until the kernel reads code from it. [OPEN] D312 went on giving its
contents, so it did not take the command that way.

[DEV] The phone keeps the types 11 and 10 (hex) for its two chips, and 14 for
the empty select, at RAM 0x804040C0. The bootstrap gives those (flash 0x5A44) for
maker 00EC (Samsung) with device 22F8 and 22FA. [DS: Samsung K8S2815ET(B)C, revision 1.2]
The 128 Mbit part has 16 banks of 1 MB, 64 KB sectors, the top 64 KB in eight
of 8 KB, takes 0.7 s to erase a 64 KB sector (14 s at most) and 0.2 s an 8 KB
one, 11.5 us to program a word, and protects every sector at power-on. 0x60 is
written twice and then to the sector, with A6 high to open it and low to
protect it. medint.pdd (0x50380020) and ENOS (flash 0x27AE6A) do so. [HYP] That
sheet is of a later die, whose device word is 2404; the 64 Mbit part is taken
to be alike, with banks of 512 KB.

### Display

[ROM: lcd.ldd, 0x50401F28-0x50402520] The panel takes the commands that later
became MIPI's display command set: 11 sleep out, 29 display on, 2A and 2B
columns and pages, 2C write memory, 36 scan directions, 3A pixel format, 04
identification, 09 status. Pixels are 5:6:5. The driver knows two panels by the
first identification byte, 29 and 83. [DEV] The phone's is 29.

### Keypad

[ROM: ekeyb.dll, 0x5041C068; ecust.dll chooses table 3, 0x50343FF4] All keys but
the power key are in one matrix, the rocker too:

| | D0 | D1 | D2 | D3 | D4 |
| --- | --- | --- | --- | --- | --- |
| E0 | Up | Left | Right softkey | Clear | Menu |
| E1 | Down | Right | End | Edit | Select |
| E2 | Left softkey | | 1 | 6 | 8 |
| E3 | Send | | 5 | 7 | # |
| E4 | | | 9 | 0 | 3 |
| E5 | | | * | 2 | 4 |

Select is the button that the QD has beside the rocker, which cannot be pressed in
itself. [ROM: V4.60, 0x50CAF1DC and 0x50B9912C] In standby the telephone program
takes its key code, 0xF845, for "GameLaunch", and SysAp starts the program in
`E:\system\apps`. So the key that starts the card's game has no code of its own.

### Timing against the NEM-4 (ngbench)

[DEV] All lists of device/ngbench/tests ran. V4.10 maps the memory controller at
virtual 0x59A00000, not at 0x59E00000, and `flashtype` tells nothing there: its
address holds something else. No test's
registers or flags, and no instruction's cycles, differ from the NEM-4's. SDRAM,
write buffer and caches take the same time. These differ:

| What | N-Gage QD | NEM-4 |
| --- | --- | --- |
| Peripheral register | the same bus ticks, of 3 cycles | of 4 cycles |
| D-cache line fill from flash, with its load | 44.06 cycles, from either chip | 47 |
| I-cache line fill from flash | 64 cycles | 67 |
| DMA | see below | |
| DMA, a word to the display | 10 ticks | 9 ticks at the same divider |

**DMA** [DEV: `dma3`, `dma4`; some of `dma4` with the bus at 104 / 4 and 104 / 6
too]. In bus ticks (t) and CPU cycles (c):

| What | N-Gage QD | NEM-4 |
| --- | --- | --- |
| A word read and written in memory | 16 t + 67 c | 18 t + 50 c |
| More between two rows of one SDRAM bank | 14 c | 16 c |
| More from flash | 26 c | 36 c |
| Each further narrow write | 4 t + 12 c | 6 t |
| Each further narrow read, SDRAM | 4 t + 18 c | 6 t + 6 c |
| Each further narrow read, flash | 3 t + 29 c | not measured |

The QD's controller is another one than the NEM-4's, and what follows is the
QD's only.

- The addresses, +14 and +20, drop bits 0 and 1.
- The steps, +18 and +24, count bits 2 to 5 as a signed number, -32 to 28: 0x20
  goes back 32 bytes and 0x40 stands still.
- A narrow source fills a wide write with several reads. The time for a further
  one is for each word it lies further on than the read before: a step of 4
  costs it once and a step of 8 twice. A step of 12 or more, of 0, or back costs
  it three times. [HYP] The controller reads on in one burst, and has to start
  another one for those. 32 halfwords into 16 words took 863 to 873 ticks with a
  step of 4, 1023 to 1033 with 8, and 1183 to 1223 with 0, 12, 16 or -4. On the
  NEM-4 `dma3` took the same with 4 and 0, within the 6 % of its formula.
- A single wide read, and writes, take the same time wherever they go.

With its bus at a third the emulator is within 2 % of the QD for copies of
eight wide accesses and more; at a quarter, which the QD's firmware does not
use, within 7 %.

[OPEN] The slow registers (DPLLs, interrupt groups, chip revision, MDI) vary
from one run to the next on the same QD: the DPLL took 44.75 cycles in one run
of `bus`, as in the emulator, 47 in another and 46.3 in `cpu3`. The store to
0x0C150030 took 41.5 cycles at 104 / 3, 3 less than in the emulator.

### Other clocks (ngbench)

[DEV] With `speeds_qd.txt`, `cpu` to `cpu12` and `periph` ran at 104 / 3, the
QD's own, and at 78 / 4, 104 / 4, 117 / 4, 123.5 / 4, 130 / 5, 136.5 / 4,
143 / 4, 147.33 / 4, 149.5 / 4 and 156 / 6, and so did `cpu13` and `cpu14`. `bus`
ran with `busspeeds_qd.txt` and at 117 / 4 and 123.5 / 4, and `clock`
as it is. Every test had its clock for some milliseconds with interrupts off,
and none failed.

- Instructions, caches, SDRAM and flash take the same number of CPU cycles at
  every clock, as on the NEM-4. The exceptions are accesses to peripherals,
  which go by the bus's ticks, and a few cache tests whose first run differs
  (`evict_dirty`, `str_after_fill`, `ifetch_24k`, `clean_all_8dirty`,
  `dset_axbyaz`): what the caches held before decides.
- The CPU runs at 26 MHz x M / D as decoded from the DPLL, timers 0 to 4 at
  that / (bits 15-19 + 1), against timer 5 within 0.02 % of the emulator.
- The DPLL's lock takes the timer ticks that the emulator gives it, within 3 %.
- `hold_qd` kept every clock from 104 to 149.5 MHz for 30 seconds busy and 10
  idle, the bus at a quarter (104 at a third too, 130 at a fifth), without an
  error in RAM or flash. The rounds went up with the clock: 1923 at 104, 2164
  at 117, 2244 at 121.33, 2287 at 123.5, 2397 at 130, 2513 at 136.5, 2640 at
  143, 2720 at 147.33 and at 149.5.
- 156 MHz with the bus at a sixth did not hold: the phone restarted in the busy
  test and in the idle one, each tried once, and came back by itself. The same
  clock went well for the tests of some milliseconds with interrupts off. The
  NEM-4 held it (PULSE.md). Not modelled.

The emulated QD ran the same lists. All of `cpu`, `cpu7`, `cpu8`, `cpu9` and
`cpu11` agree within 2 % at every clock they were compared at, 78 to 156 MHz.
What does not is the same at every clock: the slow registers above, the D-cache's
replacement (`dset_*`, `evict_*`, `ifetch_24k`), and the tests that end with a
read of the page directory (`row_*`, `cinv_*_wait`, `pd_after_str`), 7 to 18
cycles longer in the emulator. [HYP] Those last are the pages' places: the
buffer lies in another SDRAM bank than the page directory on the phone (0x0A4AA000
against 0x0A074000), and in the same one in the emulator (0x0A3F1000).

### Battery and charger (volt)

[DEV] `volt`, with the battery and the charger in. The two writes of ENOS do on
the QD what they do on the NEM-4: channel 12 reads 9 or 10 without them, 550 to
553 after both and 15 to 17 with 0x09 back at 8. By ENOS's default values that
is 4.01 V; the phone's own were not found, V4.10 keeps them elsewhere than
0x800225DC. Channel 9 read 360 to 376, 5.6 to 5.9 V by the default, and channel
6 (BSI) 451. UEM 0x1F read 092C, bit 3 (charger present) set.

### ADC

[DEV] `adc` on the running phone, raw, next to the NEM-4's:

| UEM channel | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| N-Gage QD | 21 | 302 | 1001 | 301 | 1004 | 6 | 451 | 463 | 453 | 384 | 3 | 10 | 9 | 999 |
| NEM-4 | 0 | 288 | 1007 | 1010 | 682 | 5 | 461 | 505 | 328 | 1 | 14 | 0 | (VBAT) | 1002 |

Channel 12 is not VBAT here, as its set-up was not done ("UEM ADC channels").
[HYP] Channel 9, 6.0 V, is a charger's.

### Registers that read otherwise

[DEV] `memctl` and `qdregs`. The emulator has these values too, now:

| Register | N-Gage QD |
| --- | --- |
| memory controller +00 | 70371040, as on the NEM-4 |
| +0C | BABF7FFF with +04 at BAAA0D89, BABF77FF with BAAA0589 |
| +18, the empty chip select | 00100000 (written 01100000 [ROM]) |
| +2C, +6C | 001D52FF |
| +4C | 003D73FF |
| pin functions 0x0C14F000 | 0A00; [HYP] the reset value, as the code changes bit 6 only |
| GPIO 0x0C120C00 | 000000F0 |
| GPIO +08 | 00060000: the outputs that are high |
| GPIO +0C, +10 (set, clear) | 0001000F, meaning unknown |

GPIO +14, the directions, read 00880121; the emulator has 00000021 on the home
screen, so pins 8, 19 and 23 are not inputs there [OPEN].

### Bluetooth module

[FILE] `RH2946.0C1` carries the module's firmware as block 0x21, 187796 bytes,
and they are byte for byte those of V4.03 for the NEM-4 (V 4.06), which knows
the names BT202 and BT102 and an Atmel flash, AT49SV2003, too. So there is no
firmware of the QD's own to add. [run] It starts beside the QD's processor with
`--bluetooth module`, answers its commands, and the phone reaches the home
screen.

The stand-in used without it made its answers up. They are the firmware's now
[run: `btfw`], for both phones: version 01 0001 01 0001 0248, features BF 28 21,
four ACL buffers of 512 bytes and none for speech.

### Current sensor and power chip

[DEV] `zocus.txt` and `uem.txt` on an RH-29, on its charger (ADC channel 9 read
384, 6.0 V):

| Register | RH-29 | NEM-4 |
| --- | --- | --- |
| Zocus 0x80 (chip id) | 0x0461 | 0x0442 |
| Zocus 0x8D | 0x1300 | 0x1300 |
| Zocus 0x8E | 0x568A, 0x7B3A | 0x8B64 |
| Zocus 0x8F (reference) | 1357-1361 | 1437 |
| Zocus 0x95 (sample) | 314-318 or 794-801 | 786-796 |
| Zocus 0x97 | 0x6E00 | 0x7F00 |
| UEM 0x04 (8-bit frame) | 0xC0 | 0x85 |
| UEM 0x16 | 0xCC07 | 0xCC27 |
| UEM 0x1A, 0x1B, 0x1C | 0x2270, 0x3335, 0x5309 | 0x2200, 0x3315, 0x2501 |

By ENOS's formula the two samples are -580 mA and +190 mA: the charger's pulse
on, into the battery, and between two pulses, what the phone draws. 0x8E is the
mean over a second of both. This also shows the sign: positive is out of the
battery. The emulated RH-29 has the id, 0x97, the reference 1359 and, without
the battery model, the sample 797.

UEM 0x0D, the charging control, read 0 although the phone was charging: it does
not read back. The UEM rows are not in the emulator: [HYP] 0x04, 0x16, 0x1B and
0x1C are states, and no RH-29 off its charger has been read.

[OPEN] The connection was lost during `mux_w`, a list that only reads. The phone
answered again within the minute; whether it had restarted is not known.

### Pins, battery and currents

[DEV] GENIO +0A/+0C, the input levels, read 3450 and 021E (the NEM-4: 3C56 and
119F); the emulator gives these as the idle levels. The latches read 3812 and
0206, the directions D3F9 and FDB7. In the emulator, with V4.60 and nothing
going on, they are 1014, 0007, D3D9 and 9DA7: [HYP] what the phone was doing.

[DOC] The service manual gives 90 mA when idle and 250 mA in a call at 2 W with
the light off, at 3.6 V, and 3 hours for the clock without the battery.

[run] With the battery model V4.60 shows full bars at 100 % and two at 20 %, and
charges at 797 mA from the 5.7 V charger.

### Games

[run] Three games from images of their original cards, on V4.60: Glimmerati
(1605THR, copy-protected) to the naming of a character, SonicN 1.0.14 into the
first level, One (3705THA) to the choice of a fighter's clothes, all with sound
and without an access the emulator does not know.

### Not measured, or not known [OPEN]

- The firmware measured was V4.10; the emulator was run with V4.60 only.
- The LRB-4 module's hardware: whether it differs from the LRB-2 where the
  firmware they share does not show it.
- The BL-6C's voltage curve and resistance: the model gives it the BL-5C's
  resistance, and the same other cell's curve.
- What the phone draws: `load auto` goes by the NEM-4's currents.
- The flash chips' device ID words: `flashid_qd` got the maker of D311 only.
- Why 156 MHz does not hold, and the limit between 149.5 and 156.
- What the camera interface's registers at 0x0C121000 read on a phone. The
  phone has no camera: camerapdd.pdd looks for a sensor, finds none and turns
  the interface off, in the emulator too. Its registers are storage.
- The unit at 0x0C14C000, of which the on-chip ROM's routines (+908 and
  +F28) are told on this chip revision only: [HYP] it does the ciphers. No code
  in the flash touches it, only the on-chip ROM's routines, which the emulator
  replaces for both phones.
  The NEM-4's ROM uses it, too, without being told: under Linux, a call of
  ENOS's into the ROM faulted at 0x0C14C02A (link register 0x58000D35) [DEV].
  So the routines need the peripherals at their physical address. Symbian maps
  them there as well as at 0x58000000: 0x0C000432 and 0x0C100432 in both
  places, seen at ENOS's calls in the emulator.

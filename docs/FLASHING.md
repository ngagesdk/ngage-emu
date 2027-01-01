# N-Gage (NEM-4) flashing

Sections 1 to 5 come from the SarasSoft UFS "DCTxBB5" v2.0.3 package, read only
(2026-12-20). Sections 7 to 9 come from real flash logs, a USB capture of UFS and
UFS's unpacked code, and from our own flasher, tools/ngflash, which recovered a
phone that UFS 2.0.3 had bricked (2026-12-21). How to use the flasher:
[tools/ngflash/README.md](../tools/ngflash/README.md).

Tags: [FILE] read directly from a file in the package, checked with a script.
[HYP] inference, not yet confirmed. [OPEN] needs a captured real flash session.
[TESTED] confirmed on a real phone with ngflash. [EMU] checked in the emulator.

## 1. What the package can and cannot tell us

- UFS_DCTxBB5.exe is packed by a protector (random section names, one section of
  entropy 7.99, the code sections are empty on disk). The FBUS/MBUS protocol, the
  boot-ROM handshake bytes, baud rates and timings are inside it and cannot be read
  without running or unpacking it. Not done (read-only rule). [FILE]
- The box is FTDI based: the USB driver (UFS2XX, VID 0888 PID 5508) wraps the FTDI
  D2XX API (FT_SetBitMode, FT_EE_*, FT_ClrDtr/Rts ...). [FILE]
- DctxBB5.ini: "F_Delay = 2 ; F-Bus Delay in ms". [FILE]
- DctxBB5.tip, NEM-4: after "Check" and "Flash" the phone may stay switched off with
  the wrong cable and must be switched on by hand. [FILE] This fits the service cable
  powering the phone through the IBI pulse rather than the power key. [HYP]
- What the package does give in full: the file formats, the per-ASIC loader and
  algorithm selection, the flash layout and erase areas, and one big surprise
  (section 4).

## 2. File formats (all checked with a parser over every file)

### 2.1 Common header (A0, A1, A2 files)

byte type, big-endian u32 header length L, then big-endian u32 field count, then
fields {u8 tag, u8 length, bytes}. Data starts at 5 + L. [FILE]

- A0 = secondary boot loader (*_2nd.fia, lindabt2.fia, version.fia)
- A1 = flash algorithm (w2_amd.fia ...) or special (algerase.fia = "A1 'ERASE' 00 00")
- A2 = phone image (MCU file nem440.3c1, language pack nem440.3xx)

### 2.2 Image (A2) header fields, NEM-4 V4.03

| Tag | Value in nem440.3c1 | Meaning |
| --- | --- | --- |
| C2 | "WD2 BT2" | name of the secondary boot loader to send first; equals C2 of w2_2nd.fia and w3_2nd.fia [FILE] |
| C3 | "STARSHIP & BT ALGORITHM" (language pack: "WD2 ALGORITHM") | name of the flash algorithm [FILE]; no .fia in the package carries this name, the "& BT" ones are "WD2 & BT ALGORITHM" (w2_*_b.fia) [FILE] |
| D4 | 0082 1081 | ASIC IDs the image accepts: w2_2nd.fia has D4 = 0082, w3_2nd.fia has 1080 1081 [FILE]. So the phone's boot ROM reports its ASIC ID and the tool picks w2 or w3 loader by it [HYP]. N-Gage QD (RH-29) accepts 0082 1080 1081 [FILE] |
| C9 | 09 | unknown |
| CA | 0D 0C | unknown |
| CB | 22 21 28 20 03 10 08 00 85 04 AF BA 37 00 ... 20 24 (32 bytes) | very likely memory controller set-up for flashing: as 16-bit words 0x0485 / 0xBAAF and 0x0037 sit where the phone's controller reads +04 = 0xBAAA0589 and +08 = 0x37 (HARDWARE.md). The loader files start with the same 32-byte structure (21 21 20 30 01 00 0C 00 85 04 1A 31 37 00 ...) [HYP, strong] |
| DA | 01 | unknown |
| CD CE CF D1 | 100000, 333000, 2167000, 51000 (u32 + 4 zero bytes) | identical in MCU, language pack and the QD files, so not sizes; timeouts in ms or us are the best guess [HYP] |
| DE | 26 bytes, ends 02 8F | MCU file only; unknown |
| C8 | address pairs: 00000000-0000FFFF, 00010000-006FFFFF, 02000000-023FFFFF, 04000000-046B4FFF | the areas this file programs (and erases). Exactly the ranges of its 0x14 blocks [FILE] |
| D3 | 64 bytes, different in every file | digest or signature over the file [HYP] |

Language pack nem440.301: C8 = 0-FFFF, 04730000-047FFFFF, 00700000-0075EFFE. [FILE]

### 2.3 Data blocks (already in HARDWARE.md, confirmed)

- 0x14: u32 address, data checksum (two's complement of byte sum), u24 length,
  header checksum (0xFF minus sum of bytes 1-8), data. 0x2000 bytes per block. All
  checksums pass. [FILE]
- Every file, MCU and language pack, writes 0x0000-0x012B and 0x0164-0xFFFF of chip 0
  and leaves 0x012C-0x0163 alone: that gap holds the phone's own data (the security
  record at 0x13A that HARDWARE.md describes). The two files carry different content
  for 0x164-0xFFFF, so the last file written wins. [FILE] Phone C kept its
  identity through every flash of sector 0 on 2026-12-21/22 (stock files
  and test files built the same way), so whatever erases the 0x0000-0x1FFF
  block keeps those bytes: the flash algorithm saving and writing them
  back, or a copy elsewhere. Which of the two is not known. [DEV]/[OPEN]
  Files made by fwtool or romdump keep this gap without blocks too.
- 0x25 (MCU file only) and its 0x20 chunks: see section 4.

### 2.4 Loader and algorithm files

| File | Type | Name | Notes |
| --- | --- | --- | --- |
| w2_2nd.fia | A0 | WD2 BT2 | D4 0082, 3217 bytes |
| w3_2nd.fia | A0 | WD2 BT2 | D4 1080 1081, 3259 bytes |
| w2_amd.fia / w3_amd.fia | A1 | WD2 ALGORITHM | AMD flash (the N-Gage has three AMD parts) |
| w2_amd_b.fia / w3_amd_b.fia | A1 | WD2 & BT ALGORITHM | AMD flash plus Bluetooth module |
| w2_intel, w2_st_i, *_int_b, *_st_ib | A1 | WD2 (& BT) ALGORITHM | other flash makers |
| w2_cbusb.fia / w3_cbusb.fia | A1 | WD2 CBUS BT | used by the QD image for its Bluetooth module (QD C3 lists it) |
| algerase.fia | A1 | ERASE | 8 bytes, a command marker, no code |
| version.fia | A0 | UPD PACK VERSION | package version |

- fpsxupd.ini lists the order: secondary boot files first (algerase, u_2nd, w2_2nd,
  w3_2nd, ...), then algorithm files. This is the Nokia FPS-10/FPS-20 prommer layout;
  UFS reuses Nokia's files. [FILE]
- D8/DB fields are version stamps (FileMode=Version compares them). [HYP]
- The WD2 loaders and algorithms are encrypted: after the plain 32-byte memory set-up
  block their payload has entropy 7.93-7.99 bits per byte, no strings, no code.
  (The older DCT4 "DCTR" and DCTL loaders in the same folder are plain Thumb code.) [FILE]
  So the UPP_WD2 boot ROM decrypts (and probably authenticates) the secondary loader
  with a key inside the chip. [HYP, strong]

## 3. The flashing sequence, as far as the files show it

1. Cable: Vbat, BSI 68K (box IBI pin pulls up), FBUS RX/TX, MBUS, VPP on the pads.
   The phone is powered by the box, not the key (it stays off after flashing). [FILE tips, HYP details]
2. Boot ROM in the UPP_WD2 runs before any flash code, talks to the box on FBUS/MBUS,
   reports its ASIC ID (0082 or 1081 expected on an N-Gage). [OPEN: bytes, baud]
3. Box sends the secondary loader ("WD2 BT2", w2_2nd or w3_2nd chosen by ASIC ID).
   It begins with the memory controller block that the boot ROM most likely applies.
   The rest is encrypted. [HYP]
4. Loader reports the flash IDs; box picks the algorithm (w2_amd.fia for AMD) and
   sends it. [HYP]
5. Box erases the C8 areas, then streams the 0x14 blocks; the algorithm programs them
   and checks the checksums. MCU file first, then the language pack (which rewrites
   the first 64 KB of chip 0 and 0x00700000 / 0x04730000). [FILE layout, HYP order]
6. Bluetooth: for the "& BT" algorithm the box also sends the 0x25 payload, which is
   programmed into the BT module (section 4). [HYP]
7. Phoenix data (NEM_4.ini): MTC ModeTransitionTimeOut 30000 ms, AfterFlashDelay
   12000 ms after the language pack, factory set with 120 s time-out, mode change to
   mode 5 with 30000 ms delay. These are the timings after flashing, in normal mode. [FILE]

## 4. Surprise: the 0x25 block is the Bluetooth module firmware

HARDWARE.md says the 0x25 block is "the flash loader the phone's boot ROM runs". The
contents say otherwise: [FILE]

- 0x2DD94 bytes (187,796), ARM code linked at address 0, peripherals at 0x00060700,
  RAM and stacks at 0x00040000-0x00046F50. That is not the UPP_WD2 memory map
  (peripherals 0x0C1xxxxx, SDRAM 0x0A000000).
- Strings: "bt_hw_specific/dev_flash.c", "eeprom_emul/dev_eeemu.c",
  "field_service/loc_task.c", a flash part table "STM28R400CB" (exactly the LRB-2
  module's flash), "STM59DR008", "AT49SV2003", version "FLL_01_43_00",
  "Feature Sets: Base 3 Delta 9".
- None of this appears in the phone's own flash data (0x14 blocks).
- The N-Gage QD image (RH2946.0C1) carries the same kind of payload as a 0x21 block of
  the same length with the same strings; its header names "WD2 CBUS BT" as a second
  algorithm.
- nem433.0c1 (V3.30) and nem440.3c1 (V4.03) carry byte-identical copies
  (MD5 13d03394529ae3443a48f59b37b044f9).

Consequences:
- The Bluetooth thread may not need a Twister dump for the code: the module's firmware
  image FLL_01_43_00 is in the MCU file. A dump is still useful for the rest of the
  512 KB part: the EEPROM emulation sectors (BD address, settings) are per phone. [HYP]
- HARDWARE.md and `ngage-emu install` describe the 0x25 block wrongly and should be
  corrected.
- The 0x25 header (25 03 32 32 98 26 00 02 DD 94 63 55 7D 01 56) holds the length at
  offset 6; the other bytes are not a plain CRC32 or byte sum of the payload. Unknown.

## 5. Consequences for the emulator's flashing-mode item

- A real boot-ROM stand-in cannot run Nokia's real secondary loader or algorithm: they
  are encrypted for the chip. Options:
  a) a high-level stand-in: the emulator plays boot ROM + loader + algorithm itself and
     speaks their FBUS protocol to the flashing tool, programming its flash model from
     the received 0x14 blocks with the AMD command timings it already models;
  b) obtain the decrypted loader (e.g. dump on-chip RAM after the boot ROM loaded it,
     on a real phone during a flash). Much harder.
  Option a) is the accurate-at-the-wire choice; it needs the protocol from a capture.
- The service cable option needs: BSI 68K, IBI power-on pulse, VPP; and the boot ROM
  ignores the flash entirely in this mode.
- Flash times: the emulator already models sector erase 0.4 s typical; the data sheet
  word program time and the algorithm's buffer size set the programming speed. Total
  program size for V4.03: about 18.5 MB of 0x14 data plus 1.3 MB language pack.

## 6. What still needs a captured real flash session

Answered since by the USB capture (section 8) and UFS's unpacked code (section
9), except item 5 (Bluetooth payload) and exact wire timing. The list is kept as
it was written.

Easiest capture: since the box is an FTDI device, USBPcap + Wireshark on the PC
records every byte UFS sends and receives (and the bit-mode changes that drive VPP and
power), with no wiring. A logic analyser on FBUS RX/TX/MBUS/VPP gives the wire timing
on top.

1. Boot ROM handshake: what the box sends after the IBI pulse, at which baud rate on
   FBUS or MBUS, and the ASIC ID reply format.
2. Secondary loader upload: framing, chunk size, acknowledgements, any baud change.
3. Loader to algorithm: flash ID report, algorithm upload, baud change.
4. Erase and program commands: format, which header fields (C8, CD-D1, D3) are sent,
   how the 0x14 blocks travel, per-block acknowledge and timing.
5. How the 0x25 Bluetooth payload is sent and programmed, and how long it takes.
6. Total timings: erase per area, program per block, end of session, power-off.
7. VPP: whether UFS switches it on at all for NEM-4 (AMD parts do not need it).

Safety: a capture on a "Check" or "Read" operation alone (no write) already gives
steps 1-3 and the flash IDs without touching the phone's flash.

## 7. First real flash log (Michael's phone, 2026-12-21)

UFS log of a flash attempt with the MCU file nem440.3c1 and the PPM file nem440.303:

- Run with UFS speed set to Slow. An earlier try failed the first boot step with "1st Boot Err: Bad Resp UPP, 03 00 00 72"; Michael says that was a bad cable contact, not the speed setting. So a garbled boot ROM reply looks like that.
- "1st Boot Ok, WD2 STARSHIP, UPP: 0082": the boot ROM reports ASIC ID 0x0082, so
  UFS used the w2 loader.
- Flash IDs read by the loader: chip 0 (0x00000000) and chip 1 (0x02000000) answer
  0001 257E, named "Amd 29BDS643GT". This confirms the device ID the emulator answers
  (it was [HYP] in HARDWARE.md). Chip 2 (0x04000000) answered 2502 0040 on this phone
  and has no name, see below.
- Algorithm: s2_amd_b.fia, version 4.20.0 (not w2_amd_b.fia). "s2" is the Starship
  (N-Gage) algorithm with Bluetooth, matching the image's C3 name
  "STARSHIP & BT ALGORITHM".
- "Algorithm Ok", then UFS reads a phone ID (MSID) and computes an FAID from it.
- Erase per C8 area: 0x0-0xFFFF under 1 s; 0x10000-0x6FFFFF (112 sectors of 64 KB)
  1:28; 0x02000000-0x023FFFFF (64 sectors) 0:45. That is about 0.70-0.79 s per 64 KB
  sector, end to end, including any protocol time. The data sheet's typical is 0.4 s.
- 0x04000000-0x046B4FFF failed at once: "Erasing Error: 10, at 0x04000000-0x0401FFFF,
  940207". Error 10 and 940207 are not decoded.

On this phone chip 2 (D313) answers with a wrong ID and refuses the erase. A wrong
ID points to a chip that is in an odd state (a reset or power cycle should clear it)
or a hardware fault on that chip (its chip enable, its write-protect line GENIO 27,
solder joints). [HYP]

Second dead phone, same day: identical result. UPP 0082, chips 0 and 1 0001 257E,
chip 2 2502 0040, s2_amd_b.fia 4.20.0, areas 1-3 erased (1:20 and 0:47), then the same
"Erasing Error: 10, at: 0x04000000-0x0401FFFF, 940207". Two phones with the same
chip 2 answer make a random hardware fault unlikely. Note the failing range is 128 KB,
twice the chip's 64 KB sector: the algorithm seems to treat the unknown chip 2 with a
different geometry or command set. [HYP] Open: what a working N-Gage reports for Fl2.

## 8. USB capture of UFS sessions (UFS3-root.pcap, 2026-12-21)

Captured with usbmon (link type 220), about 35 minutes, several flash attempts. The
Twister is an FTDI chip in front of the box's own microcontroller (it answers with
"UFxBoot V2.2 (c) SarasSoft 2003" and "UFS_USB V2.6 (c) SarasSoft 2005"). The PC
talks a box command protocol; the box talks to the phone. [FILE: capture]

### 8.1 PC to box link

- FTDI baud divisor 0x4138 (9600) for the first box identification, 0x001A
  (115385, nominal 115200) for box set-up, 0x0001 (2 Mbaud) while flashing.
- Every box reply ends with 0x72. Box identification uses single-byte commands
  (0x3F, 0x54, 0x56, 0x53, 0x41 ...) and 5-byte 0x44 commands whose answers look
  random: very likely the smart card or box authentication. [HYP]
- Power and line control: 0x68 01 / 0x68 00, 0x66, 0x67, then the box answers
  0xA5 with 0xC3.

### 8.2 Box commands that reach the phone

- 0x62 FF 02 93: first boot step. Good phone answers 92 00 82 (then box 72): 0x0082
  is the ASIC ID UFS prints. With a bad contact the answer was 03 00 00 72, which UFS
  printed as "Bad Resp UPP". [FILE]
- 0x74, 4 byte length (top bit set on the first), then bytes for the phone.
  Secondary loader: FF FF FF, u16 BE length 0x0C68, then the image's CB field (32
  bytes) in place of the loader file's own 32-byte prefix, then the rest of
  w2_2nd.fia unchanged. So CB is the per-image set-up block the loader expects. [FILE]
- 0x77 FF xx 00 00 nn: read nn bytes / status from the phone. 77 FF 40 00 00 00
  polls (answers C3/E3/A3/83 then 72).
- After the loader: the phone reports 0x35 bytes of flash information, 9 bytes per
  chip select (CS byte 00/02/04/06, then 8 bytes):
  00: 01 00 7E 25 02 25 40 00 / 02: same / 04: same / 06: 00 00 01 00 00 00 00 00
  So all three chips answer the SAME ID words (LE 0001, 257E, 2502, 0040) on this
  phone, and chip select 6 is empty. [FILE]
- Algorithm upload (0x74, 25,448 bytes = s2_amd_b.fia payload): UFS replaces the
  first 66 plain bytes: the 32-byte CB block, then a chip table of u16 + three 8-byte
  entries + an 8-byte terminator (the file's template holds 0001/22D1 and FFFFFFFF).
  The algorithm also carries a plain part table, including an entry for 0001/257E.
- What UFS 2.0.3 put in that table on this phone:
  02 00 | 01 00 7E 25 02 25 40 00 | 01 00 7E 25 02 25 40 00 |
  02 25 40 00 06 00 00 01 | 00 00 FF FF FF FF FF FF
  The third entry is copied from the wrong offset of the phone's report (4 bytes
  late), which is exactly the "Fl2 ... 25020040" UFS prints. [FILE]
- Then: D3 signature (64 bytes) sent as message 17, message 16 that returns the
  MSID, message 1B with the "Encoded FAID", then erase commands 0x12, start u32 BE, end u32 BE, checksum,
  in 128 KB steps, each followed by 04 FF and a status read 77 FF B4 00 00 03:
  94 00 FF = OK. For 0x04000000-0x0401FFFF the phone answered 94 02 07, the
  "940207" UFS prints.

### 8.3 Conclusion for the dead phones [HYP, strong]

The phone's own report shows chip 2 answering like chips 0 and 1. UFS 2.0.3 builds
the algorithm's chip table wrongly for the third chip, so the algorithm cannot erase
it. That would brick every NEM-4 that UFS 2.0.3 flashes with s2_amd_b.fia after
erasing chips 0 and 1, which fits how Michael's phones died. The hardware is most
likely fine. Fixes: another flasher or UFS version that builds the table correctly,
or our own flasher using the protocol above with a correct third entry.

Good phone, "Rd PM" with "Read PM Absolute": UFS reads 0x007F0000-0x007FFFFF (the PM
is at the top 64 KB of chip 0, as the emulator already assumes) and fails with
"Fail: 18, Protected Area" at 0x007F0000. The log shows no Fl lines. Nothing was
written.

## 9. Our own flasher, ngflash: confirmed results (2026-12-21)

ngflash (flashing/ngflash, Python) replaces UFS for NEM-4. The parts the capture
did not show were read from UFS's own code: a memory dump of UFS running on the
XP machine (`ntsd`, then `.dump /f c:\ufs.dmp`), where the code is already
unpacked. Addresses below are in that dump (base 0x400000).

### 9.1 Root cause confirmed [TESTED]

With a correct third chip table entry, the erase of dead phone A passed all 143
steps, including 0x04000000-0x0401FFFF (chip 2), each answering 94 00 FF. So the
dead phones were bricked by UFS 2.0.3's chip table, not by hardware.

### 9.2 Session order [TESTED]

Boot ROM hello, loader, flash report, algorithm (corrected chip table), message
17 (D3 signature), message 16 (MSID), message 1B (FAID), then for each file:
erase its C8 areas, program its 0x14 blocks. Finally message 18 (P_Data).
Every message must wait for status E3 first, or it is lost.

### 9.3 Programming a 0x14 block (routine 0x4A5BC6) [TESTED]

One box command per block:

    7D M 00 0A 00 | 10-byte 0x14 header from the file | 01 L2 M L1 L0 C2 | data | 5A

L = data length + 1 (24 bit, big endian), M = 0x7D at the speed used here. The
data is copied from the file unchanged. The box answers status + 72; the status
must have 0x80 set. If 0x40 is clear, poll 77 FF 40 until it is set (UFS gives
up after 3000 polls, "Not Rdy"). Bluetooth blocks 0x25 and 0x20 are skipped
by default. MCU and PPM files both contain the first 64 KB sector with a few
different bytes (checksums and a PPM table at 0x8F00); erasing per file lets
the PPM's version stand, and the phone boots with it.

### 9.4 After the last block: P_Data (routine 0x4A28A8) [TESTED]

UFS sends this by default (unless options at 0x55AB3C/0x55AB40 are set):
wait for status bit 0x40, send 74 22 00 00 02 18 FF (message 18, no
parameters), wait until bit 0x40 clears (at most 1000 polls), read one byte
of register 0x2A (77 FF 2A 00 00 01); it read 00 on phone A, status A3.
Errors are "Per 0" to "Per 3". Without
this step phone A stayed completely dark after a full, error-free flash; with
it (sent alone afterwards) the phone booted.

### 9.5 FAID from MSID (routine 0x48C6C8) [TESTED]

The FAID is a function of the MSID alone. k = MSID[0] - 0x81 picks one of four
12-byte keys; MSID[1..12] is decrypted with it by a 96-bit, 11-round block
cipher similar to 3-Way (0x48C51C: key and round constant add, linear mix,
rotations by 10 and 31 bits, non-linear step, final byte and bit reversal).
j = decoded[8] - 0xA5 picks one of 11 mix values, which XORed with decoded
bytes 4..7 gives the second key. Decoded bytes 0..3 are XORed with 17 CA 60 89,
bytes 4..11 cleared, and the result encrypted with the second key: that is the
FAID. Ported to ngflash/faid.py and checked against UFS's code (run in an
emulator) for both known phones, random MSIDs and random cipher inputs.

## 10. What a changed firmware image must pass (2026-12-21)

Found while writing tools/ngflash/fwtool.py; all checked with the files and,
where stated, in the emulator.

- Flash sector 0 starts with the Symbian ROM header (EKA1 TRomHeader): jump
  table, then at 0x84 the build time (64-bit), 0x8C ROM base 0x50000000,
  0x90 ROM size 0x011C0000, 0x94 root directory, 0x98/0x9C kernel data,
  0xA0/0xA4 primary and secondary file, 0xA8 iCheckSum. The language pack's
  copy of sector 0 has its own build time, iCheckSum and coded-area key and
  is the one the phone keeps. [FILE] iCheckSum is not the plain 32-bit word
  sum of the image; nothing found reads it. [OPEN]
- ROM check table at 0x8F00, entries {u32 start, u32 end inclusive, MD5}
  in ROM addresses: 0x8F00 the language pack (ROM 0x51230000 on = flash
  0x04730000-0x047FFFFF, then 0x00700000 on), 0x8F18 the main image
  (0x50009000-0x511B4FFF; ROM 0x50000000 = flash 0-7 MB, then
  0x02000000-0x023FFFFF, then 0x04000000 on). The MCU file leaves the first
  entry blank. Both MD5s reproduce over the decoded image. [FILE] A changed
  image with the old MD5 stops in the bootstrap and the UEM watchdog switches
  the phone off after 32 s; with updated MD5s it boots to the Nokia screen.
  [EMU]
- The coded DSP area (flash 0xA000 up to the end the header at 0x174
  names) codes the same way under every key word seen: V4.03's MCU file
  and language packs, V3.30 (nem433, end 0x2B2000) and V3.47 (end 0x2B1000); each
  main MD5 matches once decoded to its own end. [FILE] (An earlier note
  here said nem433 used another coding, and called it V4.33: it was decoded to V4.03's end.)
- D3 (64 bytes per file) is sent to the algorithm as message 17 before the
  erase. Whether it is checked against the data is unknown. [OPEN] A cheap
  test: send a changed D3 in an ngflash msid run (writes nothing) and see if
  the algorithm still acknowledges it.
- Block 0x25 (Bluetooth firmware): header 25 | 03 32 32 98 | 26 | 00 02 DD 94
  (u32 size 187796) | 63 55 7D 01 56; its check bytes are not decoded. 0x20
  chunks: u32 length, then 0xFF minus the sum of the length bytes, then data.
  [FILE]
- Some language packs end their last C8 range one byte before the end of
  their last block (0x0075DFFE for a block ending at 0x0075DFFF). [FILE]

## 11. Drive Z: inside the firmware (2026-12-21)

- The main ROM (MCU file) is an EKA1 ROM at 0x50000000: TRomHeader in flash
  sector 0, 0x94 iRomRootDirectoryList = 0x50317000, 0xA8 iCheckSum
  0x8053D430. Its directory tree lists 1107 entries (main ROM files only).
  [ROM]
- The language pack starts at ROM 0x51230000 with an extension ROM header:
  0x0C base 0x51230000, 0x10 size 0x00130000, 0x14 root directory list
  0x51230080, 0x18 own checksum, 0x1C..0x2B the kernel ROM's version, time
  and iCheckSum (0x8053D430), which tie it to the MCU image. Its directory
  tree has 1620 entries: all main ROM files plus the language and variant
  files (.r03, .r05, ini, ringing tones). [ROM]
- The phone uses the language pack's tree: deleting EStart.exe from it alone
  makes the phone restart over and over (reset reason 26). [EMU]
- Directory format: TInt count, { u32 hardware variant 0x05040001, u32
  TRomDir }. TRomDir: TInt size of the entries, entries 4-byte aligned:
  u32 size, u32 address, u8 attributes (0x10 directory, 0x01 file), u8 name
  length, UTF-16 name. Subdirectories come before their parents. Rewriting
  the tree from the parsed entries gives the same bytes. [ROM]
- Executables are XIP images (TRomImageHeader, UID1 0x1000007A or
  0x10000079, code address inside the file); 587 of the 1524 files. [ROM]
- Free flash: 0x046B5000-0x0472FFFF (ROM 0x511B5000-0x5122FFFF, about
  490 KB) between the MCU file's last area and the language pack is used by
  no NEM-4 file. A file placed there is read by the phone in the emulator
  (a bigger SplashScreen.mbm shows on the start-up screen). [EMU] The bootstrap
  maps it on a real phone too: code placed at 0x046B5000 runs from ROM
  0x511B5000 (section 12.1). [TESTED]
- fwtool extract / build turn this into a folder of files and back (see
  tools/ngflash/README.md). A build with no changes gives both files byte
  for byte; a changed build extracts again to the same folder.

## 12. Reading a phone's flash with our own code (phone C, 2026-12-21/22)

Phone C is a dead (white screen) NEM-4 used for these tests with Michael's
OK. UFS's "Read PM" is not a flash-loader read (it sends FBUS message 0x23 to
the running phone software), so the flash was read by running our own code
on the phone and receiving its output through the box. The program is
tools/ngflash/dumper/dumper.S, the tool that runs it is tools/ngflash/ngdump.py
(see tools/ngflash/README.md).
Times are from ngflash's "powered on" line (box status f3), not from the
start of the log.

### 12.1 How our code gets to run [TESTED]

- Sector 0 is checked: changing any byte from its start up to somewhere
  between 0x6E80 and 0x7000 gives a phone that never runs normally (it
  switches off at 36 s). 0x7000, 0x7800, 0x8000 and the ROM MD5 at
  0x8F20-0x8F2F can be changed and the phone still boots normally (stayed
  on 50-70 s). A changed reset vector therefore never runs our code.
- What works: the kernel's entry at flash 0x321054 (ROM 0x50321054, first
  word 0xE92D4070) replaced by a branch to ROM 0x511B5000 (bytes E9 4F 3A
  EA), our code placed at flash 0x046B5000 (the free space after the main
  ROM, see section 11), and the ROM MD5 updated (fwtool does this). Our
  code then runs about 2.6 s after power-on. So the bootstrap maps the
  free flash at 0x046B5000 as ROM 0x511B5000 on a real phone, and a wrong
  ROM MD5 was not tested.
- Only three sectors have to be written for a test: 0x00000000,
  0x00320000 and 0x046B0000 (about 22 s per flash with ngflash).

### 12.2 Virtual addresses at the kernel's entry [TESTED]

At that point the MMU is on with the bootstrap's page tables:
- Flash 0x00700000-0x007FFFFF (the PM is at 0x007F0000) has no mapping of
  its own yet. The dumper adds one: it writes the level 1 page table entry
  0x00700C02 (a 1 MB section, read/write) at virtual 0x410016C0, which is
  the entry for virtual 0x5B000000, then drains the write buffer and
  flushes the TLBs. Checked: flash 0x00700000-0x00700FFF read this way
  matches nem440.326 in all 16 blocks of 256 bytes. So the level 1 table
  is visible at virtual 0x41000000 at this point.
- Virtual 0x59200000 reads flash 0x02400000 (0x02400000-0x029FFFFF), so
  C:'s last block at 0x027F0000 is 0x595F0000. [EMU] from the emulator's
  page tables; on the phone C: read all FF there, which fits the
  `ngflash format` run the day before, and its last block was a real Lffs
  block, see 12.6. The second mapping of the same flash at
  0x59800000 (the kernel's, see ngflash.py) was not used.
- The dumper also reads ROM 0x50000176 (flash 0x176) as ENOS's UART
  set-up does.
- 0x58200000-0x591FFFFF is the ASIC window at 0x0D000000 and reads all FF;
  do not take FF there as flash contents.

### 12.3 The 32 s switch-off and the UEM watchdog [TESTED]

- Any boot that does not reach the normal firmware is switched off 36.0-
  36.2 s after power-on, every time (the original dumper at the reset
  vector, our code in a loop, broken sector 0 checks). Stock firmware
  stays on (60 s and more). This matches the UEM watchdog of the service
  manual (32 s from reset) plus about 4 s before the box reports power.
- Writes to UEM register 0x12 through the serial bus at 0x0C150420 (+0x00
  frame length - 1, +0x02 command 0x32 = write register 0x12, +0x06 data):
  - frame length 15 (16 bits): off at once (2.68 s), whatever the value.
  - frame length 7 (8 bits) is right. Value 2 written repeatedly: off at
    5.12 s, about 2.5 s after the first write. Value 10 written once: off
    at 14.01 s, about 11.4 s after it. So a small value shortens the time
    and the unit is close to 1 s (about 1.1 s if the offset is small).
  - Value 0x20 written every 3-23 s (several patterns, also the kernel's
    own CBUS set-up first, and 0x1F/0x20 alternating every 4.6 s): no
    effect at all, still off at 36.1 s.
  So writing 0x20 does not restart the 32 s time on its own. The stock
  firmware writes only 0x20 to 0x12 (every 2.9 s, see ACCURACY.md) and
  stays on, so it must do something else that keeps the phone on (another
  UEM register, the power key state, or a step the bootstrap or kernel
  does later than 2.6 s). [OPEN] Which one; the emulator can show every
  serial bus write of a normal boot in its first 36 s.

### 12.4 The box as a serial port to the phone [TESTED]

- The end of ufsbox.repower_off() (68 01, 67, 68 00, 68 01, 66, FTDI at
  115200 8N1, A5 answered by C3) leaves the box's FTDI as a plain UART on
  the phone's FBUS line with the phone powered. After that, reading the
  FTDI gives the phone's bytes; nothing else has to be sent. pyftdi's
  WinUSB backend already strips the FTDI's two status bytes per packet.
- The box's own read commands are far too slow for this: 77 FF 80 and
  77 FF 82 sample the line about 10,000 times a second, 77 00 FF about
  5,200 times (a read of n bytes takes about 0.8 ms per byte, or 1.55 ms
  for 77 00 FF); they accept lengths up to at least 0x400 (u24 length).

### 12.5 FBUS UART clock at the kernel's entry [TESTED]

ENOS's divisor for 115200 gives about 78 kbaud at that point: the FTDI
receives the data correctly at 76,923 and 80,000 baud, not at 83,333 or
115,200. ENOS's entry for 230400 gives about 156,800 baud (received with
FTDI divisor 0xC013). The ratio 0.68 fits a 13 MHz UART clock where the
divisor table assumes 19.44 MHz ([ROM] decoded from the table: HARDWARE.md,
"FBUS service port"), so the UART clock is switched later in the boot.
[HYP] for the reason; the rates are measured.

### 12.6 Result

With the 230400 entry and a short pause after each 8 bytes, the phone sends
about 260 KB of real data before the 36 s switch-off (records "NGDB", u32
address, 256 bytes, 16-bit sum; no checksum errors in about 19,000
records). A script swapped the start address in the program block before
each power-on (18 power-ons, about 65 s each) and dumped:
- the PM, 0x007F0000-0x007FFFFF (verified mapping, 12.2);
- 0x00770000-0x007EFFFF;
- drive C:, 0x02400000-0x027EFFFF: all FF (erased by `ngflash format`);
- 0x027F0000-0x027FFFFF, first taken for ENOS's settings, is C:'s last
  Lffs block: C: (Lffs, medint.pdd) is the whole upper half of the chip
  at 0x02000000, 0x02400000-0x027FFFFF (src/core/machine.c). Its header
  has the same layout as the blocks the emulator writes when it formats
  C: (u32 block number 0x3F, then the same 16 bytes from +0x10), and it
  holds data in its first 16 KB (to about +0x9B4) and in its last 32 KB.
  `ngflash format` erases only 0x02400000-0x027EFFFF, so phone C's C: is
  63 erased blocks and this old one.
- The PM at 0x007F0000 is ENOS's permanent memory (PMM): it starts with
  F0 F0 F8 FF 02 00 "PMMCAT", as the block the emulator writes there on
  its first boot, and holds records F4, item (u8), sub-index (u16 LE),
  55 FF FF FF, length (u16 LE), a second u16, then the data. Phone C's
  has 99 records of 19 items, among them item 0xD4 with sub-indexes 0
  and 1 (8 bytes each) and no sub-index 3. [ROM] ENOS's lookup of the
  AUX start-up reason at 0x516689D4 (flash 0x2689D4) is a Thumb call with
  r0 = 0xD4 (item), r1 = 3 (sub-index), r2 = 0 (offset), r3 = 2 (length)
  and a buffer on the stack; the writer just above it (0x5166899C) uses
  the same item, sub-index and length. So the reason is item 0xD4
  sub-index 3, 2 bytes, and it is missing on phone C: the lookup answers
  0x11 (not found) and ENOS uses 100. EStart then puts a RAM drive on an
  unmountable C: instead of formatting it (it formats only for 105), and
  Starter stops because C: is not flash. That explains why phone C still
  starts to a white screen after `ngflash format`: on a real phone with
  no 0xD4/3, an erased C: is never formatted. [EMU] Given a PMM with the
  record 0xD4/3 = 105 alone, the emulated phone formats C: and replaces
  the record with 100: a one-shot request. The emulator writes that PMM
  on a fresh install only, so an erased C: under an existing PMM starts
  to a white screen there too. [HYP] for the screen; the record and the
  code path are read.
A dump is a backup and a way to get at files; writing it back is possible
with ngflash's block format, but the PM belongs to the one phone it came
from and was not written back.

### 12.7 Box trouble seen once [TESTED]

After about 20 flashes in a row, programming the first block failed three
times with box answer 08 72 after about 4.7 s (normally E3 72 in 10 ms),
while the boot ROM, loader, MSID and all erases still worked. A USB port
reset of the box (libusb reset of the WinUSB device, then opening it
again) cleared it without touching the phone: the next flash worked. So
it was a state of the box or its USB link, not the phone.

### 12.8 UFS's "Format User Area" [FILE: UFS's code in the memory dump]

UFS does not erase a flash range for this. It talks FBUS to the phone's
running software and lets the phone format its own file system, so the
"user area" is whatever the phone's file system driver covers (C:,
0x02400000-0x027FFFFF, 12.6), not a range UFS knows. Routines 0x4B668C
and 0x4B7184 (base 0x400000), with the FBUS frames UFS keeps at
0x55BBC8 on (each: 1E 00 10, type, u16 length, payload, frames left 01,
sequence):

1. Type 0x15, payload 00 06 00 02 00 00: ask the phone's mode; wait up to
   3 s. Byte 4 of the answer is the mode.
2. If the mode is not 5, "Init Local Mode ... Changing Mode" (0x4B4544):
   type 0x15, payload 00 06 00 01 05 00, which sets mode 5 (LOCAL, the
   service mode), and waits for the phone to come back. Other templates
   there set modes 1 and 4.
3. Type 0x6D (file system), payload 00 09 00 78 00 41: format; wait up to
   30 s. 0x4B7184 sends type 0x58, payload 00 0B 00 07 06 00 instead and
   then waits up to 180 s. Neighbouring 0x6D templates: 00 09 01 F0 02 00
   and 00 09 02 44 00 00.
4. Up to three tries; the answer bytes decide "User Area Format Ok" or
   "Failed".

So a service format needs a phone whose software runs and answers FBUS.
It never writes the PM itself; whether the phone's software sets the
start-up reason (item 0xD4/3) on the way is [OPEN]. The mode numbers
are those of 12.9. ngflash's `format`
is a raw erase of C: instead, which a phone formats only with reason 105
(12.6). Since the box passes FBUS straight through after its power-on
sequence (12.4), these frames can be sent with the box too (12.9).

### 12.9 The phone's mode, and UFS's "Reboot in Normal Mode" [TESTED]

UFS's tick box "Reboot in Normal Mode" ("Init Normal Mode ...", routine
0x4B4B3C) writes no flash and sends no box command. It sends two FBUS
frames to the phone's running software, through the box's pass-through
(12.4), which `ngflash.py normal` now does too:

1. Mode read: type 0x15, payload 00 06 00 02 00 00. The phone ACKs
   (type 0x7F) and answers type 0x15, payload 06 27 00 65 m m. m: 1
   normal, 4 test, 5 local (UFS's templates set exactly these three).
2. If m is not 1, "Changing Mode": type 0x15, payload 00 06 00 01 01 00
   (01 04 and 01 05 set test and local). The phone answers 06 27 00 64
   00 00 and restarts.
3. UFS then waits for frames from the phone (0x4B814C reads any frame).
   ", don't Startup" and ", no SIM Card" are only the names it gives a
   step that failed: no answer to the mode change, and no first frame
   after it. They are not a status the phone reports.

Seen on a NEM-4 on the Twister (phone C, 2026-12-22, three times):

- About 3 s after the box powers it, the phone broadcasts type 0xD0
  (payload 01 then 01 E0 00, power-up) and type 0x15 with 00 27 00 C0
  05 04 01: its mode, 5. On the box a phone starts in local mode,
  [HYP] because its battery-type line (BSI, HARDWARE.md) reads as a
  service jig there, not as a battery. Local mode never starts the user
  interface, so a phone on the box shows nothing of its screen state.
- The phone sends nothing more on its own, in either mode.
- Frames from the PC reach the phone only after the FTDI's 115200
  divisor is set again after the box's power-on sequence; before that,
  the same frames went unanswered. Why is [OPEN].
- After the mode change: answer 06 27 00 64 00 00, about 20 s later the
  power-up frame again, and the mode read then gives 1, normal. The
  phone stays powered and keeps answering FBUS.
- The phone always starts in local mode again at the next power-on from
  the box: the mode is not kept.
- A version request (type 0xD1, 00 03 00) got 03 00 00 06 AB CD EF AB
  CD EF: [OPEN] whether the request was wrong or the phone has no
  version text to give in this state.

For the emulator: the first frames a phone sends at start-up, and its
answer to the mode read, are what a service tool sees; the mode is the
start-up reason's local/test/normal split (HARDWARE.md, the BSI ranges).

### 12.10 Which PhoNet resources a NEM-4 answers over FBUS [TESTED]

FBUS type = PhoNet resource; the payload is ISI: 00, transaction id,
00, message id, data (UFS's frames have the same layout, 12.8 and 12.9).
The answers to 12.9's MTC requests carry the usual ISI MTC ids: 0x02
state query, 0x65 its response, 0x01 state request, 0x64 its response,
0xC0 the state indication the phone broadcasts at start-up.

Sweep (phone C, 2026-12-22, read-only): to every resource 0x00-0xFF,
the common message COMM_ISI_VERSION_GET_REQ (payload 00 06 00 F0 12 00),
every frame from the phone ACKed (type 0x7F, payload type and the frame's
sequence & 7). Without ACKs the phone sends each answer three times and
falls behind. A server answers F0 13 (its ISI version, 2 bytes) or F0 01
(COMM_SERVICE_NOT_IDENTIFIED_RESP: it is there, but has no version
message); a missing resource gives no answer.

| Mode | Resources that answer |
|---|---|
| local (5) | 08, 09, 0B, 14, 15, 17, 19, 1B, 1C, 1F, 23, 35, 38, 3A, 3E, 43, 53, 54, 59 |
| normal (1) | the same except 59, plus 01, 02, 03, 06, 07, 0A, 16, 31, 32, 3C, 60 |

Resource 0x09 answers F0 12 FC instead (an echo, [OPEN]); D1 answers
with type D2 as for the version request in 12.9. The ones that only
normal mode starts are the cellular servers (0x01 call, 0x02 SMS, 0x06
supplementary services, 0x0A network, 0x31 GPRS, 0x32 GSM stack:
[HYP] by the usual ISI numbering). Every resource that answers belongs to
ENOS, the cellular side: no answer depends on Symbian, so FBUS shows
how far ENOS got (normal mode, with its radio servers), not whether
Symbian's user interface started or a white screen is gone.

Caution: in three of four sweeps the phone restarted (a power-up frame
type 0xD0, then MTC state 0xC0) some seconds after the requests to
resources 0xE0 and up. Left alone in normal mode it ran for 345 s
without a restart, so those resources, not the phone, caused it; sweep
only 0x00-0xDF.

### 12.11 `ngflash.py diag` [TESTED]

Writes no flash and presses no key. Powers the phone on through the box
and checks over FBUS how far its firmware starts, with an OK or FAIL per
step:

| Check | What a FAIL points to |
|---|---|
| (--flash) boot ROM answers, loader runs, 3 flash chips (0001 257E 2502 0040 on chip selects 0, 2, 4) | the chip set, the flash, or the service connection itself |
| start-up frames: D0 (power-up) and 15 (MTC state) within 8 s | firmware that does not get to ENOS's FBUS driver |
| answers the mode read | ENOS's MTC server not running, or the PC-to-phone line |
| ENOS servers in local mode (12.10's list) | a server that fails to start |
| restarts into normal mode | a phone that cannot leave local mode |
| cellular servers start (12.10's normal-mode list) | the cellular side (DSP, RF) stopping ENOS's start-up [HYP] |
| ADC (energy management server, HARDWARE.md): VBAT 3000-5000 mV, battery temperature 253-333 K; BSI and the other channels shown | a supply, battery or sensor fault [HYP] |
| stays up: no D0 and every mode read answered for --watch seconds | a restart loop or a switch-off |

It also logs the raw answers to two gnokii DCT4 read requests (battery
level, 0x17 0A 02 00; RF level, 0x0A 0B 00 02 00 00 00) without decoding
them. --full asks every resource 0x00-0xDF instead of the list.

What it cannot see: the screen, Symbian's user interface (no FBUS answer
depends on it), and regulator outputs that nothing reads back.

Phone C (white screen; clean C: written, 12.6) passes every check: the
fault, if one is left, is after ENOS, in Symbian's start-up. (It was
not: phone C works again, 12.12.)

### 12.12 Phone C revived: cause and fix [TESTED]

Phone C works again: on 2026-12-22, started from its own battery, it got
past the white screen and asked for the PIN.

- Cause: C: would not mount. After the dumper runs and our `ngflash
  format` (an erase of 0x02400000-0x027EFFFF that left C:'s last Lffs
  block, 12.6), C: was 63 erased blocks and one old one. EStart formats an
  unmountable C: only for the AUX start-up reason 105, and phone C's PM
  has no 0xD4/3 at all, so ENOS used 100: a RAM drive on C:, Starter
  stopped, white screen. Its firmware (stock, flashed by us, section 9),
  the PM and the hardware were fine (12.11: every diag check passed).
  Phone C had a white screen before any of our work too; whether a C:
  that would not mount caused that one is not known, as C: was erased
  before it was dumped.
- Fix: a clean C: that the emulator formatted on its first boot (V4.03,
  nem440.326), written over all of 0x02400000-0x027FFFFF with ngflash
  (log ngflash-flash-20261222-121726.log: 32 erases, 230 blocks of 8 KB,
  P_Data). Raw image md5 15d5d828abc0b50220c9aa4f059fa7b3, about 1.5 MB
  used. It mounted, and the phone started Symbian's user interface.
- So the emulator's Lffs format of C: is accepted by a real phone, and the
  PMM first-boot model holds (src/core/machine.c, ACCURACY.md "C:
  drive"): without the 105 request an erased C: is never formatted, and a
  formatted C: needs no request at all.
- Recovery recipe, with `ngdump.py cdrive`: tools/ngflash/README.md, "A
  phone with a white screen". `ngflash format` warns about it.

## 13. Reading the firmware from the memory card, no flash writes (2026-12-22)

ngdump (section 12) writes three flash sectors and puts them back from
Nokia's files, so it suits only a phone whose firmware is in a released
file. For a phone whose firmware has no other copy, `device/ngromdump`
reads it without writing flash and without the box; usage in
tools/ngflash/README.md, "romdump".

- How it starts: S60's apparc loads every `?:\system\recogs\*.mdl` at
  boot, the memory card's too. `ngromdump.mdl` recognises nothing; it
  starts `E:\ngromdump\ngromdump.exe` in a process of its own and
  returns, unless `E:\ngromdump\started.txt` or `done.txt` is there.
- What it reads, in user mode: the EKA1 ROM is mapped readable for user
  code. Three windows ([ROM] HARDWARE.md, "Bootstrap sequence"; [DEV]
  the first two are readable from user mode on a phone, ENOS's window is
  not):

  | Window | Bytes | Flash behind it |
  |---|---|---|
  | 0x50000000 | 0x011C0000 | 0-0x9FFF; 0x50A000-0x816FFF (moved by the bootstrap; 0x800000 is chip 0 again, so 0-0x16FFF); 0x317000-0x6FFFFF; 0x02000000-0x023FFFFF; 0x04000000-0x046BFFFF (V4.03; romdump takes the end of the moved part, 0x317000 here, from the dumped bootstrap) |
  | 0x51230000 | 0x00140000 | 0x04730000-0x047FFFFF, then 0x00700000-0x0076FFFF (language pack) |
  | 0x51400000 | 0x00500000 | 0-0x4FFFFF (ENOS's window; supervisor only: it stops after 64 pages) |

- Faults: a helper thread copies page by page and reports its progress;
  a page that faults kills only that thread (KERN-EXEC 3), is filled with
  FF and logged, and the dump goes on, at most 64 such pages a window.
  [EMU] About 770 faulting pages in a row (an 8 MB ENOS window read from
  user mode before the emulator checked permissions, flash 5-8 MB not
  mapped there) once ended in a restart (reason 26). The log has
  a CRC-32 of every 64 KB.
- Coverage [DEV, EMU V4.03]: every page of the MCU file's areas
  (0-0xFFFF, 0x10000-0x6FFFFF, 0x02000000-0x023FFFFF,
  0x04000000-0x046B4FFF) and the language pack's (0-0xFFFF,
  0x04730000-0x047FFFFF, 0x00700000-0x0076BFFE) except flash
  0x17000-0x316FFF: the rest of the coded DSP area (0xA000-0x2B2FFF) and
  what follows it up to the moved part. Only ENOS's window shows that, in
  supervisor mode. The two views of chip 0 agreed, and in the emulator the
  pages matched the installed image except the PM, which the running
  phone had changed.
- Reading 0x17000-0x316FFF without writing flash needs kernel-side code:
  device/ngpeek's dump (a driver's factory function, supervisor mode).
  With a line `card` in its ranges.txt it writes its driver and DLL to
  the card's `E:\System\Libs\` instead of C: (which is flash). When
  `E:\ngpeek\ngpeek.exe` is on the card, ngromdump runs it after its own
  windows (writing that ranges.txt, `dump 51400000 500000`, when there
  is none) instead of trying ENOS's window from user mode, so one boot
  reads everything. [DEV] Phone C (V4.03), 2026-12-22: the driver loaded
  from the card and flash 0x10000-0x30FFFF came out in 20 s, every byte
  equal to the decoded MCU file. [EMU] V4.03, the whole card: every page
  of both files' areas, all views agreeing, and the bootstrap's ROM
  check MD5s match the assembled image (romdump checks them). The PM (0x7F0000) and 0x770000-0x7EFFFF
  come along through the 0x50000000 window. Drive C: (0x02400000 on) is
  not mapped; ngdump or a file copy reads that.
- The emulator needed chip 0's mirror at 0x00800000 for it (machine.c):
  without it a read of ROM 0x50300000-0x50316FFF stopped the emulator.

What a dump does not give, for turning it into flash files for another
phone:

- The files' header fields, among them D3 (64 bytes, sent as message 17
  before an erase): they are not in the readable flash, so a rebuilt file
  has to reuse a released file's. [DEV] A phone's loader acknowledged a
  D3 with one byte changed exactly like the right one (`ngflash msid`,
  writes nothing), so D3 is not checked when it arrives.
  [DEV] It is checked later (phone C, a NEM-4 with V4.40, 2026-12-22).
  The three sectors 0-0xFFFF, 0x320000-0x32FFFF and 0x46B0000-0x46B4FFF
  of V4.03's MCU file were flashed with the last byte of D3 changed. The
  erase, the programming and P_Data (message 18) all ended OK, but the
  phone then did not start: no start-up frames and no answer over FBUS
  (`ngflash diag` twice, a 45 s `listen`). The same three sectors with
  the right D3 were flashed straight after (same data, same steps), and
  `diag` passed at once: normal mode, cellular servers, no restart.
  So the phone keeps D3, something derived from it or a verdict on it,
  and refuses to start on a mismatch. Neither D3 nor its first or last
  16 bytes are in the flash a dump can read, so where it is kept is
  [OPEN]. Also [OPEN]: what D3 is checked against. If it signs the data
  (the areas or a digest of them), a rebuilt file needs a D3 that fits
  its contents, which only Nokia can make, and a firmware that no
  released file matches cannot be flashed this way. If it signs only the
  header or is checked against a fixed value, a released D3 would do.
  [DEV] 2026-12-22, phone C: the same three sectors with the right D3
  and one data byte changed (flash 0x7F, 00 to 01, in sector 0's zero
  bytes 0x20-0x7F that nothing reads and no MD5 covers; data block
  checksums fixed, header fields unchanged): programming and P_Data OK,
  and the phone started: `diag` showed start-up frames, ENOS servers,
  normal mode and no restart (cellular servers failed in the first run
  and passed in the second). Stock restored, `diag` all OK. So D3 does
  not sign all programmed data: a released D3 with changed contents can
  still start. [DEV] 2026-12-22, phone C: a whole firmware rebuilt from
  a dump (V3.46, `romdump.py files` with V3.47's files as the pattern,
  so V3.47's D3 and header fields, contents different almost everywhere
  and inside the MD5 ranges, MD5s matching) was flashed, MCU file and
  language pack, 2420 blocks and P_Data OK. The phone started on its
  battery, *#0000# shows V3.46, and its IMEI (*#06#) and start-up to the
  PIN prompt and idle screen work: it kept its own security record. So D3 does not sign the programmed data; it is
  checked (a changed D3 stops the phone), most likely against the header
  fields. A released D3 of the same layout does for any contents.
  (The box stopped answering in three earlier tries, an erase step with
  status e3 and two writes with 0872, at different addresses; after
  unplugging and replugging it the fourth went through.)
- The coded DSP area: the files hold flash 0xA000-0x2B2FFF coded, a phone
  reads it plain (section 10), and a dump from user mode lacks most of it
  (above). [DEV] The flash itself holds it coded, as in the file: chip
  0's alias at 0x00800000 shows the coded form (docs/HARDWARE.md, step
  9). The coding depends only on the address, not on the key words at
  0x174: it decodes V3.47's file too (area end 0x2B1000), and V3.47's
  main MD5 then matches. So an image from a dump is coded back the same
  way. fwtool and the emulator take the end from 0x174 (key id 0xBC4 or
  0x11C4, end up to 0x2B3000).
- A complete image becomes a pair of files with `romdump.py files` (tools
  README): a released pair of the same layout gives the C8 areas, header
  fields, D3 and Bluetooth block; an area is made longer where the ROM
  checks cover data past it. [EMU] The dev unit's V3.46 image, with
  V3.47's files as the pattern (its language pack is 4 KB longer): the
  pair unpacks to the image again byte for byte, installs, and boots to
  the idle screen. Its D3 is V3.47's, and a phone takes it (above).
- Per-phone data: sector 0's security record (0x12C-0x163) and the PM
  belong to the phone that was read. They stay out of anything flashed to
  another phone, and out of the repository.
- The Bluetooth module's firmware (the MCU file's block 0x25) is not in
  the phone's flash windows; a rebuilt file reuses a released one.

## 14. The dev unit: a NEM-4 with V3.46 (2026-12-22)

Michael's dev unit starts on its own battery and was taken for a regular
NEM-4 with a custom firmware. It was only ever read: no erase, no
programming, no mode change, no PM write. Its MSID, IMEI, security record
and PM are not given here, and its dump stays out of the repository.

**Result.** The hardware answers like a production phone, and the firmware
is not a custom build as far as the comparison below can tell. It is V3.46
of 30-09-2003, the Europe/Africa variant of the release that we have as
V3.47 of 13-10-2003 for the Americas. We have no Nokia package of V3.46, so
the dump is our only copy of it.

### 14.1 On the box [TESTED]

- Boot ROM: ASIC ID 0082. It takes Nokia's normal loader and algorithm, as
  phone C does.
- Flash: 0001 257E 2502 0040 on chip selects 0, 2 and 4, as on phone C.
- Start-up in local mode: the power-up frame (D0) and the MTC state
  report (C0 05 04), and nothing else on FBUS.
- ISI version request to resources 0x00-0xDF in local mode: the same 19
  resources as in 12.10 answer, with the same answers. No extra test server shows up. Normal mode
  was not tried, because that takes a mode change.

### 14.2 The dump [TESTED]

- ngromdump (section 13) ran from the memory card. It also starts while
  the phone asks for a SIM card. It read the main ROM and the
  language pack from user mode, each but for its last 64 KB. ENOS's window
  was refused after 64 pages.
- ngpeek, with its driver on the card, then read flash 0x000000-0x4FFFFF in
  supervisor mode: 5 MB in 33 s, result 0.
- Together they cover every page of the firmware files' areas. All
  overlapping reads agree, and both ROM check MD5s in sector 0 match.
- [EMU] The assembled image boots to the idle screen.

### 14.3 What is in it [FILE]

`*#0000#`, sw.txt and langsw.txt say V 3.46, 30-09-2003, NEM-4; lang.txt
says 02; the languages are 01, 02 and 03 (English, French, German).

Compared with V3.47 (nem434.7c5 with the language pack nem434.740, whose
languages are 10, 51 and 83):

| Flash | Difference |
|---|---|
| 0-0xFFFF | the words at 0x84-0x89, 0xA8-0xAB and 0xC9, the security record (blank in Nokia's files), the ROM check entries at 0x8F05-0x8F2F |
| 0x10000-0x6DFFF | none |
| 0x6E000-0x314FFF | mostly the same code, 12 or 16 bytes higher than in V3.47, with its addresses changed; not compared function by function |
| 0x315000-0x6FFFFF | 919 bytes, most of them in 0x318904-0x31E7AD |
| 0x02000000-0x023FFFFF | none |
| 0x04000000 on | none up to 0x045FDFFF; different from 0x045FE000 to the end |
| 0x04730000 and 0x00700000 on | the language pack: other languages |

The layout is V3.47's: main ROM size 0x11B0000, moved part up to 0x315000,
coded area up to 0x2B1000. V3.30 and V4.03 end those elsewhere.

On drive Z: (1523 files) 19 of the files that both versions have differ,
and the rest of the difference is language files. The 19 are:

- region settings and data: emergency number 999 (911 in V3.47), the menu
  picture euro.mbm (us.mbm), the bookmarks, number grouping, no OFOTO image
  server;
- fmradio.app with its icon and pictures, and screencapture.app;
- version and language texts, and libraries where only addresses, a build
  number or a few bytes differ (ecust.dll, elocl.loc, nosdriver.ldd,
  nosstarter.ext, t9french.dll).

Compared with V3.30 (28-08-2003, nem433.0c1 with nem433.002): the list of
files on Z: is exactly the same, and so are the languages, the region
settings, the bookmarks, euro.mbm and the FM radio's pictures. 591 files
differ in content, as between any two versions. So everything regional that
sets V3.46 apart from V3.47 was already in the released V3.30, and no file
was found that belongs to neither. [HYP] Nokia built V3.46 as an ordinary
release for that region; whether it was ever released, and what makes the
phone a dev unit, is [OPEN]. An earlier reading, that a changed block of
about 650 KB at the end of the main ROM (0x045FE000 on) was a custom part,
does not hold: [HYP] files of other sizes on Z: move what follows them.

### 14.4 On another phone [TESTED]

`romdump.py files` turned the dump into an MCU file and a language pack with
V3.47's files as the pattern, without the security record and the PM. Phone
C took all 2420 blocks and P_Data, at the fourth try (the box had stopped
answering in three, section 13). `*#0000#` then showed 3.46, `*#06#` phone
C's own IMEI, and it started to the idle screen. In the `diag` run right
after the flash every check passed but "stays up": two mode reads went
unanswered, without a restart.

What this phone taught us about D3 and the coded area is in section 13.

## 15. An N-Gage QD on the box (2027-01-01)

A dead QD with a white screen, on the Twister.

- [DEV] The boot ROM answers ASIC ID 1081. w3_2nd.fia with the CB block of
  RH2946.0C1 runs, and w3_amd.fia (its name, "WD2 ALGORITHM", is the MCU
  file's first C3) runs with a chip table of two entries and reads the MSID.
- [DEV] Flash report: chip select 0 0001 007E 0016 0111, chip select 2
  0001 277E 2702 0111, 4 and 6 empty. ENOS's own table of parts in RH2946.0C1
  has both.
- [FILE] The algorithm's part table is plain, from payload byte 68: 16 bytes a
  part (maker, device, ...), ended by 1111 1111. w3_amd.fia, w3_amd_b.fia and
  s2_amd_b.fia have the same 15 parts, 0001 007E among them, 0001 277E not.
  Samsung's 00EC 22F8 and 22FA, which another QD has, are there. An
  erase on this QD's second chip answers 94 02 07, the "940207" of section 7.
- [DS] The two chips are Spansion's S29NS128J (007E 0016) and S29NS064J (277E
  2702): one data sheet, the same commands, 64 KB sectors and four of 16 KB at
  the top.
- [DEV] The table is not part of what the phone checks. With 267E in the row of
  another 64 Mbit part changed to 277E (one byte; 257E and 437E have the same
  parameters) w3_amd.fia erases the second chip, 128 KB in 0.98 s, takes
  blocks for it and erases them again. ngflash does this by itself.
- [FILE] D4 in the QD's MCU file names 0082, 1080 and 1081.
- [DEV] Powered through the box for 75 s, the phone sent nothing but a 00
  byte at 38 s, [HYP] as the UEM's watchdog switched it off. Its screen
  stayed dark there; on its battery it is white (owner's report).
- [EMU] V4.60 does the same, a white screen and off at 36.2 s, with the serial
  bus held (`cbus all low`) and with one changed byte in the main ROM, whose
  MD5 the bootstrap then rejects. The picture does not tell a blocked bus from
  damaged firmware.
- [DEV] RH2946.0C1 and RH2946.0S5 (2415 blocks) went on without an error in
  7.3 minutes. The phone then starts in local mode: type 0xD0 at 3.6 s, its
  MTC state at 7 to 10 s, later than a NEM-4, and no switch-off in 75 s. So
  its firmware had been damaged. Its sensor answers, too: [EMU] with a silent
  one V4.60 resets every few seconds in local mode as well.
- [DEV] Set to normal mode it restarted every 16 s. The MCU file's areas
  include drive C:, so flashing it erases C:. [EMU] V4.60 with an erased C:
  and a PM from an earlier start restarts again and again as well; with the
  C: of that earlier start it runs. [DEV] With a clean C: from the emulator
  (`ngdump.py cdrive`) the loop was gone: one restart, state 3, and 36 to 48 s
  after the request state 1, normal.
- [OPEN] In normal mode it stopped answering FBUS 75 to 81 s after power-on,
  three times; the emulated one goes on answering. Whether it was off or only
  silent was not seen.
- [DEV] Off the box, on its own battery, the phone starts again and
  stays on for more than two minutes (owner's report, 2027-01-01).
- [OPEN] It then hung in the time setting of the first start, where no key
  did anything (owner's report). [HYP] The silence above may be the same hang.
  Calls were not tried yet.
- [EMU] With the same clean C: V4.60 goes through that time and date setting to
  the home screen, with the SIM card missing or the current sensor silent, too.
- [DEV] In local mode the phone answered for all of 168 s, VBAT, temperature
  and charger readings steady. In normal mode the same readings are good up
  to the last answer.
- [DEV] The QD does not start with changed code. One byte of unused padding
  changed, at flash 0x585980 or in the coded area at 0x20000, and the ROM MD5
  at 0x8F18 made to fit: no start-up frame, no answer. With Nokia's two sectors
  written back it starts. The emulator takes such an image, and a NEM-4 does
  (section 12.1). [HYP] The QD checks the MD5 table itself.
- [DEV] After the last answer in normal mode the line stayed quiet for 57 s,
  without the 00 byte of a watchdog switch-off, which would have come after
  36 s. [HYP] So ENOS still runs, and only its serial port is silent.
- [EMU] One key held down from the time dialog on (`key ... stuck`) keeps
  the other keys from working there, all but the pencil key, which changes
  nothing, and the power key, which switches off. The field tells some of them
  apart: a digit fills in, C empties it, up and down change the hour, left
  and right move the mark, and OK, Send and the press of the rocker go on to
  the date and stop there. Not this QD's fault,
  see the next entry.
- [DEV] Owner's report, 2027-01-01: some keys did work, the phone got as far
  as the menus, and PhantomOS had the same fault on it. So it is neither the
  time setting nor the keypad. PhantomOS runs without Symbian and, on a QD,
  without ENOS, which leaves little but the hardware. [HYP] Something both
  use: the flash or RAM chips, the processor, their solder joints or their
  supply. Which one is open; local mode, with less running, did not show it.

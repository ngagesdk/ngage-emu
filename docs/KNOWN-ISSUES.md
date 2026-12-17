# Known issues

These are problems seen when running the phone, kept here until they are fixed.
Each entry says what was seen and what is known about it. A cause marked [HYP]
is a guess that has not been checked against the ROM.

## *#06# shows ???????? instead of the IMEI

Typing `*#06#` opens the IMEI note, but it shows question marks instead of the
virtual phone's IMEI (set with `ngage-emu imei`).

- [HYP] The phone does not read the IMEI from where the emulator stores it. On
  this phone generation the IMEI is held in the cellular side's protected
  memory and is fetched over PhoNet. Question marks mean that request got no
  answer or a refusal. To fix this, find the request in the ROM and answer it
  with `m->imei`.

## Ring tone volume is a guess

ENOS tells the cellular DSP the profile's volume level (resource 0xF3,
sub-block 1), but how the DSP turns it into gain is in the DSP's own
code, which is not emulated. The stand-in plays DevSound's stream 3 dB
quieter for each level below 10. The audio path the phone sets through
ENOS's audio server (resource 0x0B) is not applied. Loud passages of some
tunes are clipped by the phone's own MIDI mixer (MiniBAE), before the
DSP. To fix this, emulate the cellular DSP (see `docs/ACCURACY.md`).

## Only a simulated network, without SACCH

The cellular DSP stand-in simulates one GSM cell (`src/core/cell.c`): ENOS
synchronises to it, camps, reads its system information and registers. The
cell assigns an SDCCH, accepts the location update and releases the channel,
and ENOS writes the new location area to the SIM. Once camped, the cell
reports a received level of -60 dBm each multiframe, and the home screen
shows full signal bars and the SIM's service provider name, "EmuTel" (the
test network itself has no name, so without it ENOS shows "001 01"). There is
no SACCH, so nothing is measured in dedicated mode, and there are no calls
or SMS. What follows is how this was found and what is still missing.

What is known of ENOS's layer 1 (the `Ph_*.c` files) [run with the phone]:

- Its traffic with the DSP is PhoNet resource 0xF0 over the MDI rings. At
  start-up (~887M cycles) it sends one 174-byte F0/0x56 (built in
  `Ph_m2d.c`, 0x515D1F80); F1/0xA0 and F2/0x0A come just before. That
  F0/0x56 is the cell search's first command (below).
- The DSP's F0 messages reach `Ph_ctrl.c` (0x514DAAE0 on) as event 0x1802,
  laid out `02 18 | length | message id | payload`. Each state of the
  state machine waits for an event, checks it is 0x1802 and compares the
  id byte at 0x800C91A4; ids tested somewhere are 0x80, 0x82-0x84,
  0x86-0x8C, 0x8F, 0x90, 0x93, 0x9D, 0x9E and 0xA0-0xA3. For 0x80, the
  frame dispatch (0x515DC930) reads payload byte 0 as a sub-type, bit 0
  of byte 2, and bytes 3-5 as the TDMA frame number (see below).
- An experiment sending F0/0x80 sub-type 0x50 every 4.615 ms after F0/0x56
  is taken: each becomes an internal event 0x03FA, `Ph_rph.c` runs, ENOS
  stops sending the link check, and the phone stays up. Sub-type 0x50
  frames are read only up to payload byte 7 (sub-type, flags, frame
  number, a 16-bit value at bytes 6-7); they carry no measurements.
- Answering F1/0xA0 with id + 1 and a zero payload stops layer 1 before
  F0/0x56: a wrong answer stalls it, so answers must be decoded, not guessed.
- ENOS has about 24 layer-1 commands for the DSP, F0 ids 0x03-0x5A, all
  built in `Ph_m2d.c` (0x515D1E18-0x515D3A00) and sent mostly from
  `Ph_ctrl.c`'s state machine; F0/0x56 is the only one sent at start-up.
- F0/0x86 from the DSP with payload byte 0 = 0x80 (handler 0x515DD544,
  internal event 0x14) is taken as the DSP's start-up acknowledgement:
  sent after F0/0x56, ENOS answers with F0/0x1B carrying a 23-byte LAPDm
  frame (`01 03 01` then 0x2B fill), priming the uplink.
- ENOS's trace points (0x51529098, r0 = module << 16 | event) show the
  sequence. The cell search is `Ph_cssh.c`'s state machine (0x515DA79C,
  state halfword at 0x8000B974, 11 states, table 0x515DA7C8). Its result
  tells `Ph_ctrl` what to send, through the request's byte +6
  (0x514D8E0E on): 0 = F0/0x56, synchronise to a carrier (0x514D99B8 ->
  0x515E4990),
  1 = F0/0x55 (0x515D1EE0; payload a flags byte and a table value chosen
  by the request's type, here `03 05 00 00`), 2 = F0/0x4B (0x515D2088;
  here `03 01 00 00`), 4 = nothing yet.
- The first search does start, at ~887M cycles: `Ph_ctrl` passes event 1
  twice, then event 0, which moves the search from state 8 to state 5 and
  sends F0/0x56. F0/0x56 asks for one carrier to be synchronised to: its
  payload is a flags byte (`01`), a byte, the 16-bit ARFCN (0 here: there
  is no stored list, `*0x800CD8D0` is empty) and 160 bytes of 0xFF
  (0x515E49D0 fills it and sets the count of expected results,
  0x800CD870, to 1). In state 5 `Ph_ctrl` waits (0x514D8AD0) for the
  DSP's ids 0x87 (ignored), 0x89, 0x80, 0x8A and 0x8B. RR's later request
  (~915M, event 3, "find the last serving cell") needs a stored last cell
  (`*0x800CD884` matching `*0x800CD8D0`); this flash has none, so it is
  left pending (result 4).
- The answers, found with an experiment in the stand-in and now made by
  `cell.c`:
  - A frame message (F0/0x80) of sub-type 0x40 is the synchronisation
    result. Taken while the count is non-zero (0x514D8B88), it goes to
    `Ph_cpdh.c` (0x515E4580): frame byte +06 bit 0 clear means success,
    +07..+09 the frame number, +0A..+0B the ARFCN, which must be the one
    asked for (the carrier list has no other entry), +0E..+11 the
    synchronisation data (read at 0x515E1DF0, likely BSIC and timing).
    Success sets the carrier's status to 4 (byte +0E of its entry, high
    nibble; 0x515E46CC).
  - With status 4 ENOS starts to camp (0x514D8C08): it starts the
    broadcast reader (`Ph_si.c`, 0x515E1100) and sends F0/0x02, a 52-byte
    serving-cell set-up (`04 13 03 00 00 00 00 50 50 …`), then waits
    (trace 0x325) for F0/0x89 whose payload byte 0 bit 0 matches a toggle
    in the struct at 0x800CD748 (+6 = 1, +7 = the toggle; `89 01` is
    taken). After it, RM, MM and RR run (trace modules 0x7F, 0x82, 0x8F)
    and `Ph_ctrl` waits in state 0x27 for the broadcast channel. Without
    it, a timer runs out about 4.9 s later (~1395M cycles) and the search
    moves on to its next command, F0/0x55.
  - Broadcast blocks are frame messages of sub-type 0x50. The frame
    dispatch indexes its table (0x515DC980) by sub-type - 0x50, one entry
    per value: 0x50 -> 0x515DCC0C, 0x51 -> 0x515DD8D8, 0x60 -> 0x515DCD30,
    0x61 -> 0x515DD97C, 0x70 -> 0x515DCEF8, 0x71 -> 0x515DD804, 0x80 ->
    0x515DCEBC, 0x91 -> 0x515DD79C, 0xA0 -> 0x515DCECC, 0xB0/0xB1 ->
    0x515DCEBC. A sub-type 0x60 block (the paging and access-grant channel,
    0x515DCD30, dropped while the mode word at 0x800CD4B4 is 0 or 4) whose
    message type is a system-information type and whose frame number mod
    51 is at most 9 is relabelled 0x50 (0x515DCBD0). The block layout is:
    payload byte 0 sub-type, 1 must equal byte 1 of F0/0x02 (0x13), 2 bit 0
    set for a failed decode, 3-5 the frame number, 6-7 the ARFCN, which
    must be the serving cell's, 8-9 not read, 10-32 the 23-byte LAPDm
    block (pseudo-length, protocol discriminator 6, message type, body).
    0x515DCC0C passes it on as event 0x809 to RR, whose decoder
    (`Rr_si_decoder.c`, 0x5168BE38) checks the discriminator and copies the
    message.
  - With SI1, SI2, SI3 and SI4 sent once each (frame numbers with TC 0-3
    and mod 51 = 2), `Ph_ctrl` reconfigures the cell: it sends a second
    F0/0x02 (`04 13 03 09 00 00 00 10 60 …`) and enters state 0x25, where
    it waits for F0/0x89 again, with the toggle flipped (`89 00`). An
    experiment broadcasting SI1-SI4 by TC and empty paging blocks (Paging
    Request type 1, no identity) every 51-multiframe, and answering each
    F0/0x02 with the toggle, gets ENOS through cell selection: the search
    ends (state 5 -> 8), ENOS sends F0/0x46 (`32 10 32 10 00 01 FF FF`),
    F0/0x0F (the neighbour list, `84 00` then 0xFF fill) and more
    set-ups, RR, RM and MM run their procedures (MM traces 0x138-0x1AF),
    and RR starts a random access: F0/0x1F (`00 04 05 FF …`) and F0/0x0C
    (`00 00 00 6A …`, likely the access burst), after which `Ph_ctrl`
    waits for DSP id 0x84 (0x514C965C). Answering 0x84 makes ENOS send a
    second burst (`00 01 09 02 00 37 …`) and, with no reply on the access
    grant channel, RR gives up the access (traces 0x8F0090-0x8F009F) and
    goes back to idle. F0/0x1F gives the random access value's fixed
    bits and the number of random bits; F0/0x0C's byte 3 is a random
    slot count, not the value, so the DSP draws the value itself, and RR
    drops an F0/0x84 whose value does not carry its cause. With that,
    `cell.c` answers with an Immediate Assignment and carries the location
    update to acceptance (see its header for the dedicated-channel
    messages). The SACCH is still missing.
  - The received level is F0/0xA0 from the DSP (see `cell.c`'s header):
    bytes 2-3 signed levels in dBm, averaged by `Ph_mdh.c`; `Cs_net.c`
    (0x515FBCA8) turns the average into the bars and tells the user
    interface (0x515FBEAC) only while a flag at 0x8000B9D8 is set. RM sets
    it when it is registered (`Rm_ctrl.c`, 0x514FDA2E) and clears it when
    it falls back to no service (0x514FD934). With the SIM interface out of
    step after ENOS's EF LOCI write (below), MM reported a failure (status
    code 8, message 0x1589), RM fell back and the bars stayed empty.
  - F0/0x8A with a 16-bit ARFCN in payload bytes 0-1, and F0/0x8B with no
    payload read, also end the scan wait but lead elsewhere: each moves the
    search on (to F0/0x55, then F0/0x4B, whose payloads are a flags byte
    and a value from a table indexed by RR's request type, 0x515D1FB0).
    They look like failure reports. ENOS reads no memory shared with the
    DSP after start-up.

(The "SIM card registration failed" note and the menu that stayed white were
both the SIM interface's receive count: it re-armed too early, so ENOS's SIM
driver read past the received bytes in long responses, fell out of step with
the card and gave up on it. Fixed; see the SIM interface in
`docs/ACCURACY.md`. Once ENOS registered, the menu stayed white again for a
related reason: the interface reported a transmission finished a character
too late, so after the one-byte UPDATE BINARY that ends ENOS's write of EF
LOCI the card's answer reached the driver first and it fell out of step.
Fixed as well.)

- Can it be simulated? Yes. The cellular side could be a stand-in that
  answers ENOS's physical-layer messages as a GSM cell would, so that ENOS
  registers to a simulated home network with a fixed operator and signal
  level.
- Planned, to be implemented later: a real GSM network through a SIMCom
  SIM800C USB GSM module (a CH340 USB-serial chip with the SIM800C behind it,
  driven with AT commands; https://www.simcom.com/product/SIM800C.html).
  When such a modem is attached, the cellular stand-in passes registration,
  network status, calls and SMS through to it, using its SIM and its network.
  When none is attached, the stand-in simulates the GSM network as described
  above.

## The USB-connected icon is on and the memory card is not available

The status area always shows the USB-connected icon, and with a card
inserted Tools > Memory says "(no memory card inserted)". A phone keeps
its card unmounted while a USB cable is attached, so both are likely the
same fault: the phone believes a cable is attached.

What is known:

- The card itself works: the phone initialises it twice during start-up
  (the second time right after adspserver.exe's 0x4B request is answered)
  and reads the partition, the boot sector, the root directory and the FAT
  both times. Opening Tools > Memory sends no command to the card at all,
  and a blank card gives the same message, so the drive is reported absent
  before the card is asked.
- [SCH: NEM-4 schematics, Card and USB Interface] VBUS of the mini-B
  connector drives two transistor stages: "WD2 USB detect" to GPIO 20 of
  the main chip (pulled down, high with a cable) and "Amadeus USB detect"
  to the audio DSP. The card's lines also reach the audio DSP through a
  level shifter, which is how it serves the card over USB.
- GPIO 20 already reads low (no cable), and no code reads it: the only
  pin level reads are adspctrl.ldd's (pin 9). Pulling any group of other
  inputs high, or any unmodelled UEM ADC channel to full scale, changes
  nothing.
- SysAp opens its own session to adspserver.exe
  (RAdspServerSession::Construct), which routes PhoNet resource 0x82
  messages between its clients and the audio DSP. So the cable state most
  likely comes from the audio DSP's firmware, which reads the
  "Amadeus USB detect" line.
- The stand-in's answers are not the cause: withholding the 0x17, 0x4B,
  0x4D, 0x1F or 0x1C answer, zeroing their data, or adding the real
  firmware's start-up indications (0xE8 to object FF with 00 05 00 00 and
  00 05 00 0F) or a type 00 04 one leaves both the icon and the message.
- With `--adsp-firmware` and the C5509's MMC controllers now modelled,
  the real firmware gets further. Without a card answering on MMC/SD2 it
  answers the phone's 0x1F requests with 7F `00 04 00 00 80 15 BE EF`
  and `00 04 00 01 80 15`, sends indications E8 `00 05 00 2A`, EA
  `00 09 01 18` and EB `00 09 01 19 80 15`, answers 0xE5 with the
  indication E4 `00 04 00 00`, 0x1C with 7C `00 01 00 00` and 0x3E with
  9E `00 04 00 00`, and runs to the home screen. The USB icon stays.
- With the card connected to MMC/SD2 as on the board, the firmware
  initialises it itself (CMD0, 1, 2, 3, 10, 9, 7, 16) and reads blocks
  0, 20h and 0: the partition table and the boot sector. Then it stops at
  DSP address 021C70h on the opcode 8Dh (bytes 8D 61 8F). TI's SPRU374G
  has no opcodes 88h-8Fh, but the code is genuine. A loop called with a
  constant flag (`MOV #1,T0` at 45326Fh) swaps the bytes of each word of
  the sector in place, and 8D 61 8F, with *AR3 as its X and Y operands,
  appears to load the word. The DA250's core may have this instruction
  where the C5509's does not; what it does exactly is not known.
- The Hotswap application (a native Symbian program that mounts and
  dismounts drive E:) connects to the System Agent and imports three of
  its functions, and Sysagx.exe uses state UIDs 101F5CE0h-101F5CE2h. One
  of these states is likely the cable or card state that keeps E:
  unmounted.

Next: find what 8D 61 8F does, so that the real firmware runs on with the
card, and see what it reports about the cable then; or read the System
Agent state Sysagx.exe derives from the audio DSP's indications.

## An ECP game's card gets an invented CID around its token

For an ECP-protected game without an MMC-ID in its name, the card's CID
is built around the game's token: the token goes into bytes 1-8 and the
rest is invented (manufacturer 00, revision 1.0, serial 00000001, made
01/2003). A real card of Glimmerati has the MMC-ID
`5075817-6c0100c6-b24184a-7000400`, that is CID
`07 00 04 00 0B 24 18 4A 6C 01 00 C6 05 07 58 17`. Bytes 1-8 match ours,
but the manufacturer (07), the revision (01), the serial (00C60507), the
date (58h) and the CRC differ.

To check: whether a game's protection looks at bytes outside the token
(the manufacturer or the serial); if so, such a game needs the full
MMC-ID in its file or folder name.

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

## No network

The phone starts with an empty signal bar and no operator: no cellular
network is modelled. The cellular DSP is a stand-in that only answers ENOS's
link check and plays the key tones and DevSound's sample stream.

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
  frame dispatch (0x515DC930, table 0x515DC980) reads payload byte 0 as a
  sub-type (0x50, 0x51, 0x60, 0x61, 0x70, 0x71, 0x80, 0x91, 0xA0, 0xB0,
  0xB1 have handlers), bit 0 of byte 2, and bytes 3-5 as a 24-bit value,
  likely the TDMA frame number.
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
- The answers, found with an experiment in the stand-in (not committed):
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
    and `Ph_ctrl` waits in state 0x27 for its timers only. About 4.9 s
    later (~1395M cycles) one runs out and the search moves on to its next
    command, F0/0x55: the broadcast channel was expected meanwhile.
  - Broadcast blocks are not taken yet: the sub-type 0x60 handler
    (0x515DCD30, which feeds `Ph_bch.c` and `Sys_info.c`) drops data while
    the layer-1 mode word at 0x800CD4B4 is 0 or 4, and it is still 0.
    The mode follows the carrier's status (0x515DBE68: status 1-2 -> 1,
    3-4 -> 2, 5-6 -> 4, 7 -> 5), but that runs only when a `Ph_ctrl`
    procedure called with return id 0x17 returns (0x514CAE68; 0x514DD058
    pushes return ids, 0x514DD11C pops them). Which step sets the mode
    during camping is the next thing to find; sub-types 0x61, 0x70, 0x71,
    0x91 and 0xA0 read no block data either.
  - F0/0x8A with a 16-bit ARFCN in payload bytes 0-1, and F0/0x8B with no
    payload read, also end the wait but lead elsewhere: each moves the
    search on (to F0/0x55, then F0/0x4B, whose payloads are a flags byte
    and a value from a table indexed by RR's request type, 0x515D1FB0).
    They look like failure reports. No message read so far carries a
    received level, and ENOS reads no memory shared with the DSP after
    start-up.

(The "SIM card registration failed" note and the menu that stayed white were
both the SIM interface's receive count: it re-armed too early, so ENOS's SIM
driver read past the received bytes in long responses, fell out of step with
the card and gave up on it. Fixed; see the SIM interface in
`docs/ACCURACY.md`.)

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

## The USB-connected icon is always on the home screen

The status area always shows the USB-connected icon.

- [HYP] An input that reports a USB cable reads as "connected". This is
  likely a UEM register or GPIO level that reads 0 or 1 by default and should
  read "no cable" (see the UEM and GPIO sections of `docs/HARDWARE.md`).
  Find which bit `euart`/the USB driver checks and make it read "no cable".

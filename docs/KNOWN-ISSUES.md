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
  `Ph_m2d.c`, 0x515D1F80); F1/0xA0 and F2/0x0A come just before. Nothing
  else is sent: no cell search is ever requested.
- The DSP's F0 messages reach `Ph_ctrl.c` (0x514DAAE0 on) as event 0x1802,
  laid out `02 18 | length | message id | payload`. Each state of the
  state machine waits for an event, checks it is 0x1802 and compares the
  id byte at 0x800C91A4; ids tested somewhere are 0x80, 0x82-0x84,
  0x86-0x8C, 0x8F, 0x90, 0x93, 0x9D, 0x9E and 0xA0-0xA3. For 0x80, the frame dispatch (0x515DC930,
  table 0x515DC97C) reads payload byte 0 as a sub-type (0x50, 0x51, 0x52,
  0x61, 0x62, 0x71, 0x72, 0x81, 0x92, 0xA1, 0xB1 have handlers), bit 0 of
  byte 2, and bytes 3-5 as a 24-bit value, likely the TDMA frame number.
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
  internal event 0x14) is taken a- ENOS's trace points (0x51529098, r0 = module << 16 | event) show the
  sequence. The cell search is `Ph_cssh.c`'s state machine (0x515DA79C,
  state halfword at 0x8000B974, 11 states, table 0x515DA7C8). Its result
  tells `Ph_ctrl` what to send, through the request's byte +6
  (0x514D8E0E on): 0 = the power scan F0/0x56 (0x514D99B8 -> 0x515E4990),
  1 = F0/0x55 (0x515D1EE0; payload a flags byte and a table value chosen
  by the request's type, here `03 05 00 00`), 2 = F0/0x4B (0x515D2088;
  here `03 01 00 00`), 4 = nothing yet.
- The first search does start, at ~887M cycles: `Ph_ctrl` passes event 1
  twice, then event 0, which moves the search from state 8 to state 5 and
  sends F0/0x56 (`01 00 00 00` and 160 bytes of 0xFF: no carriers stored,
  likely "scan the band"). In state 5 `Ph_ctrl` waits (0x514D8AD0) for the
  DSP's ids 0x87 (ignored), 0x89, 0x80, 0x8A and 0x8B. RR's later request
  (~915M, event 3, "find the last serving cell") needs a stored last cell
  (`*0x800CD884` matching `*0x800CD8D0`); this flash has none, so it is
  left pending (result 4) while the scan runs. Without answers to the scan
  nothing more happens.
- An experiment answering the scan moves the search on:
  - F0/0x8A with a 16-bit ARFCN in payload bytes 0-1 (only those are read;
    0x515E4470 files the carrier in `Ph_cpdh.c`'s list, 0x800CD870 counts
    the expected reports down) takes the search from state 5 to 10, and
    ENOS sends F0/0x55.
  - F0/0x8B, whose payload is not read (a "done" indication, handled by
    0x515DBFBC), moves it on again, and ENOS sends F0/0x4B.
  - The search then loops in states 9 and 10, picking its next command
    from its list on each event 0 (0x515DACB0). Where the received levels
    come from is not found: no message read so far carries one, so they may
    sit in memory the DSP shares with the MCU. Decoding F0/0x55 and 0x4B,
    and the answers they expect (likely frequency correction and
    synchronisation on the carrier, then its broadcast channel), is the
    next step.

m "pending" to a full band search is the next
  thing to find; Ph_cpdh's power measurements (F0/0x56 may carry the
  carrier list, all 0xFF here) are the likely link.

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

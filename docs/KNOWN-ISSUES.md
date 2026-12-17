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
  laid out `02 18 | length | message id | payload`; the state machine
  takes ids 0x80, 0x86 and 0x8C. For 0x80, the frame dispatch (0x515DC930,
  table 0x515DC97C) reads payload byte 0 as a sub-type (0x50, 0x51, 0x52,
  0x61, 0x62, 0x71, 0x72, 0x81, 0x92, 0xA1, 0xB1 have handlers), bit 0 of
  byte 2, and bytes 3-5 as a 24-bit value, likely the TDMA frame number.
- An experiment sending F0/0x80 sub-type 0x50 every 4.615 ms after F0/0x56
  is taken: each becomes an internal event 0x03FA, `Ph_rph.c` runs, ENOS
  stops sending the link check, and the phone stays up. Still no cell
  search: the network side (`Rm_ctrl.c`, `Rr_ctrl.c`) never asks layer 1
  to scan, so what it waits for is the next thing to find.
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
  sequence. At ~915M cycles RM decides, RR asks layer 1 for a cell search
  (internal message 0x3EC), and `Ph_cssh.c`'s handler (0x515DA79C)
  receives it with argument 3: "find the last serving cell again". That
  path (0x515DAC04) needs the last cell's record at `*0x800CD884`, kept by
  `Ph_cpdh.c` from data in flash, to match the stored frequency list at
  `*0x800CD8D0` (0x80060AF8). On this flash there is no last cell, so it
  returns 4 without a command to the DSP. `Ph_ctrl` (0x514DADC6) always
  passes event 3 for RR's request and stores the 4 in the request's status
  byte (+6); 3 there would go on at once (0x514D9596), so 4 looks like
  "pending". Event 2 starts a search at once (0x515DB0FC); `Ph_ctrl` sends
  it only from the handler with trace 0x2C3 (0x514CB622, then 0x514DC7F6),
  which runs when its pending flag 0x3A is set (0x514DD11C tests it; it is
  set at 0x514C95B8 on a path that needs a serving cell). How a phone with
  no stored cell gets from "pending" to a full band search is the next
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

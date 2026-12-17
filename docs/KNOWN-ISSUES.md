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

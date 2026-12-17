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

## The menu opens all white

Pressing the menu key gives a white screen instead of the application grid.

- The cause is not known. Look first at whether the menu application starts
  at all (the guest log and any panics), then at whether it draws into a
  window the LCD path does not copy out.

## "SIM card registration failed" on boot

The phone reports this after start-up. [HYP] This is because no cellular
network is modelled: the SIM is powered and answers, but nothing replies to
network registration.

- Can it be simulated? Yes, in principle. The cellular side could be a
  stand-in, like the audio DSP's, that answers the registration and
  network-status messages with "registered, home network" and a fixed
  operator and signal level. Calls, SMS and data would still not work. The
  messages and where they travel (PhoNet resource and the port) still have
  to be found in the ROM.
- Planned, to be implemented later: a real GSM network through a SIMCom
  SIM800C USB GSM module (a CH340 USB-serial chip with the SIM800C behind it,
  driven with AT commands; https://www.simcom.com/product/SIM800C.html).
  When such a modem is attached, the cellular stand-in passes registration,
  network status, calls and SMS through to it, using its SIM and its network.
  When none is attached, the stand-in simulates the GSM network as described
  above ("registered, home network", a fixed operator and signal level).

## The USB-connected icon is always on the home screen

The status area always shows the USB-connected icon.

- [HYP] An input that reports a USB cable reads as "connected". This is
  likely a UEM register or GPIO level that reads 0 or 1 by default and should
  read "no cable" (see the UEM and GPIO sections of `docs/HARDWARE.md`).
  Find which bit `euart`/the USB driver checks and make it read "no cable".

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

Pressing the menu key gives a white screen instead of the application grid:
the status pane is drawn with an empty title, the main pane and the softkeys
stay white, and it stays so (checked 7G cycles later, with the menu opened at
5G or 9G cycles, with or without the start-up note dismissed). Other
applications open and draw normally (Messaging, from the right softkey), and
End brings the home screen back.

What a trace of the system calls after the key press shows (the tools: an
instruction trace with each SWI's registers and the descriptors they point
to; instruction counts from the key press):

- The menu starts normally: AppArc launches `Z:\System\Apps\Menu\Menu.app`
  through `AppRun.exe` (18M), loads the UI resources and fonts, reads its
  layout `c:\system\data\Applications.dat` and builds its folders (Games,
  Media, Extras, Tools) by 27.5M, sending the window server its drawing.
- The window server sends one picture: a white full screen at 22.7M (its
  screen update request, SWI 0x0E with r0 = 0x2002, then the LCD picture).
  After that it never asks for another update while the menu is shown; the
  screen memory at 0x0A000020 is white as well, so the menu's content is
  never drawn, not lost on the way to the panel.
- At 30.2M the menu opens an ETel session, which loads the phone driver
  (TSY) "Calypso", and makes three requests, the last (0x875) synchronous.
  A new thread starts in the server's process (a 50 ms wait, then repeated
  requests) and ends waiting on a semaphore it never gets. Nothing runs for
  9M instructions; at 42.2M the menu continues (a time-out [HYP]) and then
  only wakes once a second.
- [HYP] The menu waits for the cellular side through ETel and the Calypso
  TSY, which have nothing behind them: the cellular engine is a stand-in
  that only plays the key tones (see "SIM card registration failed"). Not
  proven: the menu does continue after the request and still draws nothing.

Ruled out: the panel interface and its DMA (pictures complete; the panel's
periodic re-initialization every ~915M cycles is the driver's routine), the
memory card (the slot reads empty; its probe at 16-18M ends normally), the
flash (no erase runs then), the start-up note, the time the menu is opened.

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

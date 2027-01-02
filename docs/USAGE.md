# Usage guide

## Firmware installation

Install the two official firmware files or their containing folder:

```sh
ngage-emu install <folder-or-firmware-files>
ngage-emu info
```

For NEM-4 V4.03, use these firmware files:

| File | Role | MD5 |
|---|---|---|
| `nem440.3c1` | MCU firmware | `90c1f921fd833c45a3c8434dd4fbd14b` |
| `nem440.326` | Language pack | `ca1d2e809b2eced4fb2ebfabdc006563` |
| `E403A400H450.USB` | Optional audio DSP firmware | `fdc81bed746245621f1e4cb677aac589` |

Calculate a file's MD5 checksum with PowerShell:

```powershell
Get-FileHash .\nem440.3c1 -Algorithm MD5
Get-FileHash .\nem440.326 -Algorithm MD5
Get-FileHash .\E403A400H450.USB -Algorithm MD5
```

Compare each result with the MD5 value in the table above. These checksums identify the NEM-4 V4.03 firmware package files.

For the N-Gage QD (RH-29) V4.60, use these. It has no audio DSP and no file for one:

| File | Role | MD5 |
|---|---|---|
| `RH2946.0C1` | MCU firmware | `d75d37cb4a3cffe48c881c1754de5810` |
| `RH2946.0S5` | Language pack (Spanish, Movistar) | `d65fdde7287947efb66cec137f1378e7` |

There is no option for the model: the emulator is the phone whose firmware runs, and shows the QD's frame around the screen for a QD. Files of the two models cannot be mixed. The QD's firmware asks for the time and the date at each start: press the left softkey for each.

The emulator writes the flash image of the first firmware to:

- Windows: `%APPDATA%\ngage-emu\FLASH.BIN`
- macOS: `~/Library/Application Support/ngage-emu/FLASH.BIN`
- Other platforms: the application data directory

Further firmwares get folders of their own there, see [Several firmwares](#several-firmwares).

A `SYM.ROM` dump is accepted, but it normally represents only the first flash chip and boot may stop early.

Started without arguments, `ngage-emu` runs the phone with an empty memory card, the same as `ngage-emu run`. With no firmware installed, it first looks for a folder `NEM-4` next to the program, then for `RH-29`, and installs the firmware from the first of them that is not empty. With neither, or when that folder does not hold one complete firmware, it starts Linux ([PhantomOS](https://github.com/ngagesdk/PhantomOS)) from `phantomos.bin` next to the program; `ngage-emu install` opens a folder selector and installs a firmware, which runs from then on. The packages have `phantomos.bin`; in a build of your own without it, a graphical run opens the folder selector at once, and a headless one prints installation instructions.

Linux without a firmware has the menu, the programs in it and the keys, but no telephone: that needs Nokia's cellular software, which is part of the firmware. The phone's flash is empty then, and nothing that happens in it is kept. `--linux FILE` starts another image, also when a firmware is installed. In `ngage-emu-gui`, choose Linux under Runs on the Launch tab; it starts `phantomos.bin` next to the emulator unless another image is given. The Install buttons there take a `phantomos.bin`, or a folder with one, too.

### Several firmwares

Any number of firmwares up to 99 can be installed side by side, such as V3.30 and V4.03 or the same version with different language packs. `install` adds one and selects it. A run uses the selected one.

```sh
ngage-emu install <files>                 # add a firmware and select it
ngage-emu install --name "My phone" <files>
ngage-emu firmware                        # list them, the selected one marked
ngage-emu firmware "NEM-4 V3.30"          # select one, by its name or number
ngage-emu run --firmware 2                # use another one for this run only
ngage-emu info 2
ngage-emu firmware rename 2 "Old phone"
ngage-emu firmware remove 2 --yes
ngage-emu install --replace <files>       # in the place of the selected one
ngage-emu install --replace --name "My phone" <files>
```

- Each firmware is a phone of its own: it keeps its own C: drive and settings, audio DSP image and Bluetooth module firmware. The emulator's settings (IMEI, card CID, modem, Bluetooth, network) count for all of them.
- A firmware is named by the model and version it carries, such as `NEM-4 V4.03`, unless it is given a name. A second one with the same model and version gets a number after it.
- Installing a firmware that is there already selects it and leaves what its phone has saved alone. With a new `--name` it is installed once more, as a second phone.
- `remove` refuses to delete a saved C: drive unless `--yes` is given. `--replace` deletes it after a warning.
- An audio DSP image given alone goes to the selected firmware, or to the one that `--name` says.
- A folder must hold one firmware: one MCU file and one language pack. From a folder with several, name the files. The `.fia` files in the QD's folder, which are for erasing settings, are skipped.

The first firmware is in the data directory itself, where the only one was before, so an older installation goes on as number 1 with all it has saved. The others are in `firmware/2`, `firmware/3` and so on in the data directory, each with the same files. `SELECTED.txt` has the number of the selected one. An older ngage-emu knows only the first.

In `ngage-emu-gui`, the Firmware or Linux panel of the Launch tab does the same.

## Commands

On macOS the program is inside the application: where this guide says `ngage-emu`, use `ngage-emu.app/Contents/MacOS/ngage-emu`.

```text
ngage-emu                          # install firmware if needed, then run
ngage-emu --help                   # show all commands and options
ngage-emu install <folder>         # add a firmware and select it
ngage-emu firmware [NAME]          # list the firmwares, or select one
ngage-emu info [NAME]              # show the selected firmware, or another
ngage-emu adsp [--io] [--discover]
ngage-emu adsp --dump W N
ngage-emu adsp --disasm B N
ngage-emu adsp --send C HEX
ngage-emu run
ngage-emu run <folder|file.zip>
ngage-emu run <card.aaruf>
ngage-emu imei 490154203237518
ngage-emu cid 02544D4E47414745311012345678378D
ngage-emu modem [auto|off|PORT]
ngage-emu keys
```

## Front-end

`ngage-emu-gui` starts the emulator and works on the phone while it runs. It
looks for `ngage-emu` next to itself; another one can be chosen under Launch,
Files. The emulator is a program of its own with its own window, so the
front-end does not slow it down.

The window can have any size from 500 x 420 on. In a wide one the panels of a
tab stand side by side, in a narrow one below each other, and the memory view
shows 8, 16 or 32 bytes in a row. A click on a panel's title folds it.

| Tab | What it does |
|---|---|
| Launch | What the phone runs: Linux, or one of the installed firmwares, and installing, renaming and removing those, see [Several firmwares](#several-firmwares). The run options below, with the command line they make. They are kept in `GUI.txt` in the data directory |
| Connections | The settings kept for every start: the GSM modem, the Bluetooth controller and the phone's Bluetooth address, the network, the IMEI and the card's CID. Keep stores a line, as the commands `ngage-emu modem`, `bluetooth`, `btaddr`, `network`, `imei` and `cid` do; Look now and List them show the modems and controllers there are. Launch, Phone changes them for one run |
| Memory | The phone's RAM and flash as hexadecimal bytes and text, by virtual or physical address, five times a second. Bytes that change turn orange. Click a byte to see it as a number and to write bytes, a 16-bit or 32-bit number (low byte first) or text there. A click on a register shows the memory it points to |
| Tasks | The processes and threads that the phone's Symbian kernel, or Linux, has at that moment: each one's state, priority, share of the CPU and memory, see [Tasks](#tasks) |
| Voltages | The battery's voltage and current, and every other channel of the phone's analogue inputs: the raw reading, what the firmware makes of it, how often it was read, and the last minute as a chart. The [battery model](#battery) is switched on and set here. While no phone runs, the next one starts with what is set here |
| Test points | The test points of the service manual's troubleshooting guide with what each carries at that moment, see [Test points](#test-points) |
| Faults | Hardware faults, see [Fault injection](#fault-injection): each kind with its choices and an Inject button, the faults in force with a button to remove each, and the battery taken out for good or for a moment. While no phone runs, the next one starts with what is chosen here |
| Messages | What the phone's operating system and its radio side say to each other, with a way to put messages in and to set the signal's strength, see [Messages](#messages) |
| Modem | A console for a real GSM modem: commands, answers and what the modem says unasked, see [GSM modem](#gsm-modem) |
| Log | What the emulator prints |

Stop ends the run the way closing the emulator's window does: the phone's
state is kept. Force end is for an emulator that no longer answers, and loses
what the phone saved in that run.

Virtual addresses are those of the process that runs at that moment. Pause
the phone first to look at or change a program's memory reliably. Device
registers cannot be shown, since reading one can change it, and flash cannot
be written.

With a fixed voltage, the default, the battery never runs down. The phone's battery meter follows the battery's voltage. Started at 3.48 V
the phone still works; at 3.22 V it switches itself off after a few seconds.
When the voltage of a running phone drops to 3.35 V or less, it closes its
programs and switches off within a minute.

Connect reaches an emulator that was started elsewhere with `--monitor`.

The button at the top right changes between the light theme, the default, and
a dark one. The choice is kept.

### Tasks

What the phone's Symbian kernel, or Linux, runs, five times a second, each process
followed by its threads. `tools/ngps.py` prints the same list for an emulator
that runs with `--monitor`. Looking changes nothing: the phone runs the same,
cycle for cycle.

- CPU % is the share of about the last second of the phone's own time. It is
  counted at every switch between threads, not sampled. Interrupts, and what
  the radio side does in them, count for the thread they come in. NULL is the
  thread that runs when no other has anything to do.
- Memory is what is committed, in whole 4 KB pages, not how much of it a
  program uses. A thread has its stack and the heap after it; one without a
  heap uses another's. A process has its threads' stacks and heaps and its
  static data. Memory that belongs to no process, such as the font and bitmap
  server's, is shared and counts only in the sum at the top. The code of
  programs that were loaded into RAM is not looked at.

It was checked with NEM-4 V3.30, V3.46, V3.47 and V4.03. The tab stays empty
until the kernel is up, or if a firmware keeps its tasks elsewhere; without a
known scheduler only the CPU % is missing. See
[Symbian kernel objects](KERNEL-OBJECTS.md).

With Linux ([PhantomOS](https://github.com/ngagesdk/PhantomOS)) the tab lists its processes instead:

- The kernel's own threads are together under "kernel". `swapper/0` is the one
  that runs when no other has anything to do. What Nokia's cellular software
  does beside Linux counts for the thread that it interrupts.
- Memory is what a process has in memory. What two processes share counts for
  both. Threads have no numbers of their own, nor has the kernel.
- Priorities are as in `top`: 20 is the usual one, and less goes first.

The kernel says in a table where it keeps them
(`overlay/arch/arm/mach-ngage/tasks.c` of PhantomOS), so a `phantomos.bin`
from before that table shows none.

### Test points

The troubleshooting guide of the service manual lists 67 points on the board
to measure at. The tab shows each with its number, its signal, what a phone
that works has there, and what the emulated one has now. Rest the mouse on a
point for the pins and parts it connects. Copy all puts the table on the
clipboard, with tabs between the columns.

- Levels (supplies' enable lines, keys, joystick): high or low.
- Clocks: their rate, or that they stand still.
- Buses (display, SIM card, memory card, flash, audio DSP): busy or quiet,
  how much went over them in a second of the phone's time, and how much since
  the phone started. There is no waveform. The nine display lines share one
  count, since the emulator does not know which line carries what.
- The battery (J398): the voltage as the phone reads it.

The voltages in the texts are nominal ones, those a supply or a line has when
it is on. The emulator does not calculate voltages on the board, so a sagging
or a missing supply does not show here. The tab asks five times a second; a
shorter pulse, such as those of the keypad's scan, can be missed.

Six points have no state: J218 (a test pin of the processor), J905 (the
display light, whose register is not known yet), J559 (sound from the codec:
recording is not modelled) and J568, J569 and J575 (USB). J558, J560-J563 and
J567 have one only when the audio DSP runs its own firmware (the default when it
is installed; Launch, Phone).

### Messages

In the phone, the operating system (ENOS) and the cellular DSP exchange
PhoNet messages: which carrier to listen to, blocks received from the
network, frames to send, tones, sound. The Messages tab lists them with the
phone's time since its start, the direction, a name for those that are
understood, and all bytes up to the 256th. The DSP runs its own
program, so the list shows what each side really sends.

- Routine ones, too: also keeps the network's broadcasts, paging blocks that
  call nobody and signal reports, about 45 a second. The last 4096 messages
  are kept.
- Find: shows only messages with this text in the name or the bytes.
- Signal at the phone: how strongly the simulated network is received, -110
  to -47 dBm (-60). The phone's signal bars follow within a second or two.
- Put in for the phone: a message goes into the phone's mailbox as if the DSP
  had sent it. Click a message in the list to start from it. The phone's
  firmware does with it what it does with a real one, so a wrong one can
  confuse or restart the phone.

A message put in does not change the simulated network, which knows nothing
of it. To call the phone, use the monitor's `call from NUMBER`
([Monitor](#monitor)), and `sms NUMBER TEXT` to send it a text message; a call the phone makes is answered after
three seconds, whatever the number, and is silent. With a [GSM modem](#gsm-modem) it goes to the real network instead.

## Run options

Common options include:

```text
--headless
--cycles N
--scale N
--fullscreen
--imei IMEI
--bsi N
--adc CH N
--cpu-mhz N
--fault SPEC
--keep-damage
--modem auto|off|PORT
--controller auto|ADDRESS
--network on|off
--sim-pin PIN
--cid CID
--mmc-writable
--firmware NAME
--fresh
--screenshot FILE.bmp
--verbose
--trace
--lenient
--adsp-stand-in
--no-idle-skip
--interpreter
--profile
--trace-mmcif
--monitor [PORT]
```

Use `--headless --press C KEY` to hold a key from the emulated CPU cycle C for 100 ms. Repeat `--press` up to 64 times. Run `ngage-emu keys` to list key names.

The audio DSP runs its own firmware when `E403A400H450.USB` is installed; the Music player needs it to play MP3 files. `--adsp-stand-in` lets a simple stand-in answer for the DSP instead, as when no image is installed: the phone starts and games run the same, but the Music player plays nothing. Use it if a slow computer stutters while music plays, or if the DSP stops the emulator at something not modelled yet.

The cellular DSP, the processor of the phone's radio and key tones, always runs its own program, which is part of the phone's firmware and needs no extra file: the key tones are the real ones, and the phone receives and sends real radio bursts with the simulated cell. `--cdsp-firmware`, which used to ask for it, is accepted and changes nothing.

The SIM card is a made-up one that asks for no PIN. With `--sim-pin PIN` (4 to 8 digits) it does, and behaves as a real one: three wrong ones block it until its PUK, 12345678, is entered. Each start of the emulator has a new card, with three tries.

Use `--wav FILE.wav` to record 16-bit mono 48 kHz phone audio.

Use `--bsi N` to set the battery's BSI reading (0-1023) for a run. The default, 461, is a Nokia battery, as one read on a phone. A reading of 5-49, such as the 14 a flasher box's service jig gives, starts the firmware in local mode: no user interface, as on a phone on the box.

Use `--adc CH N` to set what one channel, 0-13, of the phone's analogue inputs reads (0-1023); it can be repeated. `--adc 12 420` is a battery at 3.67 V, and `--bsi N` is the same as `--adc 6 N`. See [UEM ADC channels](HARDWARE.md#uem-adc-channels-and-how-service-software-reads-them).

## CPU speed

`--cpu-mhz N` runs the main processor at N MHz, 52 to 312, instead of 104,
from the start and without a program such as Pulse on the phone. The front-end
has it on the Launch tab, under Phone.

```sh
ngage-emu run --cpu-mhz 156 "path/to/card"
```

It goes through the clock registers a phone has, with values they can take:
the clock is 26 MHz times 2 to 31, divided by 1 to 4, and the nearest one is
used and logged. Pulse's speeds are 117, 121.33, 123.5, 130, 136.5, 143,
147.33, 149.5 and 156 among others.

- At multiples of 26 (78, 130, 156, 182 ...) all of the phone's timers stay
  right. Prefer those.
- At other speeds the bus of the peripherals runs below its usual 26 MHz, by
  an eighth at 136.5 MHz and at most a quarter, at 58.5. The system's tick is
  corrected for it, as Pulse does; timers 1 to 4 run that much slow.
- Pulse uses faster buses instead at some speeds. The emulated firmware
  restarted over and over with those when they were there from the start
  (tried at 27.3 and 28 MHz; why is not known, nor whether a phone would).
- A program that sets the clock itself gets what it asks for. Pulse goes back
  to 104 MHz when the phone idles, and then this option's speed applies.

A real phone may not be stable at the higher speeds; the emulated one is not
made to fail at them. No phone was tried above 156 MHz. The computer has more to do at higher speeds. `--cycles`, `--press`
and other counts of CPU cycles are then a shorter time each.

## Battery

The battery normally reads one fixed voltage. `--battery SPEC` puts in a
model of a Nokia BL-5C instead (3.7 V, 1020 mAh), or with the N-Gage QD's firmware of a BL-6C (1070 mAh): it runs down, its voltage
drops under a load and recovers after it, and the phone's battery and current
readings follow. The front-end has it on the Voltages tab, the monitor as
`battery SPEC`. SPEC is one or more of these:

```text
charge P         what is left at the start, 0-100 % (100)
capacity MAH     100-5000 (1020, or 1070 on an N-Gage QD; the BL-5C sold with the first N-Gage has 850)
load MA          a fixed current, 0-2000
load auto        5 to 74 mA by how busy the main processor is and how deep it sleeps, up to 148 more for the light (the default)
speed N          the battery lives N times as fast as the phone, 1-1000 (1)
charger on|off   plugs the charger in or out (off)
volts V          the charger's voltage, 0-20 (5.7, the original charger's)
limit MA         the most the charger gives, 0-2000 (800, as above)
off              the fixed voltage again (monitor)
```

```sh
ngage-emu run --battery "charge 50"
ngage-emu run --battery "charge 20 load 350 speed 60"
ngage-emu run --battery "charge 40 charger on speed 5"
```

The service manual gives 5 mA for an idle N-Gage, 25 with the FM radio, 80
with MP3 playback and 350 in a call at full power, and for an N-Gage QD 90 mA idle and 250 in a call. `load auto` knows nothing
of sound, the radio or calls, so set those yourself; its numbers are in HARDWARE.md,
"Battery model". What is left is not kept
when the run ends. A high `speed` can outrun the firmware, which checks the
battery every few seconds; 5 or 10 still works for charging.

With the charger plugged in the phone's own firmware charges the battery: it
measures the charger first, and turns one away that does not give 5.3 to 9.5 V
and 200 to 900 mA. An empty battery takes about an hour and a half at `speed 1`.
A phone that is off does not charge, and the charger does not switch it on.
[Charging](HARDWARE.md#charging) has the details.

A new `charge` for a running phone changes the voltage at once, but the
phone's own meter only after minutes, or not at all: its firmware keeps an
estimate of what is left and does not expect a jump. A real battery is not swapped while the
phone runs, either. To see the meter follow, restart the phone with it: the
button under Charge in the front-end, or `fault power cycle` in the monitor.
That counts as a fault, so what the phone saves in that run is not kept
without `--keep-damage`.
A charge that is too low, 3 % for example, still switches the phone off within
seconds.

The voltage curve is one measured on another lithium-ion cell, since none is
published for the BL-5C or BL-6C. Do not take run times from it for a real phone.
[Battery model](HARDWARE.md#battery-model) says what rests on what.

## Memory cards

A folder or zip supplies the root of an in-memory FAT16 E: card. Cards range from 32 MB to 2 GB and leave at least 16 MB free. The card is read-only to the host unless `--mmc-writable` is used.

When `--mmc-writable` is used with a folder, changed and new files are written back when the run ends and phone-deleted files are removed. A new file whose name could lead out of the folder or means a device on the host (`..`, `a:b`, `NUL`) is left out with a warning. It cannot update a zip file.

A card image accepted by `run` must be an AaruFormat image. Changes to card images are discarded when the run ends.

The IMEI and memory-card CID are preserved between runs. Use `ngage-emu imei` or `ngage-emu cid` to inspect the current values. A 14-digit IMEI receives a check digit automatically.

## GSM modem

A GSM modem on a serial port, such as a SIM800C USB board (a CH340
USB-serial chip with the SIMCom module behind it) or another module that
answers AT commands, gives the phone its IMEI, and calls and text messages
go through it. At start-up the emulator
looks for one on USB serial ports from makers of modem modules or of the
USB-serial chips modem boards use (WCH, Silicon Labs, FTDI, Prolific,
SIMCom, Quectel and others). It tries 115200 baud first, which a SIM800 set
to auto-bauding (its factory setting) picks up, then 9600, 57600, 38400 and
19200. It reads the module's IMEI with `AT+CGSN`, or `AT+GSN`. While a
modem is found, the phone uses its IMEI instead of the kept one. `--imei`
still wins for a run.

```text
ngage-emu modem            # list the serial ports and look for a modem
ngage-emu modem COM5       # look only on this port from now on (/dev/ttyUSB0 on Linux,
                           # /dev/cu.usbserial-NNN on macOS)
ngage-emu modem off        # never look
ngage-emu modem auto       # look on USB serial ports again (the default)
```

`--modem auto|off|PORT` does the same for one run. Bluetooth serial links
and other devices' USB ports are never probed unless named.

`ngage-emu modem console [PORT]` and the front-end's Modem tab take AT
commands for the modem and show its answers (`<`), those to the emulator's
own questions at the start among them. Commands that are known only to ask,
such as `AT+CSQ` or anything that ends in `?`, are sent at once. For all
others, which may make a call, send a message, use up tries of a PIN or
change what the modem keeps, the front-end asks first, and the console
wants a `!` before them (`!ATD12345;`). `^Z` at the end of a line ends a text
message's text, `^[` gives it up. This is the modem's own SIM card and a real
network, and may cost money. The console has not been tried with a real
modem yet, only with a simulated one.

While the phone runs, the emulator keeps the serial port. The phone is still in
the simulated cell, but its calls and text messages go through the modem:

- When someone calls the modem's number, the phone rings and shows the
  caller's number. The modem takes the call when you answer on the phone. A call
  that comes before the phone has registered rings as soon as it has.
- A number you dial on the phone is dialled by the modem, and the phone shows
  when the other side rings, answers or is busy. Keys pressed in a call are
  passed on as tones. Hanging up on either side ends a call.
- **Emergency calls are never passed on.** The phone reports that the call
  failed.
- **Calls have no sound.** A SIM800C has a call's speech at its analogue
  microphone and speaker pins, not on the serial port. The other side hears
  what the board's microphone input picks up.
- A text message goes to the phone as the network sent it. The modem's SIM card
  keeps its copy: the emulator deletes nothing there, so a full SIM card takes no
  more messages until you delete some (`AT+CMGD`). Messages that came while
  the emulator did not run stay on the SIM card only.
- A text message you send on the phone goes out through the message centre that
  the modem's SIM card names, and the phone says it is sent only once the real
  network has taken it. Delivery reports do not come back.
- The signal bars follow the modem's signal, and the phone shows the name of
  the network that the modem was on when the emulator started. The simulated
  cell takes that network's code; the phone keeps its made-up SIM card, so it
  takes itself to be roaming.

Calls need the modem to be on its own network. The log says when it is not, and
why: no SIM card, a SIM card that waits for its PIN (enter it with `AT+CPIN=` in
`ngage-emu modem console`), or no network.

**Calls and messages from the phone cost what they cost with that SIM card**,
also those that `--press` or a program on the phone makes. `--modem off` keeps
them in the simulated cell, where any number answers.

Only one program can have the serial port. The front-end disconnects its Modem
tab when it starts a phone that may use a modem; a console in a terminal has to
be ended by hand. If the port is taken, the emulator says so in its log and the
phone runs without the modem. All this has been tried with a simulated modem and
the phone's stock firmware. With a SIM800C on a real network, a call to the phone
has been tried: it rang, was answered and ended by the caller.

## Network

The simulated cell offers GPRS, so programs on the phone can open a data
connection. By default nothing is behind it. To let the phone use this
computer's network, and through it the Internet:

```text
ngage-emu network on       # from now on
ngage-emu network off      # not any more (the default)
```

`--network on|off` does the same for one run. The phone needs an access
point with GPRS as its data bearer; the cell takes any access point name,
user name and password. `device/ngnet` is a small program that makes one
and tries it.

The phone is 10.0.2.15 on a network of its own. 10.0.2.2 is this computer
(its 127.0.0.1), 10.0.2.3 the name server, which looks names up as this
computer does. TCP, UDP and name lookups work, for connections the phone
opens; nothing can connect to the phone. A ping is answered only by the two
addresses above. Programs on the phone can reach whatever this computer can,
its local network included. The connection is as slow as a GPRS phone's on
one timeslot with the most robust coding, about 1 kilobyte a second.

## Bluetooth

The phone's Bluetooth module answers its start-up tests with a stand-in,
which has no radio. To give the phone real Bluetooth, hand it one of the
host's Bluetooth controllers: the phone's own Bluetooth software (Symbian's
stack) then drives that controller directly, with HCI packets, as it
drives its module. The controller is the phone's alone while it runs.

```text
ngage-emu bluetooth                 # list the controllers the phone can use
ngage-emu bluetooth wsl             # Windows: the PC's own adapter, see below
ngage-emu bluetooth usb             # Windows: the first USB controller bound to WinUSB
ngage-emu bluetooth usb:0A12:0001   # Windows: the one with this USB vendor and product id
ngage-emu bluetooth hci0            # Linux: controller hci0 (it must be down)
ngage-emu bluetooth tcp:HOST:PORT   # a controller another program serves as H4 over TCP
ngage-emu bluetooth module:FILE     # the module's own firmware, out of the MCU file
ngage-emu bluetooth module          # the same again, once it is kept
ngage-emu bluetooth off             # the stand-in again (the default)
```

`module` runs the Bluetooth module's own firmware beside the phone. It is
part of the phone's MCU file (such as nem440.3c1): `install` keeps it, and
for a phone installed before this, `module:FILE` takes it from the file
without touching the installed phone. The firmware passes the phone's
start-up tests and answers its commands, but there is no radio yet: a
search for devices finds none and goes on until cancelled, and nothing
finds the phone. It runs only while Bluetooth is on in the phone and for
the start-up tests.

The module of a real phone has a Bluetooth address of its own, in its
flash. Its first three bytes name the maker of the module (006057 is
Murata), the other three are the module's serial number. The emulated
phone has Murata's part and a random number, made the first time the
emulator starts and kept from then on, so that paired devices know the
phone again. To see or change it:

```text
ngage-emu btaddr                    # show it
ngage-emu btaddr random             # use a new random one at each start
ngage-emu btaddr fixed              # use the kept one again (the default)
ngage-emu btaddr 00:60:57:12:34:56  # keep this one: 12 hex digits, colons or not
```

Do not use a real phone's address: two devices with the same one disturb
each other. The stand-in and the module's own firmware both report the
address; a host controller keeps its own.

`--bluetooth WHERE` does the same for one run. On Windows the controller
must be bound to the WinUSB driver (Zadig does this), which takes it away
from Windows until its own driver is put back: use a spare USB Bluetooth
dongle, not the PC's built-in controller. `ngage-emu bluetooth` also lists
the controllers another Windows driver holds, which the phone cannot use. Intel's built-in controllers
also need their firmware loaded by their own driver before they answer
standard HCI. On Linux, take the controller down first (`btmgmt -i hci0
power off` or `hciconfig hci0 down`) and run the emulator with the
CAP_NET_ADMIN capability (or as root).

### The PC's own adapter on Windows, through WSL

```text
ngage-emu bluetooth wsl             # at every start from now on (off ends it)
ngage-emu run --bluetooth wsl       # for one run
```

This lends the PC's own Bluetooth adapter to the phone. The Linux in WSL 2
drives it, as most built-in adapters need their maker's firmware loaded,
which Linux does for Intel, Realtek and Broadcom chips. The driver in
Windows stays as it is, but from start to quit Windows and everything
connected to it (mouse, headset, controllers) are without Bluetooth.
Windows has the adapter back when the emulator quits, also after a crash.
If it should ever stay away: `usbipd detach --all`.

What it takes:

- WSL 2 with a Linux that has a C compiler (`cc`), and a kernel with the
  btusb module (6.18.58.1 has it, without MediaTek support; `wsl --update`
  brings the newest).
- [usbipd-win](https://github.com/dorssel/usbipd-win), and its permission
  to lend the adapter, once, in a terminal run as administrator:
  `usbipd bind --busid 1-6`. `usbipd list` shows the adapter's bus id.

With several adapters, `wsl:1-6` takes the one at that bus id.

An Intel 8087:0A2B kept the firmware Windows had loaded, so WSL needed no
firmware file. If `dmesg` in WSL reports a missing one, it is in the
linux-firmware collection (Debian: firmware-iwlwifi for Intel,
firmware-realtek for Realtek).

Tried with that Intel adapter: the emulated phone finds a real N-Gage and
pairs with it. Sending files and multiplayer have not been tried yet.

The emulator builds tools/bthci.c in WSL for this, a server that hands the
adapter's HCI packets to 127.0.0.1:9254. It also runs by itself (`bthci
hci0` as root), for a Linux machine whose adapter the emulator should use
through `tcp:HOST:PORT`, with the port forwarded to that machine.

### What passes

What passes: commands, events and ACL data. Nokia's own commands (the
module firmware's self-tests) are still answered by the stand-in. Voice
over SCO does not pass: the phone sends it on PCM lines to its module,
which are not modelled. The phone uses the controller's Bluetooth address.

The emulator looks at the controller only while Bluetooth is on in the
phone: while one of its commands waits for an answer, a scan is enabled,
an inquiry, connection or name request runs, or a connection is up. With
Bluetooth switched off the controller is left alone and costs nothing.

## Application launch

Stage an `.exe` or `.app` on a temporary card:

```sh
ngage-emu run --app FILE --recognizer FILE.mdl
```

Build the recognizer with `ngage-setup --ngage-link-only`. If `NGAGESDK` identifies the toolchain, `--recognizer` defaults to `lib/ngagelink/ngagelink.mdl`.

The recognizer waits until the phone has booted far enough for an application to have the screen. One built before 27 December 2026 starts the application after a fixed 5 seconds, while the splash screen still covers everything: an SDL application then ends with "App. closed Main", and a debugger loses it after its first breakpoints. Rebuild the recognizer if that happens.

For `.app` files, matching `.rsc`, `_caption.rsc`, `.aif`, and `.mbm` resources alongside the app are staged too. A card folder or zip may supply additional files. Application launch is not an official production-ready feature; launch failures appear in the guest log and window.

A real card image cannot be combined with `--app` or `--mmc-writable`.

## Debugging

Together with the [N-Gage SDK](https://github.com/ngagesdk/ngage-toolchain), the emulator can be used for source-level debugging. It has a GDB server built in, so no phone or Bluetooth is needed: set breakpoints in the C or C++ source, step through it and look at variables. The SDK's example projects have "Debug ... on emulator" entries for Visual Studio and VS Code. See also the SDK's [ngage-link guide](https://github.com/ngagesdk/ngage-toolchain/blob/main/docs/NGAGE-LINK.md).

For a debug-built SDK `.exe`, stop at application startup:

```sh
ngage-emu run --gdb-app --app FILE
```

A step in the application goes past interrupts and over kernel calls, and ends in the same thread. The executable must contain the current SDK debug stub. Rebuild it after updating the SDK. `.app` debugging is not supported.

Start a GDB remote server:

```sh
ngage-emu run --gdb [PORT]
```

The default port is 2345. Connect from GDB with:

```text
target remote :2345
```

Use `--gdb-wait [PORT]` to stop at boot until GDB connects. The debugger controls the whole phone, not only the program, with virtual addresses through the current MMU, so pausing or stepping can stop in other code. Thread-aware debugging is not supported.

Serve the phone's FBUS service port to a service tool or a script:

```sh
ngage-emu run --fbus [PORT]
```

The bytes on the line are carried as they are over TCP on 127.0.0.1. The default port is 2346.

## Monitor

`--monitor [PORT]` lets a program watch and change the running phone, on
127.0.0.1 (port 2347 by default), one program at a time. `ngage-emu-gui` uses
it; a script can as well. It is a line protocol: every line gets one answer
line, `ok ...` or `err <reason>`. The first line has to be `NGMON 1`.

```text
status                 ok status state=running cycles=N hz=N ticks=N model=NEM-4 (or RH-29)
regs                   ok regs R0 ... R15 CPSR SPSR
mem v|p ADDR LEN       ok mem ADDR BYTES          virtual or physical, up to 4096 bytes
poke v|p ADDR BYTES    ok poke N                  RAM only; N bytes were changed
sense                  ok sense adc=... reads=... zocus=REF,SAMPLE,READS
adc CHANNEL VALUE      as sense
zocus REF SAMPLE       as sense
sense default          as sense
battery                ok battery on=1 charge=P capacity=N load=N auto=A speed=N open=MV mv=MV charger=C volts=V limit=N charging=N
battery SPEC           as battery                 see Battery; with it, adc 9, 10, 12 and zocus are refused
faults                 ok faults used=U bits=N n=N FAULT|FAULT...
fault SPEC             as faults                  adds one, see Fault injection
fault remove N         as faults                  the N-th of that list, from 0
fault clear            as faults
msgs N                 ok msgs first=N next=N CYCLE,TICKS,WAY,BYTES ...   from message number N on
msg BYTES              ok msg                     puts a message in, see Messages
level [DBM]            ok level DBM               the signal at the phone
call                   ok call state=S way=W number=N
call from [NUMBER]     as call; the network calls the phone
call end               as call; the other side hangs up
sms                    ok sms state=S got=N number=N text=TEXT   state of the message for the phone; how many the phone sent, and the last of them
sms NUMBER TEXT        as sms; the network sends the phone a text message, 160 characters at most, none of [ \ ] ^ ` { | } ~
points                 ok points ticks=N J=STATE J=STATE ...   the test points: a level, a rate in Hz, a count, or - for none
tasks                  ok tasks more=0 cycles=N shared=N TASK|TASK ...   the processes, each followed by its threads
pause, run             as status
quit                   ok quit                    ends the run; the state is kept
```

Addresses and bytes are hexadecimal, other numbers decimal. `mem` gives `--`
for a byte that is neither RAM nor flash. `src/frontend/monitor.h` has the
details. Anyone who can open a connection on this computer can use the port
while the emulator runs with it.

## Fault injection

A fault makes one part of the emulated phone misbehave, so that what the
phone does about it can be seen without risking a real one. The emulator only
changes what the part does; the rest is the phone's own firmware reacting.
What each fault rests on, and what the stock firmware did with it, is in
[Injected faults](HARDWARE.md#injected-faults).

Faults come from the front-end's Faults tab, from `--fault SPEC` (may be
repeated) or from the monitor's `fault SPEC`:

```text
cbus uem|zocus|bt|all low|high     serial bus: reads give zeros or ones, writes are lost
flash CHIP stuck OFFSET BIT 0|1    one bit (0-15) of a 16-bit word always reads so
flash CHIP lock OFFSET             the sector is write-protected
flash CHIP fail OFFSET             the sector no longer programs or erases
ram stuck ADDRESS BIT 0|1          one bit (0-7) of a byte always reads so
ram flip ADDRESS BIT               turns that bit over once
load BIT RATE                      an underfed processor: loads lose that bit (0-31), RATE in a million
glitch PC COUNT skip               once, the COUNTth time it runs, the instruction at PC is skipped,
glitch PC COUNT load BIT           ... or the next load after it starts loses a bit,
glitch PC COUNT code BIT           ... or the instruction itself does
sim open                           the SIM card's contacts are open
card open                          the memory card's contacts are open
key NAME stuck|dead                a key is always pressed, or never works (5, select, lsoft, ...)
power cut                          the battery goes away
power cycle                        the battery goes away and comes back at once
at CYCLE SPEC                      any of these, but only from that CPU cycle on
```

OFFSET (below 800000), ADDRESS (A000000-AFFFFFF, physical) and PC (virtual)
are hexadecimal, other numbers decimal. The C: drive starts at chip 1, offset
400000. A fault stays through the phone's restarts until it is removed, and
the same faults give the same run.

For example, the bus to the power chip shorted from the start, and the
battery pulled 50 seconds in:

```sh
ngage-emu run --fault "cbus uem low"
ngage-emu run --fault "at 5200000000 power cut"
```

A run in which a fault took effect leaves the kept phone and the card folder
as they were. `--keep-damage` keeps what it wrote, for example to see how
the phone starts after a power cut in the middle of a flash erase. Use a copy
of the data directory for that (`NGAGE_EMU_DATA`).

A battery voltage below 2.8 V (`--adc 12 90`) switches the phone off at once.

## Controls

Press F11 to toggle fullscreen. The window uses the largest whole-number integer scale that fits. Fullscreen fits the game screen and may clip the surrounding bezel when necessary.

| N-Gage | Keyboard | Gamepad |
|---|---|---|
| Navigation | W A S D, arrow keys | D-pad, left stick |
| Rocker press | Space, Enter | Cross/Square, left stick click |
| 1-9, 0 | Phone keypad layout on the number pad and number row | Face and right-stick buttons |
| * and # | Numpad / and * | Left and right triggers |
| Left / right softkey | Q / E, F1 / F2 | Left / right shoulder |
| Green / red | F3 / F4, Escape | |
| Menu, C, pencil | Tab, Backspace, Shift | Guide, Back |
| Power | F12 | |
| Radio, music (not on a QD) | F7, F8 | |

### A real N-Gage as the controller

A phone with [PhantomOS](https://github.com/ngagesdk/PhantomOS) can be the controller, with all its
keys, over Bluetooth on Windows and Linux:

1. Pair the computer with the phone once: Bluetooth, Pair on the phone.
2. On the phone, open Apps, Gamepad.
3. `ngage-emu run --controller auto` takes the first paired phone called "N-Gage ..."
   (Windows). `--controller 00:60:57:12:34:56` takes the one with that address, which the
   phone's Bluetooth page shows. In `ngage-emu-gui` it is "N-Gage as controller", under
   Launch, Window and controller.

The order does not matter: the emulator goes on trying until the phone is there, and
again after it was gone. Keyboard and gamepad work beside it. To leave the app on the
phone, hold both softkeys for a second. The emulated phone gets both keys, too, for
that time.

## Flash and state

Phone writes are stored next to the installed firmware in `FLASH-CHANGES.BIN` and restored on the next run. `run --fresh` discards those changes and starts from the installed firmware.

Set `NGAGE_EMU_DATA` to another folder to keep the installed firmware,
flash changes and settings there instead, for example a copy of the data
folder for a test that should not change the saved phone state.

Every installed firmware has its own flash changes: they are blocks of its flash and fit no other. If a firmware is replaced or removed while its phone runs, what that phone saves at the end of the run is not kept.

`install --replace` replaces the flash image, flash changes, and old audio DSP image after a warning. An audio DSP image can be installed alone without removing main firmware or flash changes.

## Profiling

`--profile` prints emulation timing, idle time, host timing, slow-path frequency, device register activity, and sampled hot code when the run ends. It is useful for diagnosing slow games.

The phone's code is translated to machine code as it runs (x86-64 and AArch64). `--interpreter` runs it with the slower interpreter instead; the phone behaves the same, to the cycle, so it is only for checking the emulator.

`--verbose` enables additional device logs. `--trace` enables general trace output. `--trace-mmcif` logs memory-card interface requests and replies.

If the emulator crashes, it reports the CPU address, mode, cycle count, and memory-card command and state on stderr.

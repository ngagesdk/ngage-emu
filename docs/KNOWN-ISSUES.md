# Known issues

These are problems seen when running the phone, kept here until they are fixed.
Each entry says what was seen and what is known about it. A cause marked [HYP]
is a guess that has not been checked against the ROM.

## V3.30 stops at the logo with its own audio DSP image

NEM-4 V3.30 (nem433.0c1 with a language pack) and its audio DSP image
E330A300H405.USB stop the emulator at the NOKIA logo: "DMA channel 2:
unaligned element at byte 00529E not modelled", 8.6 million cycles after the
DSP's start. With `--adsp-stand-in`, or without the image, the same phone
starts as far as the time prompt. V4.03 with its image is not affected.

## A full C: drive leaves a white screen

A real N-Gage is known to show a white screen when its internal memory
(C:, about 3.7 MB of LFFS in flash) is full, and to switch itself off,
its display fading as when the supply is cut; it cannot then start again
(the "white screen of death"). Owners report this, and tools that fix it
format C: over the FBus serial port. It has not been reproduced on a
real phone here.

What the emulator shows depends on what fills C: (`device/ngfill`):

- A few large files, 0 bytes free: the phone mounts C: normally (EStart
  formats C: only when the mount fails, see docs/ACCURACY.md), then shows
  "App. closed MsvServer" and "Telephone: Not enough memory to perform
  operation", and the idle screen stays white under the status bar. It
  was still on after 90 G cycles, about 15 minutes.
- 1576 files of 2 KB, 224 bytes free, filled before the phone ever
  finished a boot (ngfill run on a fresh C:): once the time and date
  prompts of that first boot are answered, the Symbian kernel restarts
  the phone (reason 26, the kernel's restart) just after the EPOC Monitor
  Server starts, and goes on doing so after every boot, the white NOKIA
  screen between: 32 restarts in 120 G cycles (39 KB free), with no
  switch-off. [HYP] the first boot cannot create the files it needs.
- The same fill after one complete boot (174 bytes free): the next boot
  shows no prompts and reaches the idle screen; no restart.

So only a C: filled before the phone's first boot restarts, which a used
phone never meets: the emulator does not reproduce the real white screen
yet. ENOS has a "TOO_MANY_RESETS" start-up reason that leads to a
switch-off (strings at flash 0x2CF3EC); the emulator never reached it.

The emulator never switched off by itself. On a phone the UEM's watchdog
cuts the supply when it is not written for a while: one write of 1 to
UEM register 0x12 (device/ngbench/tests/watchdog.txt) switched a NEM-4
off within 22 s [DEV], see HARDWARE.md. The emulator models it, and the
phone kept writing it in every run above.

An earlier report here of a hang at the white NOKIA screen with a
switch-off 32 s later came from the emulator: it erased 0x7E0000 as a
16 KB sector where the phone's driver expects 64 KB (fixed in flash.c).

One white screen is reproduced: a C: that cannot be opened, on a phone
without a stored request to format it (docs/ACCURACY.md, C: drive). The
phone then restarts about every 3 s, too early to load a recognizer from
the memory card.

`device/ngreset` is a memory card that wipes and formats C: without other
hardware, whatever its state. It runs in place of a program that the
start-up looks for on the card before the ROM. It replaces ngrescue, a
recognizer that moved files from a full C: to the card and never ran in the
case above. ngreset works in the emulator, and it cured a real phone with
V3.30 that was stuck in a boot loop.

## Formatting a memory card takes minutes

The Memory card application's format writes every block of the card, one
block at a time, and waits for the card after each. That takes 0.8 ms a
block on a phone too, for the card's own time to store it (HARDWARE.md,
"Memory card"), and 22 ms more at each new 64 KB: about a minute for a 32 MB
card at the least, proportionally longer for a larger one.

## Data connections are slow and partly simplified

The cell's network side of GPRS (`src/core/gprs.c`) answers ENOS's own RLC,
LLC, SNDCP, mobility and session management, and `src/frontend/netgw.c`
passes the IP packets on to the host's network through SDL3_net. Missing:

- One timeslot and coding scheme CS-1 only: about 1 KB/s. The phone can do
  more timeslots and CS-2 to CS-4.
- One connection (PDP context) at a time, no ciphering or authentication,
  no compression, LLC's acknowledged mode is not offered.
- Losses on the air are not simulated, and the DSP's quality report always
  says the same. The interference levels in it are left out.
- SDL3_net has streams and datagrams only: no ICMP beyond the gateway, and
  nothing can connect to the phone. It cannot close one direction of a
  stream: when the phone does, the host's stream is closed once the other
  side has been silent for 5 seconds. Fragmented packets from the phone are
  dropped.
- Symbian's resolver repeats a lookup of a name that does not exist and then
  reports a time-out. The answer it gets is "no such name"; whether a real
  network's answer (with an SOA record) ends it sooner has not been tried.

## Ring tone volume is a guess

ENOS tells the cellular DSP the profile's volume level (resource 0xF3,
sub-block 1), but how the DSP turns it into gain is in the DSP's own
program. With `--cdsp-firmware` the tones are the real ones: that program
also takes the low notes away, which the phone's small loudspeaker cannot
play (at one volume setting, 29 dB less at 150 Hz and 2 dB less at 2 kHz).
The stand-in plays DevSound's stream unfiltered and 3 dB quieter for each
level below 10. The audio path the phone sets through ENOS's audio server
(resource 0x0B) is not applied. Loud passages of some tunes are clipped by
the phone's own MIDI mixer (MiniBAE), before the DSP.

## The cellular DSP's own program does less than the stand-in

`--cdsp-firmware` runs the program of the cellular DSP. The phone starts,
registers with the simulated cell and stays on it, with the right signal
bars, plays the real key and ring tones, and opens data connections over
GPRS. What is missing:

- Coding schemes CS-2 to CS-4 for packet data. The cell sends CS-1 and asks
  the phone for it, so nothing uses them.
- Traffic channels. Calls stay on the signalling channel and were not tried;
  SMS is missing as with the stand-in.
- Speed: the DSP is a second processor that runs all the time, so the
  emulator takes about twice as long as with the stand-in.
- The radio path has no noise, no fading and no frequency error, and there
  are no neighbour cells.

## Only a simulated network, without SACCH

The cellular DSP stand-in simulates one GSM cell (`src/core/cell.c`): ENOS
synchronises to it, camps, reads its system information and registers. The
cell assigns an SDCCH, accepts the location update and releases the channel,
and ENOS writes the new location area to the SIM. Once camped, the cell
reports a received level of -60 dBm each multiframe, and the home screen
shows full signal bars and the SIM's service provider name, "EmuTel" (the
test network itself has no name, so without it ENOS shows "001 01"). Data
connections (GPRS) work, see "Data connections are slow and partly simplified". There is
no SACCH, so nothing is measured in dedicated mode. Calls have
their signalling, both ways, but no speech: the other side sounds two short
tones every two seconds, and hears nothing. Any number answers after three
seconds, and `call from NUMBER` on the monitor calls the phone.
Text messages go both ways: `sms NUMBER TEXT` on the monitor sends one to the
phone, and `sms` shows the last one that the phone sent, which goes nowhere
else. They are of 160 characters at most, and none goes out or comes in on the
channel of a call. What follows is how this was found and what is still missing.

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
    serving-cell set-up (`04 13 03 00 00 00 00 50 50 ...`), then waits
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
    F0/0x02 (`04 13 03 09 00 00 00 10 60 ...`) and enters state 0x25, where
    it waits for F0/0x89 again, with the toggle flipped (`89 00`). An
    experiment broadcasting SI1-SI4 by TC and empty paging blocks (Paging
    Request type 1, no identity) every 51-multiframe, and answering each
    F0/0x02 with the toggle, gets ENOS through cell selection: the search
    ends (state 5 -> 8), ENOS sends F0/0x46 (`32 10 32 10 00 01 FF FF`),
    F0/0x0F (the neighbour list, `84 00` then 0xFF fill) and more
    set-ups, RR, RM and MM run their procedures (MM traces 0x138-0x1AF),
    and RR starts a random access: F0/0x1F (`00 04 05 FF ...`) and F0/0x0C
    (`00 00 00 6A ...`, likely the access burst), after which `Ph_ctrl`
    waits for DSP id 0x84 (0x514C965C). Answering 0x84 makes ENOS send a
    second burst (`00 01 09 02 00 37 ...`) and, with no reply on the access
    grant channel, RR gives up the access (traces 0x8F0090-0x8F009F) and
    goes back to idle. F0/0x1F gives the timing advance (byte 0, valid
    with byte 1 bit 0) and the transmit power levels (bytes 2-9, valid with
    byte 1 bit 2), not the access value: ENOS draws that itself and sends it
    as F0/0x0C's byte 2. Byte 3 is a random slot count on top of a fixed
    0x36 or 0x66. RR drops an F0/0x84 whose value does not carry its
    cause. With that,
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
- Started: a real GSM network through a SIMCom SIM800C USB GSM module (a
  CH340 USB-serial chip with the SIM800C behind it, driven with AT commands;
  https://www.simcom.com/product/SIM800C.html) or another AT modem. Done so
  far: the emulator finds such a modem at start-up and the phone takes its
  IMEI (`src/frontend/modem.c`, `docs/USAGE.md`). Still to do: the cellular
  stand-in passing registration, network status, calls and SMS through to
  it, using its SIM and its network. When none is attached, the stand-in
  simulates the GSM network as described above.

Also open for the real firmware: when it reads the memory card itself
(which it does to serve the card over USB, so only with a cable
attached, which is not modelled yet), it stops at DSP address 021C70h on
the opcode 8Dh (bytes 8D 61 8F). TI's SPRU374G has no opcodes 88h-8Fh,
but the code is genuine. A loop called with a constant flag
(`MOV #1,T0` at 45326Fh) swaps the bytes of each word of a sector in
place, and 8D 61 8F, with *AR3 as its X and Y operands, appears to load
the word. The DA250's core may have this instruction where the C5509's
does not; what it does exactly is not known.

## An ECP game's card: the token checked, the game's view not yet

For an ECP-protected game the card token is decrypted from the game's
files and goes into CID bytes 1-8 (see README). Checked: Glimmerati's
files give `00 04 00 0B 24 18 4A 6C`, bytes 1-8 of a real Glimmerati
card's CID (MMC-ID `5075817-6c0100c6-b24184a-7000400`, that is
`07 00 04 00 0B 24 18 4A 6C 01 00 C6 05 07 58 17`). With that MMC-ID in
the name the card gets exactly that CID.

Without a real card's MMC-ID the rest of the CID is made up around the
token (manufacturer 00, revision 0.1, serial 00000001, made 01/2003).
These cannot be computed: nc.dat is one 16-byte block that, decrypted,
holds only the 8 token bytes (two halves, each the token through a
byte-wise affine map, the second the first plus a constant), and one game
image ships on many cards. The two real ECP CIDs known (Glimmerati, and
FIFA 2004 `4a60966f-d80118a9-b37d817-6000400`) both have revision 01 but
different manufacturers (07, 06).

Not checked yet, because only a game asks for it: what the card driver
answers the game. Per RazvanG's review of this integration (after
SecurityLab CFG18), the game asks the MMC driver for its card
information (DoControl 6), 20 bytes with the CID in reverse order, and
takes its token from bytes 14 down to 7, CID bytes 1-8. The CID reaches
the driver as the card sends it, through the response path the CSD takes
too (the phone gets the card's size right from it), and a boot leaves
the CID in memory in the card's own order.

The driver is GD1DRV.ldd, logical device "MmcIf" (the name Glimmerati's
program opens). Read from its code: DoControl 4 picks a card of the
socket, 5 answers which are present, and 6 copies the picked card's CID
reversed into bytes 0-15 and the CSD's CCC field (command classes, bits
95-84) as a 32-bit word into bytes 16-19; 6 fails (-2) unless 4 picked a
card first. DoControl 3 starts something through the card socket and
completes later. So the game can see the whole CID and the CCC, not only
the token.

Bytes 16-19 are not the CCC itself: epbus.dll sorts the card by its
classes (a table at 503FCBAC: no class 0 gives 4; 2 and 4 without 9, 1,
a read/write card; 2 without 4 and 9, 0, a ROM card; 9, 2; else 3).
`--trace-mmcif` (it logs every DoControl of the driver, and for 6 the 20
bytes) on the tester's machine, Glimmerati from an image of its real
card: 4 then 6, three times, each answering the real CID reversed and 0,
a ROM card. A retail game card is a ROM MMC, so a card built for an ECP
game is one too now (classes 0 and 2); before, it was a read/write card
(classes 0, 2, 4-7), answer 1.

The game closing ("App closed") when a race starts was not ECP: its span
renderer saves sp with STMDB sp!, {r4-r12, sp, lr}, which stored the new
sp (ARM7TDMI behaviour) instead of the old (ARM9TDMI), so the caller
returned into data and hit an undefined instruction. Fixed; Glimmerati
from an image of its real card runs a quick race.

The game from a folder whose name has no MMC-ID made the phone restart
when it started: not ECP, but the phone's own check of the card's
nokia.dat (see below), which a made-up manufacturer (00) failed. A CID
made up for an ECP game now takes the manufacturer that nokia.dat gives;
Glimmerati (07) and Glimmerati v0.50 (06) from folders reach the game's
intro.

The card is write-protected (CSD TMP_WRITE_PROTECT, writes refused with
WP_VIOLATION), which ECP games check, unless --mmc-writable is given,
which comes first.

A write to a write-protected card is refused with WP_VIOLATION in the
command's R1, and then nothing more happens: no data phase, no end of
it. On a real card the host still sends its block, the card does not
take it, and the controller reports the missing CRC status. What the
phone's driver waits for then is not modelled yet; it may wait forever.

## A game card's nokia.dat needs the card's real product name

Every N-Gage game card has nokia.dat at its root: the SHA-1 of the CID's
manufacturer (byte 0), product name (bytes 3-8) and one of 128 9-byte
keys in ENOS, picked by the name's last byte (`src/frontend/nokiadat.h`).
When a program on the card starts, the phone's loader (GD1ENG.DLL) has
ENOS check it. If it does not fit, the phone closes its programs and
switches off, about half a minute after the game started. A card from an
image, or from a folder or zip whose name carries the card's MMC-ID, has
the real CID and passes. For an ECP game the product name comes from the
game's files and the manufacturer is found from nokia.dat, as it is for an
MMC-ID in a name: many names have a wrong one (06 where the card has 16, 05
where it has 15), and Splinter Cell Chaos Theory and Operation Shadow were
sold on cards of two manufacturers. Of 61 folders with an MMC-ID and a real
nokia.dat, 15 needed that. Any other
game from a folder without its MMC-ID (Ashen, for one) gets a made-up
product name, which no manufacturer fits: the phone shuts down once the
game has started, and the log says so at start-up. The card's
MMC-ID in the folder's name (or `--cid`) is needed.

The product name can be found from nokia.dat, though the emulator does not
do it: it starts with 00 0B on the N-Gage's cards, which leaves four bytes to
try with the manufacturers 06, 07, 15 and 16, some minutes on four processor
cores. That found 35 of 43 nokia.dat files without an MMC-ID; the other
eight are seven builds of March 2003 and the SDK's test card. Three of the
names were compared with dumps of the real cards and match. The rest of the
CID (OEM ID, revision, serial number, date) is not part of nokia.dat. The
prefix and the search are Project ITERUM's (RazvanG).

# PhantomOS

Runs Linux with a user interface of its own on a Nokia N-Gage (NEM-4) from
its memory card, in place of Symbian. Nothing in the phone's own memory is
changed: without the card it is as it was.

**It is an experiment.** On a phone it finds the network, receives text messages
and takes calls, with speech. Calling somebody and sending messages have been
tried in the emulator only, so do not rely on it, least of all for an emergency call: with a SIM card that waits
for its PIN there is none. The
battery runs down faster than in Symbian, and the phone switches itself off when it is nearly
empty: save your game while the last bar is red. Date and time are Symbian's, and
Settings can change them for Linux. With a time zone chosen there, the Arena's
server sets the clock when the phone signs in.

It is made for the first N-Gage. For the N-Gage QD there is a system of its own on
the card, `ngboot/qd.bin`, which starts on a real QD but **has hardly been tried yet**. It has no
telephone. Its sound and its charging are new and have been tried in the emulator only: stay with
the phone while it charges. On a QD older versions charge without an end: take the
charger out before PhantomOS starts, or update. Repair can only check its memory card. Games start on an emulated QD.

On the first N-Gage, phone, messages and sound need firmware V4.03 (`*#0000#` in Symbian
shows it), because Linux uses the phone software in the phone's flash; with
another one it runs without them, and games have no sound. Games were not tried with
another firmware yet; if one does not start, the Log page (System, Log) says which firmware
it found. Linux works without a SIM card. With one it
switches the radio on, also if Symbian is in its offline mode.

## Install

1. Switch the phone off and take out the card, or connect it to the computer.
2. Extract `nglinux.zip` to the root of the card, so that the folders
   `System` and `ngboot` are at its top. If the card has a `System` folder,
   add to it. The card must be FAT-formatted; other files on it stay.
3. Put the card in and switch the phone on.

Linux starts by itself after some seconds, before the usual start is over.

## A newer version

Extract the new `nglinux.zip` over the old one. Or leave the card in the phone:

1. Pair the computer with the phone, once: System, Options, Bluetooth, then Pair.
2. On Windows, double-click `update.bat` in the zip's folder `nglinux`. Elsewhere
   run `python3 update.py` there. Both need [Python](https://www.python.org/downloads/).

It finds the phone, gets the newest version, sends what changed and offers to
restart the phone. Your games, saves, settings, notes and contacts stay.

## The card as a drive

Copy files to and from the card while it is in the phone, over Bluetooth:

1. Pair the computer with the phone, as for a newer version.
2. On Windows, double-click `drive.bat` in the zip's folder `nglinux`. Elsewhere
   run `python3 drive.py` there. Both need Python, too.

The card is a drive of the computer then, until you close that window. 1 MB takes about
35 s. What you delete there is gone. Close it before you update or play.

## Back to Symbian

- **Once:** choose Power, then Symbian. Or hold C from switching on until
  Symbian's start goes on.
- **For good:** take out the card, or delete
  `\System\Programs\SharedDataServer.exe` from it.

To start Linux only when you want it, delete that file and start
`\ngboot\ngboot.exe` in Symbian with a file manager, or with ngage-link.

## Use

The rocker moves, a press on it or 5 opens, the right softkey goes back. On the
home screen the left softkey and then star lock the keys, and unlock them again.
The menu key goes back to the menu from anywhere; music and the radio go on, and a game
waits. Hold it to go back to what is running, or to end that. In Files, in the folder `card`,
the left softkey copies, moves, renames and deletes files and folders, and makes new
folders. C deletes messages, contacts, calls, notes and files, after a question.

Messages are written with one press for each letter: left and right choose another
suggestion, OK takes it, `#` changes a capital, or to letters and digits between words.
Settings has the language, and a second one to mix with it.

Contacts of another phone or a PC: copy them as a `.vcf` file to the memory card, outside
of all folders, then choose Contacts, VCF files.

**SIS files** for Symbian OS 6 to 8 (Series 60, not 3rd Edition): copy one to the memory
card and open it in Files. The program gets a folder of its own in `nglinux\games` and is
in Symbian then; C deletes it there. Not every program runs.

**Do not disturb:** press the power key and choose it. Calls and messages make no sound then,
alarms still do, and a moon is at the top of the screen. Choose it again to end that.

**Screenshots:** press the power key and choose Screenshot, also in a game. What was on the
screen is then in `nglinux\screenshots` on the card as a PNG file, and in Pictures. C
deletes a picture there, after a question. Who is signed in to Arena (below) can send it from
there, too.

**Games with several players** can play over the Internet with
[PhantomLink](https://github.com/ngagesdk/PhantomLink): the phone connects by Bluetooth to
a bridge, such as PhantomLink's app on an Android phone, and that to a server.
Start the bridge, then choose it once in Apps, Link. The game's files need no
change. PhantomLink's documentation says which games work. Tried in the emulator
only, with Tony Hawk's Pro Skater.

**Arena** shows everybody who has an account at that server and who of them is online, and
you can write to each other. It needs the bridge, and a PhantomLink server from
31 December 2026 or later. The account is that of the N-Gage Arena games: sign in with
its name and password, or with a new name to create it; each N-Gage can have one.

- The phone stays online behind the other pages, and signs in by itself when it starts,
  until you choose Sign out in Options. A message that comes in gives a tone, turns the
  light on and shows whom it is from, also with the keypad locked, and so does the answer to
  one that you sent: delivered, or kept until the other one is online.
- `*` in a talk sends a picture from the card, for example a screenshot; the left softkey
  after Screenshot does, too, and so does the green key in Pictures. It keeps its size and all its colours,
  but takes only a tenth or less of the PNG file on the way; one that is larger than the
  screen is made as large as that. Select opens the marked picture, over the whole screen (up and down mark another one): left and
  right show the others of that talk, the left softkey writes an answer, select saves it as a
  PNG file, and the right softkey goes back to the talk. Both phones need this version: an older one shows
  "A log", or a line for each piece.
- A game has the bridge for itself. While one is open the server keeps your messages, and
  they come when it has ended.
- Everybody there can see your name and whether you are online, and write to you.
- System, Options, Log can send what the phone reported to somebody there, for finding a
  fault; select opens a log that came in. It can also be saved as `nglinux/log.txt`.
  For a fault that makes you restart the phone, switch on "Keep after restart" there first:
  the logs of the last five starts are then in `nglinux/logs`, and under Earlier logs.
- **Send an app or a game:** choose an app in Manager, then Send with Arena, or press hash on
  a game in the list of GNUBoy or Java. The other one sees what it is and how large, and
  nothing comes before they accept it. Both have to stay signed in until it is there. Apps
  have to be `.nga` files, which have their source code inside. An app can do anything on a
  phone, so only accept one from somebody you trust, and only send what you may pass on.
- The messages are in `nglinux/arena` on the card, the last 150. Nothing on the way is
  encrypted between bridge and server.

**Pocket Kingdom on more than one device.** Its save can go to PhantomLink's server
and come back, so that a game goes on with
[PhantomKingdom](https://github.com/ngagesdk/PhantomKingdom), for example on an Android
phone. It needs a bridge, a server that has `sync_tunnel` on, and an N-Gage Arena account
there. The game belongs into `nglinux/symbian` or `nglinux/games`. Start it, save and end it once. Then
choose Options, Sync Pocket Kingdom in Link, with the game ended, and give the
account's name and password. After that the saves are compared each time the
game starts from Symbian and when it ends; "Sync with the game" turns that off, and
the right softkey skips it once. If both saves changed, Link asks which one stays. The phone's
save that was replaced last is `nglinux/link/save-before.dat`. Tried in the emulator
only, and not with the game itself.

- The password lies as it is in `nglinux/link/account.txt`, and nothing on the way
  between bridge and server is encrypted. Use one that you have nowhere else.
- The first save that a new account gets also gives it the phone's serial number (IMEI),
  because PhantomKingdom needs one for N-Gage Arena. An account that has one keeps it.
- The game encrypts its save with the IMEI and with a file on C:. To go on
  with a save from Symbian, copy `C:\System\Shareddata\101fd3dd.ini` from there
  into `nglinux\c\System\Shareddata` in the game's folder, beside its `System`.

**Saves** (Apps) backs up the games' saves and settings, restores and deletes them. The
backups are in `nglinux\saves` on the card, one folder for each game and date: copy them
to a PC, too, because a lost or broken card takes them with it.

**Gamepad** (Apps) plays the games in ngage-emu on a PC with the phone's own keys, over
Bluetooth. Pair the PC once (System, Options, Bluetooth, Pair), open Gamepad, and start ngage-emu with
`--controller auto` on Windows or with the address from the Bluetooth page. Hold both
softkeys for a second to leave it.

**Music** (Apps or the phone's music button, only on the first N-Gage) plays the MP3 files that are on the memory
card, in any folder. The rocker's middle or 5 plays and pauses, left and right choose
another song, up and down the volume. The left softkey has the list of songs, a headset
instead of the loudspeaker, and Stop. The music goes on when you leave the app; it makes
a short pause when something else needs the card, and ends when a program starts. Files opens
songs, too. The card must not have more than 1 GB: the phone's own music chip cannot read a
larger one.

**Radio** is in Music's left softkey and on the phone's radio button. Left and right search for the next station, 4 and 6
go 0.05 MHz further, up and down are the volume, and the rocker's middle or 5 turns it off
and on. In the left softkey, Frequency takes one that you type (1 0 1 3 is 101.3), Save
this station keeps the one you hear under a name, and Stations has the list of those saved
(`nglinux\radio.txt`). It also changes between loudspeaker and headset. The radio plays
without a headset, too, but the headset's cable is the aerial: without it only strong
stations may come in. This has been tried in the emulator only, which has no reception.

**Clock** (Apps) has alarms, timers, a stopwatch, the time in other cities and a calendar.
An alarm rings once or on the days of the week that you choose, and an entry of the calendar at
its time if you want it to. Up to eight timers run at once. They ring over everything, also over a
program or game, which goes on afterwards, and with the screen off. The left softkey is Snooze
(10 minutes), the right one Stop. In the calendar `*` and `#` go a month back and on, `0` to
today. Nothing rings while the phone is switched off, or while Symbian runs.

**GNUBoy** (Apps) plays Game Boy and Game Boy Color games: copy `.gb` or `.gbc` files to
any folder of the card but `System`. `5` is A, `7` is B, the softkeys are Select and
Start, and C opens the menu with volume, colours and the borders that some games
have for the Super Game Boy. `*` changes the border if a game has shown several. In the list
of games `*` makes the chosen one a favourite, or takes that back; favourites have a star and
are on GNUBoy's first page, too. C deletes the chosen game, after a question. The games'
saves are in `nglinux\gnuboy` and stay.

Two players can connect their games with a link cable through Arena, so both have to be
online there and need the game on their own card. C in the game, Link cable, shows who is
online; the other one is asked, or sees "asks you" in that list when GNUBoy was not open
yet. Unplug is in the same place. A byte needs the way to the other phone and back, so
this is for trading and for games with turns. In Tetris a round for two starts, but it
cannot be played: one side crawls, and the other runs on at full speed. So far this has been
tried between two emulated phones only.

**Java** (Apps) has the games in Java (J2ME, `.jar`): copy them to any folder of the card but
`System`. `*` pins the chosen one to the top of the list, or takes that back, and C deletes it,
after a question. Files opens them, too. The rocker and OK, the number keys and the softkeys are the phone's; C
opens a menu with the volume and the end of the game. Their saves are in `nglinux\java`. A game
for a smaller screen is shown in the middle, in black. Not every game
runs: those with 3D graphics (M3G), for playing online, or larger than this screen do not, and
MP3 sound is not heard. So far this has been tried in the emulator only.

**Manager** (Apps) has the apps that others have written for PhantomOS. Copy their files to
`nglinux\apps` on the card: they then appear in Apps with their icon. Manager opens, describes and
deletes them. An app can do anything on the phone and the card, so take only those
that you trust.

**Terminal** (Apps) has a shell with some 100 commands, for those who know Linux: `*` has
the signs, the pencil key is Tab, `rw` makes the card writable. It can also delete
what is on the card, so take care.

**The memory card** can be checked and corrected in Apps, Repair: Check the memory card.
PhantomOS does that by itself when it starts after a hang. What it cannot correct it
leaves alone, and says so.

**A Symbian that stops at a white screen** can be repaired: Apps, Repair. That
empties the phone's drive C:, with Symbian's contacts, messages, settings and
programs, and Symbian starts as on its first day. Before that, everything on C:
is copied to `\ngreset` on the card: the files, as far as Symbian can still read
them, to `C`, and the memory itself to `C.bin`. If that fails, nothing is
emptied. "Only save C:" makes the copies alone. It needs 9 MB on the card. Tried
in the emulator only.

If it does not start, `\ngboot\log.txt` says why. If the phone hangs, take the
battery out for a moment.

**Settings, Deep sleep** makes the battery last longer: at rest a phone took 25 mA instead
of 41. It is on, unless you turn it off there. Calls come through with it on a phone; Arena's
messages have not been tried with it yet. If a phone no longer starts with it, change `deep`
in `nglinux\settings.txt` to 0 on a computer.

`README.md` beside this file has the rest, for those who want to change it. The source is at
https://github.com/ngagesdk/ngage-emu in `device/phantomos` and
`device/ngboot`, and the kernel's in the same release as this file.

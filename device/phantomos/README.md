# PhantomOS

Linux for the N-Gage (NEM-4) and the N-Gage QD (RH-29), started by ngboot (device/ngboot) from the
memory card, with a user interface of its own. What it is for and where it is
going: docs/LINUX.md. It was called nglinux until the end of 2026. Its folder on the
memory card, the download `nglinux.zip` and the addresses for updates still are, so that
phones and servers that have it find their files and the next version.

## Create or update

```
python device/phantomos/phantomos.py E:/
```

`E:/` is the card in a reader, or a folder that serves as the emulator's card.
The first run fetches the kernel's source (about 150 MB) from kernel.org,
checks it, and takes 5 to 10 minutes; later ones build what changed. Only
`ngboot/` on the card is written; the system it had before stays there as
`image.old`, to be renamed back if a new one does not start.

Then start `ngboot.exe` in that folder on the phone. Or use `--autostart`: the
phone then starts Linux by itself with this card, see [CARD.md](CARD.md), the
manual that goes with the ready-made card, `nglinux.zip` of a release. In the
emulator:

```
ngage-emu run --fbus --app device/ngboot/out/build/ngage-release/ngboot.exe FOLDER
```

It needs Python and, on Windows, WSL with clang, lld, llvm, make, flex, bison,
gcc and perl (it says what is missing). `ngboot.exe` is built if the N-Gage
toolchain is set up (`NGAGESDK`), else the one built before is taken.

| Option | For |
| --- | --- |
| `--autostart` | puts the program on the card that starts Linux when the phone is switched on |
| `--files DIR` | puts what is in DIR into the system too |
| `--kernel 6.18.N` | another release of the 6.18 series, checked against the checksums on kernel.org |
| `--work DIR` | where source and build are kept, on Linux; `~/ngage-linux` |

### Over Bluetooth

```
python device/phantomos/update.py
```

This brings a phone that has Linux already up to date without taking the card out.
It gets the newest `nglinux.zip` from GitHub, compares each file with the one on
the phone and sends what changed, the system last
(all of it is about 1.7 MB, one to two minutes). A file takes its place only when it has arrived completely, and the system
before it stays as `image.old`. If the connection breaks, it goes on from there.
The system is nearly all of an update. If the phone has one of the last ten builds from
GitHub, only what is different comes, often less than 100 KB, and the phone makes the
new system of it and its own. Else, and once for a phone whose system is from before it
could do this, all of it comes.

At the end it offers to restart the phone. Games, saves, settings, notes and
contacts are not touched.

`update.py nglinux.zip` sends a downloaded one, `update.py image.bin` only a system
that you built with `phantomos.py --telephone --build image.bin`. `--check` only says
what would be sent. The computer has to be paired with the phone, see "ngage-link"
below, whose protocol this is. The phone is the one that `ngage-link setup` found,
else the N-Gage among the paired devices, or `--device` says its address. It needs
Python 3.9 on Windows or Linux and nothing else; `update.bat` starts it with a double
click. If a new system does not start: hold C while the phone starts, which gives
Symbian, and rename `image.old` back.

### On the phone itself

System, Options, Update PhantomOS gets the newest build without a computer that has
anything but a PhantomLink bridge: the phone asks the server behind the bridge that
was chosen in Apps, Link. It compares, says what is new, and asks before it changes
anything; the rules are those of `update.py`. A game must not run meanwhile, as a
bridge takes one connection.

PhantomLink's server gets the newest build from GitHub when a phone asks, see "Updates
for PhantomOS" in its `docs/BUILD.md`. For another build, or with a server from before it
could do that, the server needs a folder with pages (`www_root` in its settings), and

```
python update.py --publish WWW_ROOT/nglinux
```

puts the build there: the newest one from GitHub, or the `nglinux.zip` or `image.bin`
that is named. An `nglinux-patches.zip` beside it goes there, too. What is there comes before GitHub's.

## The user interface

The rocker moves, select or 5 opens, the right softkey goes back. C asks
whether to delete what is chosen or open: a message, a contact, a call, a note, a file
or folder on the memory card, or whether to end a process; elsewhere it goes back. While something is written C only deletes characters, and
the right softkey asks before a text that is not kept is lost. In lists
the left softkey opens too. The home screen has Contacts, Symbian, Apps, Files,
Arena, Settings and System, and with a telephone (below) Phone and Messages.
There the left softkey and then star within 1.5 s lock the keys and unlock them
again. Symbian lists the folders in `nglinux/symbian` and in `nglinux/games` on the memory card, one for
each game with what the game's own card had. Some commercial games run. C deletes the
chosen one with the saves in its folder, after a question; what Saves has copied stays.
On a QD `*` there gives one game a star (`nglinux/game.txt`), and Select held on the home
screen starts it. That is the key which starts the card's game in Nokia's software.
Apps, by name unless you move them (left softkey, Move; the order is kept in `nglinux/apps.txt`), has Calc, Clock, Notes, Pictures, Terminal, Saves, GNUBoy, Gamepad, Java (the `.jar` games on the card, those pinned with `*` first, in `nglinux/java/favourites.txt`), Manager (for the programs in `nglinux/apps`), Music (with the FM radio; not on a QD), Link (PhantomLink's bridge, for games with several players and for
N-Gage Arena, and Pocket Kingdom's save at its server), the programs in `/apps` and those in `nglinux/apps` on the memory card, with the names and icons that they bring. System's left softkey has Bluetooth, Processes, Log and Update PhantomOS.
Arena has the users of a PhantomLink server, who of them is online, and messages (CARD.md). On the memory card the left
softkey of Files has Copy, Move, Rename and Delete, for whole folders as well: choose Copy
or Move, go to the new place and press it again, or C to leave it.

The sign beside the clock is the battery, with seven bars as under Symbian, and
red for the last one; System has the voltage, too. After half a minute below 3.4 V, or up to
two in the menu, the phone switches itself off, as under Symbian: emptied further it does not
start again until it has been on a charger for a while. A bolt before it means that the
battery is being charged, and System says whether it is full, or the charger was
refused. With a telephone Nokia's phone software counts the bars and charges. On the
QD Linux does, which has been tried in the emulator only (docs/LINUX.md, "Charging on the
QD"). An N-Gage without the telephone is not charged, and System says so. Linux then measures the voltage, with that
software's default factors, so up to about 0.1 V beside the phone's own [DEV:
one phone's].

Two keys work from anywhere: the power key opens Power (switch off, restart,
Symbian with the autostart on the card, Do not disturb and Screenshot), and the menu key goes back
to the menu. Music and the radio go on then, and a program stands still. Held, it opens
Tasks: the programs that run, and the menu. The one chosen goes on where it was, the others
stand still in the meantime and keep their memory; C ends one. The End key ends
the program in front.

Do not disturb, in Power, keeps calls and messages silent until it is switched off there,
also after a restart. A call is still shown, a message does not light the screen, and alarms
ring. A moon beside the clock says that it is on.

Screenshot keeps what was on the screen as the power key was pressed, also of a game, as
`nglinux/screenshots/shot001.png` and so on. Pictures shows them, and sends them to a
user in Arena. `ui/small.h` makes a picture small for that without losing anything: each
pixel is guessed from those around it, and an arithmetic coder writes how that went. A page
of the menu takes about 1 KB, a game up to 20, where the PNG file has 110. It goes as numbered
messages of text, so the server needs no change; the phone that gets it asks for pieces
that were lost with a connection.

Apps with their source code (`.nga`, below) go to somebody in Arena from Manager, and games
from the lists of GNUBoy and Java with hash. `ui/share.h` packs the file and only offers it
(`ui/offer.h`): kind, name, size packed and unpacked, and a CRC. When its owner accepts
that, the other phone asks for the pieces, so a transfer goes on where a connection broke.
The server passes them on and keeps no copy, and both have to be signed in. The phone that
gets it checks the size, the CRC and the name, that an app has source code inside, and that
it is nothing for Symbian. Packing 1 MB takes some 25 s. Tried with two phones in the
emulator, also with either connection cut, not with real ones yet.

The calculator counts from left to right, 2 + 3 x 4 is 20. The digits type, star
is the point, hash is =, C deletes a digit, and the rocker chooses the rest. The
left softkey goes on to Hex, Bin, Oct and Dec: 32 bits, shown in all four at
once, with AND, OR, XOR, NOT and shifts. Dec takes the number as signed, the
others as unsigned, which matters for `/`, `%` and `>>`. The arithmetic is in
`ui/calc.h`, checked by `tests/test_calc.c` with the emulator's tests.

Clock has alarms, timers, a stopwatch, a world clock and a calendar. What is due
comes over whatever is on the screen, as a call does; a program that runs stands
still meanwhile. Alarms, timers and cities are in `nglinux/clock.txt`, the
calendar in `nglinux/calendar.txt`, as text. When something rings is decided in
`ui/alarms.h`, which `tests/test_alarms.c` checks. Nothing switches the phone on
for an alarm.

Notes has notes and lists of things to do. The pencil key opens it, too, from the home
screen, Apps and every list. In a list OK ticks off what is done; its left softkey has
the rest: add, change, move, delete, and remove all that is done; C deletes the list. A note opens to be
read, and OK changes it; its left softkey can make it a list, with a box before every
line but the first. Each is a text file in `nglinux/notes` on the card, with the
title in its first line, so a PC can write them as well; a line that begins with `[ ]`
or, once done, `[x]` makes a list of it. Notes have up to 4000 characters. `ui/notes.h`
knows the lines, checked by `tests/test_notes.c`.

Gamepad makes the phone a controller for ngage-emu on a paired computer: `ngage-emu run
--controller ADDRESS`, with the address that the Bluetooth page shows, or `auto` on
Windows. All keys go there, the menu key and the red one as well; only holding both
softkeys for a second, as the screen says, leaves it. `ui/pad.h` has the few bytes that go
over RFCOMM channel 2, which is there only while the page is open and only for paired
computers. ngage-link's channel stays free.

Saves has the games that have saved something: back up, restore, delete, each asked
before something is lost, and its first line backs up all of them. C deletes a game's
saves. A game's saves are its C:, the folder `nglinux/c` in its own, so its settings go
with them. Each backup is a folder with its date in `nglinux/saves/GAME` on the card,
which a PC can copy as well. Files that Symbian makes there for every game stay when the
saves are deleted. A game that runs has to be ended first. `ui/saves.h` does it, tried
in the emulator.

Files installs SIS files, those for Symbian OS 6 to 8: open one that lies anywhere on the
card. Each gets a folder of its own in `nglinux/games`, called as the package is, and
is in Symbian then, where C deletes it. All of its files go there, also
those for C:, where the program finds them just the same. What it writes to C: itself is
in `nglinux/c` in the folder, as for a game. Texts, parts to choose, languages (English,
or the first one), conditions and SIS files in it work; programs that a package wants to
run as it is installed do not run, and signatures are not checked. Programs run as well as
`epoc.c` knows what they need, which is mostly what games do. `ui/sis.h` does it, checked
by `tests/test_sis.c` and in the emulator.

Pictures lists the BMP, JPEG and PNG files on the card, but not those in `System` and
in the games' folders; Files opens each of them, too. Left and right, or star and hash, go to
the next picture; OK comes closer, three or four times, and then shows all of it again;
the rocker moves about then, and 0 turns it. C asks and deletes it, as in the list. A photo that says how the camera was held
is turned already. At most 400,000 pixels of a picture are kept, so a photo needs about
1 MB, and one of 12 megapixels some ten seconds [EMU]. Progressive JPEGs can lose more
detail, to fit into the memory. `ui/image.h` reads the files, checked by
`tests/test_image.c`.

GNUBoy plays Game Boy and Game Boy Color games: it lists the `.gb` and the `.gbc`
files on the card, each kind by itself and up to 1000, and Files opens each of them,
too. It is [gnuboy](https://github.com/rofl0r/gnuboy) on the card,
`nglinux/bin/gnuboy`, 0.2 MB. `*` in a list makes the chosen game a favourite, and again
takes that back. Favourites have a star and come first on GNUBoy's first page;
`nglinux/gnuboy/favourites.txt` has their paths on the card. C deletes the chosen game,
after a question, and leaves what it saved. Renamed in Files, a game keeps its
saves, but not its star.

| Key | Does |
| --- | --- |
| rocker | the directions |
| `5` or OK, `7` | A and B |
| left softkey, right softkey | Select and Start |
| `*` | the next border, if the game has sent several |
| C | the menu, and back to the game |

The menu has the volume, the colours for games of the first Game Boy (green, unless
another is chosen; Game Boy Color games have their own), the border and one moment for each game that
can be saved and gone back to. What a game saves itself, in its cartridge's battery RAM,
is written to `nglinux/gnuboy` on the card when the game has finished saving, every ten
seconds while it goes on, and at the end.

A game of the first Game Boy that was made for the Super Game Boy as well has its border
around the picture, unless that is switched off in the menu. It is not scaled: of its 256 x 224
pixels the middle 176 x 208 are seen. `gnuboy/sgb.c` takes it from the game while that runs,
as the Super Game Boy does, so `*` and the menu can choose among the last eight that the game
has shown so far and none that is still in the ROM. It leaves out the rest of what that could, such as other colours.
Games that are for the Game Boy Color, too, run in colour and show none.

gnuboy came with assembly for x86. `gnuboy/cpu.S` and `gnuboy/lcd.S` are that for the
N-Gage's ARM: the processor, and the display's lines at the one size and colour depth
that this screen needs. `gnuboy/test.c` runs random programs and pictures through them
and through gnuboy's own C and compares everything that is left.

The link cable (C, Link cable) goes to somebody in Arena. `gnuboy/cable.c` has the serial
port, and two pipes to the user interface, whose `ui/cable.h` sends each byte as a short
message of Arena's, `Cable #session b NUMBER BYTE`; the answer is `a` instead of `b`. These
are not shown or kept, and PhantomLink's server needs nothing for it. The game with the
clock stands still until the answer is there, and the other one's goes on; a byte waits up
to three pictures for a game that does not listen yet. Two emulated phones with a server
on the same computer did 13 to 15 bytes a second. Bluetooth and the internet add to that.
Tetris sends a byte for each picture: its round for two starts, but the game with the clock
makes about 13 pictures a second then, and the other one 60. A game that stands still, in
its menu or behind the phone's, keeps the other one waiting.
One second of a Game Boy takes 0.47 s of the N-Gage at 104 MHz with its picture, 0.91 s
with the C; a small test game runs at the full 60 pictures a second with sound, at
two thirds of the processor's time [EMU].

Java in Apps and Files open games in Java for phones (J2ME: CLDC 1.1, MIDP 2.0, Nokia's UI classes), `.jar`. They run in
[Nano-Java](https://github.com/mostazaniikkkk/Nano-Java), `nglinux/bin/nanojava` on the card, 0.4 MB.
`nanojava/ngage.c` is its screen, keys, sound and menu here; `nanojava/build.sh` says what is changed
in the rest.

| Key | Does |
| --- | --- |
| rocker, OK | the directions and fire |
| `0` to `9`, `*`, `#` | themselves; games often have directions on `2`, `4`, `6`, `8` and fire on `5`, too |
| softkeys | the game's commands |
| C | the menu: volume, end |

The game's objects get up to 4 MB, and a `.jad` beside the `.jar`, of the same name, is read. What a
game saves is in `nglinux/java`. There is no M3G (3D), no network, no Bluetooth, and MP3 and AMR
sounds are silent. Of a file with several programs the first one starts. A game made for a
smaller screen is in the middle, in black, at its own size. Building it needs a Java Development Kit 8
beside what the rest needs; without one the other programs are built without it.

`nanojava/jit.c` compiles the methods that run most to ARM code. What is rare or needs care
goes back to the interpreter, which can go on at any instruction. The code has 384 KB; when
that is full, all of it is made anew. In the emulator, in ms but for the last line:

| | before | now |
| --- | --- | --- |
| a loop, 300,000 times | 1262 | 113 |
| 60,000 calls | 328 | 59 |
| 100,000 elements of an array | 392 | 42 |
| 60,000 new objects | 914 | 386 |
| 40,000 rounds of sums with floats | 173 | 121 |
| pictures a second, tiles with 20 sprites | 28 | 41 |

It was tested with Nano-Java's own tests and 294 random programs, each against a PC's
Java: with the interpreter alone, all compiled at once, and a mix of both.

Terminal is a shell with the commands of [BusyBox](https://busybox.net) 1.37.0, among
them `vi`, `less`, `awk`, `top`, `tar` and `unzip`. BusyBox is on the card,
`nglinux/bin/busybox`, 0.5 MB, so it takes memory only while something of it runs. The
page can be left: the shell stays, until `exit` or its End in the options.

| Key | Does |
| --- | --- |
| `2` to `9`, `0`, `1` | letters, a space, and `-/._`; each press the next one on the key |
| `*` | a page with all other signs |
| `#` | small letters, capitals, digits |
| OK, C | Enter, and deletes |
| rocker | the arrow keys: up and down for the last commands |
| pencil | Tab, which completes names |
| green key | Ctrl+C |

The left softkey has Ctrl+D, Ctrl+Z, Esc, smaller letters (44 x 29 instead of 29 x 17)
and up to 150 lines that have gone up. The card is read-only until `rw` is entered, and
again after `ro`; both are in `nglinux/bin/profile`, which the shell reads at its start
and which is yours to change. `ui/term.h` is the screen, checked by
`tests/test_term.c`. `busybox/build.sh` builds BusyBox with the C library
[musl](https://musl.libc.org), and `phantomos.py --busybox DIR` fetches the sources and
does so, for GNUBoy, too.

Log shows the kernel's messages, errors in red and warnings in orange. Its left
softkey leaves only those, saves the whole log as `nglinux/log.txt` on the card, or sends
the end of what is shown, some 5 KB, to a user in Arena. There select opens it in the same
page, from which it can be saved, too. A restart empties the log. With "Keep after restart"
on it is also written to `nglinux/logs/1.txt`, once a minute if it has something new and
when the phone goes off, and "Earlier logs" shows those of the four starts before. Not
while a game or another program is in front: that one may be writing to the card.

Date and time are Symbian's: ngboot hands them over. Settings can change them for
Linux: digits type over what is there, the rocker goes from one to the next. The
difference is kept on the memory card and Symbian's clock stays as it is. With a time
zone chosen there, the clock is set by PhantomLink's server each time the phone signs in
to the Arena, and goes to summer time and back by itself, also without a connection. In the
emulator without a firmware there is only the time of day until the date is set.

Text is written with the number keys. With a language's words on the card, one
press for each letter is enough, and the line above the softkeys has the words that
it can be, longer ones after those with as many letters:

| Key | Does |
| --- | --- |
| left, right, `*` | choose another suggestion; after the last one is `abc...`, to spell a word that is missing |
| OK | takes the suggestion, with a space; a word that is not known can be spelled then, each press the next character on the key, and is known from then on |
| rocker | with no word begun: moves the cursor in the text |
| `0` | takes as many letters as were typed, and a space |
| `1` | takes the word and writes `.`, again: `,` and other marks |
| `#` within a word | a capital instead of a small letter, or back |
| `#` | words, T9, small letters, capitals, digits |

T9 has only words with exactly as many letters as keys were pressed, and suggests
nothing before the first key. The next text begins with the one of the two, words or
T9, that was used last.

Before a word is begun the line has those that you wrote after the last one before.
Messages and notes start with words, names of contacts with letters. Settings chooses the
language: English, German, French, Spanish, Portuguese, Romanian, Russian, Ukrainian, Turkish
and Vietnamese are in `nglinux.zip`. With "Mixed with" there it suggests the words of a second one, too:
after a word that only one of them has, those of that one come first. What you wrote is
then kept with the first language.

In Vietnamese a word is typed without regard to accents and tones, and the suggestions
have them: `84364` is `tiếng`. Where a word is spelled, and with small letters or capitals,
`*` changes the tone of the vowel before the cursor: none, `á`, `à`, `ả`, `ã`, `ạ`. The words are
single syllables, as the list has them; nobody who speaks the language has checked them.

A file of another language can be made with `tools/words.py`; `nglinux/words/en.ngw` is where
English is. The words stay on the card and are read only while something is written.
What you wrote is in `words/en.txt` beside them, also parts of messages; delete the
file to forget it. Names and passwords for servers are not kept there.

A key turns the light on, and so does a charger when it is plugged in.
Settings has how long it stays on (3 seconds while the keys are
locked), and with a telephone (below) the
ringtone and its volume, and that of a message's sound. A tone plays when it is chosen. Four are built in; for
others, copy WAV files to `nglinux/tones` on the card: PCM, 8 or 16 bits, mono
or stereo, 4 to 48 kHz. MP3 and MIDI files do not play.

For games it has the processor's clock while one runs, 104 MHz as Nokia chose,
123, 130 or 147, and whether the upper right corner shows how many pictures the last
second had. 156 MHz ran for short tests, but games were not stable with it on a
phone. If one stops or the phone restarts, take a lower one. A higher clock should
also use more of the battery.

The memory card is at `/card`. Contacts and text messages are kept there, in
the folder `nglinux`, 200 of each at most. A PC can read and change both files
while the phone is off:

| File | A line |
| --- | --- |
| `contacts.txt` | name, tab, number |
| `messages.txt` | `new`, `read` or `sent`, time, number, text, with tabs between them; the newest message first. In the text `\n` is a new line and `\\` a `\` |
| `words/en.txt` | what was written in that language, for the suggestions: a word, a tab, and the next one; `-` before a tab: only the word is known |
| `calls.txt` | `in`, `out` or `missed`, time, number, with tabs between them; the latest first, 50 at most |
| `notes/1.txt` | a note or a list, see above |
| `saves/GAME/DATE` | a backup of a game's saves, see above |
| `settings.txt` | a name, a tab and a value: `ringtone` (a built-in tone or a file in `tones`), `volume` 0 to 5, `messages` the same for a message's sound, `light` in seconds, `bright` 1 to 5, `screen` the seconds after the light until the screen goes off or -1, `lock` the minutes until the keypad locks itself or 0, `speed` 104, 123, 130 or 147 for games, `fps` 1 or 0, `vibration` of games, 0 (off) to 3 (strong), `deep` 0 to do without deep sleep, `words` the language to write in, `words2` the one it is mixed with, `t9` 1 if writing begins with T9, `zone` the time zone's first city, `summer` 1 if the clock is at summer time, `clock` the seconds by which Linux' clock differs from Symbian's |

The card is open for writing only while one of them is written, and the new
file takes the place of the old one when it is complete. If `contacts.txt` has
lines that are no contact, or more than fit, it stays as `contacts.old` when a
new one is written. Without a card, or with one that cannot be written, both
are kept until the phone is switched off.

Its colours are those of an N-Gage QD: graphite and silver, the orange of its
keys, the red N. `ui/ng.h` has them as `NG_BACK`, `NG_ACCENT` and so on, for
programs too. The icons are [Lucide](https://lucide.dev)'s: to add one, put its
SVG file into `ui/icons`; the build makes `ng_icon_NAME` of it, 24 x 24 with
smooth edges, for `ng_icon()`.

## The card as a drive

`drive.py` makes a drive of the memory card in the phone, over Bluetooth: on Windows a
double click on `drive.bat`, elsewhere `python3 drive.py`. It needs Python 3.9 and
`update.py` beside it, and nothing else, not ngage-link either. Pair the computer as
described below. The drive is there as long as the program runs.

The phone need not be in reach all the time. The connection is made when something is
wanted and ends after a minute without, so that `update.py` gets through. While the phone
calls a bridge or is connected with it, no computer gets through. So Arena leaves the
bridge for 8 s about every minute if a computer is paired, and waits while one is
connected or the Bluetooth page is open. The drive calls again and again for two minutes.
About 29 KB/s come through: 1 MB takes about 35 s. Names can only have the letters of
Latin-1, and dates are not shown. Windows opens no file of more than 50 MB from such a
drive. What is deleted there is gone.

It is a WebDAV server at 127.0.0.1, port 20045, which Windows, GNOME and KDE can open as
a drive. All users and programs of the computer reach it, pages in a browser do not.
Renaming needs `link.c` of the same age on the phone.

It works with a phone and Windows. What the server does is tried with the emulator and on
Linux, too, but not the file managers of GNOME and KDE.

## ngage-link

Linux answers [ngage-link](https://github.com/ngagesdk/ngage-toolchain) over
Bluetooth, under the name "PhantomOS". Choose System, Options, Bluetooth, then
Pair, and pair the computer within two minutes: the page shows the PIN it asks
for. Outside those two minutes the phone cannot be found and pairs with nobody.
The keys are on the card, in `nglinux/bt.txt`: who has that file can connect
as the computer, so treat it like a password. A computer that was paired with
the same phone under Symbian has to be paired again, and Symbian then too.

`info`, `ls`, `put`, `get`, `rm` and `start` work. Beyond the protocol of Symbian's program
files message 0x09 renames (path, new path), and PUT_END can bring the size and the CRC-32
that PUT_BEGIN did not know. `E:\` is the memory card,
`C:\` the system in memory, where changes last until the restart.

| Path | What |
| --- | --- |
| `C:\dev\fb0` | the screen's picture, 176 x 208 pixels of 16 bits, 0x0RGB |
| `C:\out.txt` | what the program started last has printed |

`start C:\reboot` and `start C:\off` restart the phone and switch it off.

`tools/btsim.py` tests this without a phone or a Bluetooth adapter: it is a
Bluetooth controller for the emulator with a computer in reach, which pairs
and connects. Its first lines say how to use it.

The FBUS port has a prompt with a few commands. A burst of typed characters
can lose one when the phone is busy.

## A new program

One C file. `examples/stopwatch.c` is one to start from. This builds it, puts it
on the card of the emulator and starts that, in a few seconds, as Linux itself
is not built again:

```
python device/phantomos/phantomos.py --app device/phantomos/examples/stopwatch.c --run
```

With `--send` instead it goes to the card in a phone, through
ngage-link, and with a drive or a folder to the card there. Apps
shows what is in `nglinux/apps` on the card as soon as it is there.

What comes out is an `.nga` file: one file with the program, what Apps shows of it, and its
source code. All that the program includes from its own folder goes in, and ARM code
(`.S`) beside it, and the program is built from these files only, so none can be missing.
What is outside of that folder is refused, except for PhantomOS' own headers. Manager shows
the source code, and a computer unpacks it into a new folder, or builds the program again
and compares:

```
python device/phantomos/phantomos.py --source my.nga my-source
python device/phantomos/phantomos.py --verify my.nga
```

`--verify` only says yes with the same version of PhantomOS and clang. A phone sees
that there is source code, but not that the program was made of it. Linux starts an `.nga`
file like any program, and other programs work as well, but only `.nga` files can be sent to
others. `ui/nga.h` has the format. A program in
`device/phantomos/apps/` becomes part of the system instead.

`--icon` takes the name of an icon on [lucide.dev](https://lucide.dev/icons),
which is fetched once, or an SVG file like those. `--name` is the name below it;
there is room for about 10 characters. `--version`, `--author` and `--about` are
for the details in Apps' Manager:

```
python device/phantomos/phantomos.py --app my.c --name "My app" --icon calendar-clock --run
```

The same can stand in the first comment of the source; an option goes before it:

```c
/* @name My app
 * @icon calendar-clock
 * @version 1.0
 * @author Me
 * @about What it does. */
```

All of that is in the last 512 bytes of the program (`AppLabel` in `ui/apps.h`), so
others need only this one file, in `nglinux/apps` on their card. Manager in Apps
lists these programs, and opens, describes and deletes them. A program without
an icon has a gamepad.

`ui/ng.h` has the screen, text and keys: `ng_open()` first, then draw into
`ng_px` and call `ng_show()`, and `ng_key()` for the keys. Programs use the
kernel's nolibc, not a full C library: no floating point in `printf`, no `%02d`,
and a file of a program's own goes to `/card`, as in `ui/store.h`.

## Symbian's programs

`symbian/epoc.c` starts a Symbian program with the libraries in the phone's
flash. Programs that draw on the whole screen themselves, like SDL games, work in
the emulator, and so do some commercial games, which use Symbian's user interface.
Sound needs the version with a telephone.
[docs/LINUX.md](../../docs/LINUX.md#symbians-programs) has what is missing. With
the N-Gage toolchain, in `device/phantomos/symbian`:

```
cmake -G Ninja -B out -DCMAKE_TOOLCHAIN_FILE=$NGAGESDK/cmake/ngage-toolchain.cmake
cmake --build out
python ../phantomos.py --app epoc.c CARD
```

Copy `out/hello.exe` to `nglinux/symbian` on the card, start Linux with ngboot on
a NEM-4, choose Epoc in Apps, and see the Log page. Symbian starts a program
in `nglinux/games/NAME/system/apps/X/X.exe` without that, with that folder as E:. `threads.cpp` tests the kernel
calls in `kernel.h`, `files.cpp` the file calls in `files.h`, `window.cpp` the
window and the keys in `screen.h`, `states.cpp` prints what `phone_state()` in
`servers.h` has. The first three print the same on Symbian (`ngage-emu run --app`). For a program, E: is the card and C: the
folder `nglinux/c` on it.

## Files

| Path | What |
| --- | --- |
| `phantomos.py` | creates or updates a system, or builds one program; `build.sh` and `prog.sh` are its parts on Linux |
| `update.py`, `update.bat` | bring a phone up to date over Bluetooth |
| `drive.py`, `drive.bat` | the card in the phone as a drive of the computer |
| `examples/` | a program to start from |
| `symbian/` | starts a Symbian program, among them some commercial games |
| `overlay/` | the N-Gage's files for a Linux 6.18 tree: `arch/arm/mach-ngage` (interrupts, timers, UEM watchdog, restart and power off, FBUS as serial port, display, keys, memory card, Bluetooth), the device tree, and `smp-none.c` and `ethtool/none.c` in place of two parts that are not needed |
| `tools/edit.py` | the lines changed in the tree: build files, start of memory, the cache cleaning of `proc-arm925.S`, what the scheduler does for several processors, and other savings of memory and time |
| `tools/words.py` | makes the word files for writing out of word lists |
| `tools/icons.py`, `tools/fonts.py` | make the icons and fonts for `ui/ng.h` |
| `ngage.config` | the configuration, on top of `allnoconfig` |
| `ui/` | `init.c` the first program, `ui.c` the user interface, `phone.h` the telephone behind it, `sms.h` its text messages, `gsm7.h` their alphabet, `letters.h` the characters of the font, `words.h` writing with suggestions, `notes.h` the lines of notes and lists, `image.h` pictures, `term.h` the terminal's screen, `keyboard.h` its files, `contacts.h` the contacts, `vcard.h` those in VCF files, `calls.h` the last calls, `files.h` copies, moves and deletes, `sis.h` installs SIS files, `inflate.h` unpacks what is in them, `store.h` the files on the memory card, `ring.h` the ringtones, `alarms.h` the alarms, timers and the calendar, `music.h` the music player and the radio, `mp3.h` how long a song is, `settings.h` the settings, `sync.h` Pocket Kingdom's save at PhantomLink's server, with its formats in `pksave.h` and the connection through the bridge in `tunnel.h`, `arena.h` the Arena app's users, messages and pictures, `small.h` makes those small, `share.h` apps and games for its users (`offer.h` what is offered), `nga.h` apps with their source code, `cable.h` this end of GNUBoy's link cable, `update.h` a new system from that server, `patch.c` makes it of a patch (`delta.h`, `pack.h`), `pad.h` the keys for ngage-emu, `calc.h` the calculator's arithmetic, `clock.h` and `date.h` the date and time, `link.c` pairing and ngage-link, `ng.h` for all programs |
| `busybox/` | how BusyBox is built for the terminal, and what its shell reads |
| `nanojava/` | games in Java: Nano-Java's build, screen, keys, sound, menu and compiler |
| `gnuboy/` | GNUBoy: its build, screen, keys, sound and menu, its ARM code and the test of it |
| `apps/` | programs that are part of the system, if any |

`overlay/` is GPL-2.0, like the kernel it becomes part of, and so are the
fonts that programs get from the kernel; `tools/fonts.py` draws the letters they do not have. The icons have their licence beside
them, `ui/icons/LICENSE` (ISC, some MIT).

## In the emulator without a firmware

`ngage-emu` starts `phantomos.bin` next to it when no firmware is installed, and
`--linux FILE` starts any `image.bin`. It then does what ngboot and the phone's
boot code do before Linux: the image at its place in the SDRAM, the processor
at 104 MHz, the UEM's watchdog ready to be set. CI builds the image with every
change and puts it into the packages.

`phantomos.py --qd` builds the system for an N-Gage QD, `qd.bin`. It has
started on a real one; docs/LINUX.md ("Emulator and N-Gage QD") says what it lacks.

## With the phone's cellular software

Nokia's ENOS can run beside Linux, from the phone's flash (docs/LINUX.md,
"Calls"). The user interface then is a telephone as well: signal bars and the
network's name on top, a Phone tile, and a digit on the home screen to dial. A call that comes in shows over whatever is on the screen; a
program that runs stands still until it is over. The phone rings with
the tone from Settings, and programs can play samples through `/dev/sound`. If the SIM
card has a PIN, it is asked for at the start; a blocked card takes its PUK and
a new PIN.

The Messages tile lists the text messages, reads, answers, writes and deletes
them. The title has how many characters are left: 160, or 70 with Cyrillic letters. Up to 70
characters go out with all accents, too; a longer message without those that text
messages do not have, such as the Turkish `ğ`, `ı` and `ş` or the Romanian `ă`, `ș` and `ț`
and the tones of Vietnamese. An envelope in the title bar
shows that there is an unread one. When there are 200, a new one takes the
oldest one's place. A longer message comes in its parts, and characters that
the font does not have show as the nearest letter or `?`.

Contacts show with their names in calls and messages, also if one of the two
numbers has the country's code and the other a 0. Up or down chooses one where
a number is asked for, and `*` in a message adds its sender. VCF files in Contacts adds
the contacts of a `.vcf` file that lies on the memory card outside of all folders (Files
does that for one in any folder), and saves all in `contacts.vcf` there. A contact with
several numbers becomes one for each, with "work" and so on after its name; pictures,
addresses and the like are left out. `ui/vcard.h` reads vCard 2.1, 3.0 and 4.0, checked
by `tests/test_words.c`.

The Send key calls the chosen contact at once. On the home screen, or on the Phone
tile while no number is typed, it opens the list of the last calls (`<` came in, `>`
went out, `!` missed), and calls the chosen one there. `*#06#` shows the IMEI and
`*#0000#` the versions of PhantomOS and the kernel.

A version is like `0.1.0+03d991e`: the project's (in `CMakeLists.txt`), and the commit
that it was built from, as GitHub shows it. `.dev` behind that is a build with changes
that are not committed. System shows it too, also on a QD, which has no telephone.

On a NEM-4 it finds the network, receives messages and takes calls, with speech.
Calling somebody and sending messages have been tried in the emulator only. `phantomos.py --telephone` builds it, and the released `nglinux.zip`
has it. The emulator's packages have the version without, which needs no firmware.

The telephone knows firmware V4.03 of the NEM-4 only (Symbian's games are to run with others,
too, without sound, but were not tried on one), takes 1 MB of memory, and Linux has
no serial console then. ENOS's settings go to a copy in memory, not to the flash.

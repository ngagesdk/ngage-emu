# ngfill

Fills the phone's internal memory (C:) with files, to reproduce the white
screen an N-Gage shows when C: is full. Meant for the emulator; on a real
phone it leaves the phone in that state, so only run it there with a way
to delete the files again (ngreset, which wipes C:, or ngage-link while it
still starts).

## How it works

With no settings `ngfill.exe` fills C: completely by itself. It first
writes files of 2048 bytes, 64 to a folder (`C:\ngfill\dNNN\`), as a
phone's own messages and settings fill C:, until the file server answers
`KErrDiskFull` (-26). Then it writes `C:\ngfill\fillNNNN.bin`, 256 KB per
file, in 64 KB writes, then 16 KB, 4 KB and down to 16 bytes, until
nothing more fits. It reports C:'s free space before and after with
`RDebug::Print` ("ngfill: ...") and in `E:\ngfill\log.txt`.

Settings, each a decimal number in a file on the card:

- `E:\ngfill\leave.txt`: stop that many bytes short of full.
- `E:\ngfill\small.txt`: the small files' size; 0 writes large files
  only (the "Memory full" notes, no restarts).

Deleting `C:\ngfill` frees the space again.

## Build and run in the emulator

```
cmake --preset ngage-release
cmake --build out/build/ngage-release
```

Use a private copy of the emulator's data folder, so the run does not
change the saved phone state (`NGAGE_EMU_DATA`, see docs/USAGE.md):

```
mkdir data
copy %APPDATA%\ngage-emu\FLASH.BIN data\
set NGAGE_EMU_DATA=%CD%\data
ngage-emu run --headless --app out/build/ngage-release/ngfill.exe --cycles 60000000000
```

A fresh C: has about 3.7 MB free. With no settings ngfill left 604 bytes
free (1575 small files, then 4 large ones) in a 60 G cycle run. The next
boot shows what docs/KNOWN-ISSUES.md describes under "A full C: drive
leaves a white screen".

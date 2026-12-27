# ngreset

A memory card that wipes the phone's internal memory (C:) at start-up, for
an N-Gage that stops at a white screen. No key press, cable or flasher is
needed. It replaces ngrescue, which only ran on a phone that got far enough
to load a recognizer.

**It deletes everything on C:** contacts, messages, settings and installed
programs. It does so on any phone it is used in, also on a healthy one. The
memory card, the IMEI and the phone's permanent settings are kept.

## Use

1. Extract `ngreset.zip` to the root of a FAT-formatted memory card. The
   card must hold `\System\Programs\SharedDataServer.exe` and
   `\ngreset\armed.txt`.
2. Charge the phone, put the card in and switch it on.
3. The screen turns black from left to right while the card wipes C:
   ("WIPING C:"), as on the N-Gage QD. Then the phone restarts and formats
   C: behind the white NOKIA screen, and at last asks for the time and date
   as on its first start. This can take some minutes.
4. Delete `\System\Programs\SharedDataServer.exe` from the card.

The card wipes once: when C: is erased it deletes the file that arms it, and
without that file the phone starts as usual. To wipe again, put `armed.txt`
back (its contents do not matter). `\ngreset\log.txt` says what was done. A
card without that log was never run. If the phone wipes C: at every start,
the card can no longer delete the file: take it out.

If the phone loses its power on the way, switch it on again with the card
in. It starts the wipe or the format again from the beginning.

## How it works

The N-Gage QD has a reset like this in its firmware. With green, `*` and
`3` held at power-on, its EStart erases all 64 blocks of C: and then
formats it. The first N-Gage's EStart has no such key check, so the card
does the same.

Early in the start-up, Starter starts `SharedDataServer.exe` without a
path, and the loader looks in `\System\Programs\` on C: and E: before Z:.
The program of that name on the card therefore runs in place of the one in
the ROM, and the start-up waits for it. This happens before recognizers are
loaded. It also happens when C: cannot be opened: EStart then puts a RAM
drive in its place and the phone restarts again and again, too early for a
recognizer.

With `armed.txt` on the card the program:

1. renames `armed.txt` to `begun.txt`. If that fails, the card cannot be
   disarmed either, and it leaves C: alone;
2. asks for a format of C:, and reads the request back. If it was not
   stored, it leaves C: alone. The request is the "AUX start-up reason" 105
   in the phone's permanent memory, without which EStart does not format a
   C: that it cannot open;
3. erases all 64 blocks of C:, when C: is the flash drive, and shows the
   progress. When C: does not open there is nothing to erase first;
4. deletes `begun.txt` and restarts the phone. EStart finds no file system
   on C:, reads the request and formats C:. That happens before the card can
   be read, so the format shows no progress. The start-up clears the request
   once C: works.

A power loss up to step 4 leaves `begun.txt`, and the next start wipes
again. After it the request is still stored, and the phone formats C: at its
next start, also without the card.

Without either file it starts the ROM's `SharedDataServer.exe`.

## Build

```
cmake --preset ngage-release
cmake --build out/build/ngage-release
```

In the emulator:

```
mkdir card\System\Programs card\ngreset
copy out\build\ngage-release\SharedDataServer.exe card\System\Programs\
echo armed > card\ngreset\armed.txt
ngage-emu run card --mmc-writable
```

## Tested

Emulator (December 2026), NEM-4 V4.03. The phone reached the time
prompt of its first start with:

- C: erased, and C: with every third block damaged;
- C: erased and no start-up reason stored, as on a dead phone (FLASHING.md
  12.6). Without the card it restarts about four times and switches off;
- C: healthy, and C: with 33 KB free, filled with small files;
- power lost during the erase and at three points of the format, the card
  then put back in.

With the card used up the phone starts as usual. With a write-protected card
the loader took the ROM's program and C: was left alone.

On a real phone (2026-12-24): a NEM-4 with V3.30 (28-08-2003) that was stuck
in a boot loop starts again after the wipe. What had put it in the loop is
not known. Not tried on the QD.

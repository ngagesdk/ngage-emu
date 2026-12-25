# Symbian kernel objects

Where the phone's kernel keeps its processes, threads and chunks, for tools
that watch the running phone from outside (`src/core/tasks.c`,
`tools/ngps.py`).

Read from NEM-4 V4.03 in the emulator, and checked on V3.30, V3.46 and V3.47:
the globals and the offsets that the tools use are the same on all four, but
the code and vtable addresses differ. **Not checked: the N-Gage QD (RH-29) and a real phone.**

[run] = seen in the running emulator, [ROM] = read from the kernel's code
(V4.03), [HYP] = inferred, not proven. All values are 32-bit little-endian
unless noted; addresses are kernel virtual ones.

## Globals

| Address | Holds |
|---|---|
| `0x80000398` | container of processes [run] |
| `0x8000039C` | container of threads [run] |
| `0x800003A0` | container of chunks [run] |
| `0x800003A4`, `A8` | containers of semaphores and mutexes [run] |
| `0x800003B8`, `C4` | containers of servers and libraries [run] |
| `0x80006740` | the current thread [ROM/run] |
| `0x80006748` | the current process, as the scheduler last compared it [ROM] |

The scheduler sets the current thread at one place [ROM]: `0x50329E3C` in
V4.03, `0x50328E3C` in V3.30, `0x50327E3C` in V3.46 and V3.47. `tasks.c` finds
it by its code and counts the threads' CPU time there. With the CPU in
user mode, the stack pointer lay in that thread's stack in 103 of 103 samples.

`0x800003D0` is not the current thread, though it looks like it on an idle
phone: it always holds the NULL thread.

## Container

| Offset | Holds |
|---|---|
| +08 | slots in use |
| +0C | slots allocated |
| +10 | address of the array of object pointers; a slot can be 0 |

## Every object

| Offset | Holds |
|---|---|
| +00 | vtable |
| +04 | access count |
| +08 | owner object, or 0 |
| +0C | its container |
| +10 | name: address of a length word and UTF-16 text; 0 if it has none |

## Process

| Offset | Holds |
|---|---|
| +14 | priority (350 foreground, 450 high, ...) [run] |
| +18, +1C, +20 | UID1, UID2, UID3 [run] |
| +3C | path of the executable, as a name [run] |
| +78 | process id [run] |
| +80 | entry point, bit 0 set for Thumb [run] |
| +84, +88 | code address and size [HYP] |
| +A0 | its `$DAT` chunk, or 0 [run] |

## Thread

| Offset | Holds |
|---|---|
| +18 | its process [run] |
| +1C | priority relative to the process, signed [HYP] |
| +2C | its `$STK` chunk, which holds the stack and the heap; 0 once dead [run] |
| +34 | top of the user stack [run] |
| +98 | thread id [run] |
| +FC | state, one byte [ROM] |
| +100 | the semaphore or mutex it waits for [ROM] |
| +10C | absolute priority, 0 to 970 [run] |
| +168 | its domain access register, loaded on a switch [ROM] |

States: 1 suspended [HYP], 2 waiting for a semaphore [ROM], 3 waiting for a
mutex [HYP], 4 ready [ROM], 5 running [ROM], 6 dead [ROM/run]. A pause can
fall between a thread blocking and the switch away from it, so the current
thread is not always in state 5; go by `0x80006740`.

## Chunk

| Offset | Holds |
|---|---|
| +14 | its process, or 0 for a shared one [run] |
| +18 | bytes committed, in whole pages [run] |
| +1C | largest size [HYP] |
| +20 | for `$STK`, the stack's size: it is at the start, and the thread's heap comes after it. FFFFFFFF: it holds a stack only, and the thread uses another's heap [run] |
| +24 | for `$STK` with a heap, the top of the stack, as the thread's +34 [run] |
| +28 | home address [HYP] |

A process owns its `$DAT` and its threads' `$STK` chunks. The kernel process
also has `SvData`, `SvStack` and the RAM drive. The shared ones on an idle
phone are the font and bitmap server's two and two of the T9 dictionary's.

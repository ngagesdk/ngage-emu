/* ngage-emu: AMD Am29BDS643G command interface.
 *
 * From the Am29BDS643G data sheet (publication 25692 rev. A amendment 2):
 * word addresses below are 16-bit word addresses within the part; the CPU
 * reaches word w at byte offset 2*w.
 *
 *   Reset                F0 to any address
 *   Autoselect           AA to 555, 55 to 2AA, 90 to (bank)555
 *   Set configuration    AA to 555, 55 to 2AA, C0 to (CR)555: the
 *                        register's bits travel on word address lines
 *                        A12-A19 (burst mode, wait states, clock edge)
 *     then reads          (bank)+00  manufacturer   0001
 *                         (bank)+01  device word 1  227E
 *                         (bank)+0E  device word 2  2202
 *                         (bank)+0F  device word 3  2200
 *                         (sector)+02  sector lock  0000 / 0001
 *                         (bank)+03  handshaking word
 *
 * The values above are the Am29BDS643G's. The N-Gage's Am29N643G answers
 * differently: [ROM] the bootstrap (V4.03, code at 0x9B4) reads word 01
 * from the chip at 0x02000000 and picks its memory layout from it:
 * 22D1 -> the table at 0x744 (one 16 MB flash, 8 MB RAM), 257E or 267E ->
 * the table at 0x830 (7 MB + 4 MB + 8 MB of ROM in the chips at 0,
 * 0x02000000 and 0x04000000, 16 MB RAM). Only the second matches the
 * NEM-4 (its firmware files fill exactly those ranges, and it has 16 MB
 * of SDRAM), so word 01 is 257E or 267E.
 * [ROM] A second check (code at 0x5AD8, its ID read copied to on-chip RAM)
 * reads words 01, 0E, 0F and 03 of every chip and accepts, among others,
 * 257E/2502/2500 and 267E/2602/2600, each only with bit 0 of word 03
 * clear; any other answer from the chips at 0 or 0x02000000 halts the
 * phone. The bootstrap turns the answer into a type, 4 for 257E/2502/2500
 * and 5 for 267E/2602/2600, which ENOS keeps at 0x8000CEB4: a phone reads
 * 4 there [DEV, device/ngbench/tests/flashtype.txt], and the emulator 4
 * with these answers, 5 with the other set. [DEV] The service loader on a
 * phone reports 0001 257E 2502 0040 for each of the three chips
 * (docs/FLASHING.md 8). [HYP] The fourth is word 03: words 00, 01 and 0E
 * come before it, 0F would be 2500, and bit 0 is clear as the bootstrap
 * demands. */
#include "flash.h"
#include "log.h"
#include <stdlib.h>
#include <string.h>

/* The NEM-4's part, for a flash mapped without a description of its own. */
static const NgFlashPart part_64mbit = {
    "flash", 0, 0x00800000u, 0, 0x00200000u, 0x00004000u, 400000u, 400000u, 5000000u, 46, 67, 0, { 0x0001, 0x257E, 0x2502, 0x2500, 0x0040 }, 0
};

/* The sectors a sector erase (0x30) clears. [DS] The Am29BDS643G has 126
 * sectors of 32 Kwords (64 KB) and eight boot sectors of 8 Kwords (16 KB);
 * the NEM-4's chips are top-boot parts (marking N643GT7MI on all three, a
 * board photo). [ROM] But the C: drive's flash driver erases 0x7E0000 as
 * one 64 KB sector and then programs all of 0x7E0000-0x7EFFFF, and erases
 * 0x7F0000, 0x7F4000, 0x7F8000 and 0x7FC000 one by one (a full C:, logged
 * from the emulator); ENOS keeps its settings in 16 KB sectors at
 * 0x7F0000-0x7FFFFF and erases the next one before moving its records there
 * (0x7F4000 after 0x7F0000), so clearing 64 KB there took the settings it
 * was moving from. Nokia's chips answer their own device IDs (see
 * HARDWARE.md), and both drivers agree on four 16 KB boot sectors in the
 * top 64 KB, so that is the layout here. With the data sheet's eight, a
 * C: that filled up programmed over the old data in 0x7E4000-0x7EFFFF and
 * the phone hung in the driver's FIQ handler. */
#define FLASH_SECTOR 0x00010000u

/* [DS] The sector erase times are in the part's description: 0.4 s typical
 * and 5 s maximum for the Am29BDS643G (data sheet "Erase and Programming
 * Performance", per 32 Kword sector). */

/* [DS] Word programming time, typical ("Erase and Programming
 * Performance": 11.5 us typical, 210 us maximum, excluding the command
 * cycles), in nanoseconds. */
#define FLASH_PROGRAM_NS 11500u

/* [DS] The longest a program may take (same table, and the same in the data
 * sheet of the RH-29's Samsung parts, as is the typical time). [HYP] A
 * sector that fails sets DQ5 then: the "internal pulse count limit" itself is
 * not given. */
#define FLASH_PROGRAM_MAX_NS 210000u

/* [DS] How long a protected sector gives status before the bank reads the
 * array again, unchanged (DQ7, DQ6). */
#define FLASH_LOCKED_PROGRAM_NS 1000u
#define FLASH_LOCKED_ERASE_US   100u

/* [DS] The part has four banks of 16 Mbit (2 MB each, CFI bank region
 * information); an erase makes only its own bank read status, the others
 * still read the array (simultaneous read/write). On the NEM-4 the C:
 * drive fills the two upper banks of the chip at 0x02000000, the ROM code
 * the lower two. The RH-29's chips have 16 banks each (model.c). */
static u32 bank_of(const NgFlash *f, u32 off) { return off & ~(f->part->bank - 1u); }

/* The size of the sector holding `off`. */
static u32 sector_size(const NgFlash *f, u32 off)
{
    return off >= f->part->size - FLASH_SECTOR ? f->part->boot : FLASH_SECTOR;
}

/* The first byte of the sector holding `off`. */
static u32 sector_base(const NgFlash *f, u32 off)
{
    return off & ~(sector_size(f, off) - 1u);
}

/* The number of the sector holding `off`. */
static u32 sector_index(const NgFlash *f, u32 off)
{
    const u32 top = f->part->size - FLASH_SECTOR;
    return off < top ? off / FLASH_SECTOR : top / FLASH_SECTOR + (off - top) / f->part->boot;
}

/* [DS] The RH-29's parts protect every sector at reset. 0x60 to any two
 * addresses, then 0x60 to the sector with A6 high opens it, with A6 low
 * protects it again; further third cycles do more sectors, 0xF0 ends it
 * (K8S2815ET(B)C, "Block Protection & Unprotection"). [ROM] medint.pdd opens
 * its drive's sectors with byte offset 0x84 (0x50380020), ENOS its settings'
 * sector before a write and protects it after with 0x84 and 0 (flash
 * 0x27AE6A). [HYP] 0 has A1 low, where the data sheet wants it high: only A6
 * is looked at. */
static void sector_open(NgFlash *f, u32 off, int open)
{
    const u32 n = sector_index(f, off);
    if (n < NG_FLASH_SECTOR_MAX) {
        f->open[n / 8] = (u8)((f->open[n / 8] & ~(1u << n % 8)) | (open ? 1u << n % 8 : 0u));
    }
}

static int sector_state(const NgFlash *f, u32 off)
{
    const u32 n = sector_index(f, off);
    int i;
    if (f->part->protects && n < NG_FLASH_SECTOR_MAX && !(f->open[n / 8] >> n % 8 & 1)) {
        return NG_FLASH_LOCKED;
    }
    for (i = 0; i < f->bad_n; i++) {
        if (f->bad[i].sector == sector_base(f, off)) {
            return f->bad[i].what;
        }
    }
    return 0;
}

void ng_flash_bad_sector(NgFlash *f, u32 off, int what)
{
    if (f->bad_n < NG_FLASH_BAD_MAX) {
        f->bad[f->bad_n].sector = sector_base(f, off);
        f->bad[f->bad_n++].what = what;
    }
}

/* Whether a read at off gets an ID: [DS] the other banks go on giving their
 * contents. */
static int reads_id(const NgFlash *f, u32 off) { return f->autoselect && bank_of(f, off) == f->id_bank; }

static u16 id_word(const NgFlash *f, u32 w)
{
    switch (w & 0xFFu) {
    case 0x00:
        return f->part->id[0];
    case 0x01:
        return f->part->id[1];
    case 0x02:
        return 0x0000; /* sector unlocked */
    case 0x03:
        return f->part->id[4];
    case 0x0E:
        return f->part->id[2];
    case 0x0F:
        return f->part->id[3];
    default:
        return 0xFFFF;
    }
}

/* The live contents: the writable overlay once anything has been
 * programmed or erased, otherwise the read-only initial image. */
static const u8 *contents(NgFlash *f) { return f->ram ? f->ram : f->array; }

static u16 array_word(NgFlash *f, u32 off)
{
    const u8 *a = contents(f);
    if (off + 1 < f->size) {
        u32 v = (u32)a[off] | ((u32)a[off + 1] << 8);
        return (u16)(f->stuck.n ? ng_stuck_read(&f->stuck, off, 2, v) : v);
    }
    return 0xFFFF;
}

/* Make the part writable: copy the initial image into a RAM overlay the
 * first time the guest programs or erases a word. The overlay lives for
 * the run (the C: drive is not yet saved to disk). */
static int ensure_ram(NgFlash *f)
{
    if (f->ram) {
        return 1;
    }
    f->ram = (u8 *)malloc(f->size);
    if (!f->ram) {
        ng_log(NG_LOG_WARN, "%s: out of memory for writable overlay", f->name);
        return 0;
    }
    if (f->array) {
        memcpy(f->ram, f->array, f->size);
    } else {
        memset(f->ram, 0xFF, f->size);
    }
    return 1;
}

/* The bank that holds off starts or stops to read status. */
static void bank_changed(NgFlash *f, u32 off)
{
    ng_bus_part_changed(f->bus, f, bank_of(f, off), f->part->bank);
}

/* Ends the erase once its time is up. */
static void erase_update(NgFlash *f)
{
    if (f->erasing && !f->failed && !f->suspended && f->now && *f->now >= f->erase_end) {
        f->erasing = 0;
        bank_changed(f, f->erase_sector);
    }
}

/* Ends the word program once its time is up. */
static void program_update(NgFlash *f)
{
    if (f->programming && !f->failed && *f->now >= f->prog_end) {
        f->programming = 0;
        bank_changed(f, f->prog_off);
    }
}

/* [DS] DQ5: the time limit is exceeded. [HYP] DQ7, DQ6 and DQ2 go on as
 * before until a reset command. */
static u16 dq5(const NgFlash *f, u64 end)
{
    return (u16)(f->failed && *f->now >= end ? 0x0020u : 0u);
}

/* 1 if a read at `off` returns program status: it is in the bank of the
 * word being programmed. */
static int reads_program_status(NgFlash *f, u32 off)
{
    program_update(f);
    return f->programming && bank_of(f, off) == bank_of(f, f->prog_off);
}

/* [DS] Status word read from the programming bank (Table 12): DQ7 is the
 * complement of the datum's DQ7 (Data# polling), DQ6 toggles on every
 * read, DQ5 = 0 (within the time limit), DQ2 does not toggle. Other bits
 * read 0 [HYP]. */
static u16 program_status(NgFlash *f)
{
    f->toggle ^= 0x0040u;
    return (u16)((~(u32)f->prog_data & 0x0080u) | (f->toggle & 0x0040u) | dq5(f, f->prog_end));
}

/* [DS] Status word read from the erasing bank ("Write Operation Status",
 * Table 12): during the erase DQ7 = 0 (complement of the erased data),
 * DQ6 toggles on every read, DQ3 = 1 (the sector erase timer has run out:
 * [HYP] the 50 us window for adding sectors is not modelled), DQ2 toggles
 * when the read is in the erasing sector. In erase suspend, reads in the
 * suspended sector give DQ7 = 1 and DQ2 toggling, DQ6 still. Other bits
 * read 0 [HYP]. */
static u16 erase_status(NgFlash *f, u32 off)
{
    int in_sector = sector_base(f, off) == f->erase_sector;
    u16 s;
    if (f->suspended) {
        if (in_sector) {
            f->toggle ^= 0x0004u;
        }
        return (u16)(0x0080u | (f->toggle & 0x0044u));
    }
    f->toggle ^= in_sector ? 0x0044u : 0x0040u;
    s = (u16)(0x0008u | (f->toggle & 0x0040u) | dq5(f, f->erase_end));
    if (in_sector) {
        s |= (u16)(f->toggle & 0x0004u);
    }
    return s;
}

/* 1 if a read at `off` returns erase status instead of the array. */
static int reads_status(NgFlash *f, u32 off)
{
    erase_update(f);
    if (!f->erasing) {
        return 0;
    }
    if (f->suspended) {
        return sector_base(f, off) == f->erase_sector;
    }
    return bank_of(f, off) == bank_of(f, f->erase_sector);
}

static u32 flash_read(void *ctx, u32 off, int size)
{
    NgFlash *f = (NgFlash *)ctx;
    u32 lo, hi;
    if (reads_program_status(f, off)) {
        lo = program_status(f);
        if (size == 1) {
            return (off & 1) ? lo >> 8 : lo & 0xFF;
        }
        if (size == 2) {
            return lo;
        }
        return lo | ((u32)program_status(f) << 16);
    }
    if (reads_status(f, off)) {
        lo = erase_status(f, off);
        if (size == 1) {
            return (off & 1) ? lo >> 8 : lo & 0xFF;
        }
        if (size == 2) {
            return lo;
        }
        hi = erase_status(f, off + 2);
        return lo | (hi << 16);
    }
    if (f->status) {
        /* Intel ready status (bit 7); the array is read-only here, so no
         * program or erase ever fails. [HYP] */
        u32 s = 0x0080u;
        if (size == 4) {
            s |= s << 16;
        }
        return s;
    }
    if (reads_id(f, off)) {
        if (size == 4) {
            /* [DEV] flashid.txt, flashid_qd.txt: a cache line fill, a burst,
             * gets word 00 (the maker) at every address. */
            return id_word(f, 0) * 0x00010001u;
        }
        if (size != 2) {
            ng_bus_unhandled(f->bus, f->name, f->base + off, 0, size, 0);
            return 0;
        }
        if (((off >> 1) & 0xFFu) == 2u && sector_state(f, off) == NG_FLASH_LOCKED) {
            return 0x0001; /* [DS] sector lock verify */
        }
        return id_word(f, off >> 1);
    }
    lo = array_word(f, off & ~1u);
    if (size == 1) {
        return (off & 1) ? lo >> 8 : lo & 0xFF;
    }
    if (size == 2) {
        return lo;
    }
    hi = array_word(f, off + 2);
    return lo | (hi << 16);
}

/* Reads that return the array unchanged can bypass flash_read (bus.h).
 * While an erase runs, only sectors outside the bank (or, suspended, the
 * sector) that reads status qualify, one sector at a time. */
static const u8 *flash_direct(void *ctx, u32 off, u32 *avail)
{
    NgFlash *f = (NgFlash *)ctx;
    u32 end = f->size;
    if (f->status || reads_id(f, off) || off >= f->size) {
        return NULL;
    }
    if (f->autoselect) {
        end = bank_of(f, off) + f->part->bank;
        end = end > f->size ? f->size : end;
    }
    if (f->programming) {
        /* Not past the programming bank: its reads return status. */
        if (reads_program_status(f, off)) {
            return NULL;
        }
        if (f->programming) {
            end = bank_of(f, off) + f->part->bank;
            end = end > f->size ? f->size : end;
        }
    }
    erase_update(f);
    if (f->erasing) {
        if (reads_status(f, off)) {
            return NULL;
        }
        end = sector_base(f, off) + sector_size(f, off);
        if (end > f->size) {
            end = f->size;
        }
    }
    *avail = end - off;
    return ng_stuck_clear_of(&f->stuck, off, avail) ? contents(f) + off : NULL;
}

static void command(NgFlash *f, u32 off, u32 v, int size)
{
    /* The part decodes command cycles on the low 11 address lines only, so
     * the unlock words 0x555/0x2AA match regardless of the bank or
     * partition base in the higher bits. [ROM] The bootstrap writes 0x55
     * to word 0x2AA, the Symbian flash driver to word 0xAAA; both are
     * 0x2AA in the low 11 bits, which is how one chip accepts both. */
    u32 w = (off >> 1) & 0x7FFu;
    u32 hi = (off >> 13) & 0xFFu; /* config value on word lines A12-A19 */
    v &= 0xFFFF;
    if (size != 2) {
        ng_bus_unhandled(f->bus, f->name, f->base + off, 1, size, v);
        return;
    }

    /* [DS] Commands written during the Embedded Program algorithm are
     * ignored. */
    if (f->programming) {
        program_update(f);
        if (f->programming) {
            /* [DS] After DQ5 the reset command ends it. */
            if (f->failed && v == 0xF0 && *f->now >= f->prog_end) {
                f->programming = f->failed = 0;
            }
            return;
        }
    }
    if (f->erasing && f->failed && !f->suspended && *f->now >= f->erase_end) {
        if (v == 0xF0) {
            f->erasing = f->failed = 0;
        }
        return;
    }

    /* [DS] While a sector erase runs the part takes only Erase Suspend
     * (0xB0); while it is suspended, Erase Resume (0x30) continues it and
     * the other sectors can be read and programmed. [HYP] Suspend takes
     * effect at once (the data sheet allows up to 20 us). */
    erase_update(f);
    if (f->erasing && !f->suspended) {
        if (v == 0xB0) {
            f->suspended = 1;
            f->erase_left = f->erase_end > *f->now ? f->erase_end - *f->now : 0;
        }
        return;
    }
    if (f->erasing && f->suspended && f->cycle == 0 && v == 0x30) {
        f->suspended = 0;
        f->erase_end = *f->now + f->erase_left;
        return;
    }
    /* [DS] Erase Suspend and Erase Resume are ignored when no sector
     * erase is running or suspended. [ROM] The Symbian flash driver can
     * suspend an erase that has just finished (seen at 0x50384D58). */
    if (f->cycle == 0 && (v == 0xB0 || (v == 0x30 && !f->erasing))) {
        return;
    }

    /* Data cycle of a word program (after AA/55/A0): NOR programming only
     * clears bits, so AND the written value into the current contents.
     * Any value is data here, 0x00FF and 0x00F0 included: ENOS's settings
     * store programs 0x00FF and checks it reads back [ROM]. */
    if (f->cycle == 3) {
        const int state = sector_state(f, off);
        u32 ns = FLASH_PROGRAM_NS;
        f->cycle = 0;
        f->prog_old = 0xFFFF;
        if (ensure_ram(f) && off + 1 < f->size) {
            f->prog_old = (u16)(f->ram[off] | (f->ram[off + 1] << 8));
        }
        if (state) {
            /* [HYP] A word that fails keeps what it held. */
            ns = state == NG_FLASH_LOCKED ? FLASH_LOCKED_PROGRAM_NS : FLASH_PROGRAM_MAX_NS;
        } else if (f->ram && off + 1 < f->size) {
            u16 cur = (u16)(f->ram[off] | (f->ram[off + 1] << 8));
            cur &= (u16)v;
            f->ram[off] = (u8)cur;
            f->ram[off + 1] = (u8)(cur >> 8);
        }
        /* The word's bank reads status until it is written. */
        if (f->now && f->hz) {
            f->programming = 1;
            f->prog_off = off;
            f->prog_data = (u16)v;
            f->failed = state == NG_FLASH_FAILS;
            f->prog_end = *f->now + (u64)*f->hz * ns / 1000000000u;
        }
        return;
    }

    /* Reset to read-array (AMD 0xF0, Intel 0xFF) from any other state. */
    if (v == 0xF0 || v == 0xFF) {
        f->cycle = 0;
        f->autoselect = 0;
        f->status = 0;
        f->lock_setup = 0;
        return;
    }

    /* Intel-style lock/status commands the Symbian flash driver also uses
     * on this part. Lock changes are no-ops; the status is always ready. */
    if (f->cycle == 0) {
        if (v == 0x60) {
            if (++f->lock_setup >= 3 && f->part->protects) {
                sector_open(f, off, (off & 0x80u) != 0);
            }
            return;
        } /* lock/config setup */
        if (f->lock_setup && (v == 0xD0 || v == 0x01 || v == 0x2F)) {
            f->lock_setup = 0;
            f->status = 1;
            return; /* (un)lock confirm */
        }
        if (v == 0x70) {
            f->status = 1;
            return;
        } /* read status */
        if (v == 0x50) {
            f->status = 0;
            return;
        } /* clear status */
        /* The bootstrap probes each chip with a lone Intel read-ID (0x90)
         * as well; an AMD part ignores it and keeps reading the array. */
        if (v == 0x90) {
            return;
        }
    }

    /* AMD unlock, then a command in the third cycle. */
    if (f->cycle == 0 && w == 0x555 && v == 0xAA) {
        f->cycle = 1;
        return;
    }
    if (f->cycle == 1 && w == 0x2AA && v == 0x55) {
        f->cycle = 2;
        return;
    }
    if (f->cycle == 2 && w == 0x555) {
        switch (v) {
        case 0x90:
            f->cycle = 0;
            f->autoselect = 1;
            f->id_bank = bank_of(f, off);
            return; /* autoselect (ID) */
        case 0xC0:
            f->cycle = 0;
            f->config = hi;
            return; /* set burst config */
        case 0xA0:
            f->cycle = 3;
            return; /* program: data next */
        case 0x80:
            f->cycle = 4;
            return; /* erase: AA/55/cmd next */
        default:
            break;
        }
    }
    /* Erase: AA 55 80  AA 55  (10 chip | 30 sector). */
    if (f->cycle == 4 && w == 0x555 && v == 0xAA) {
        f->cycle = 5;
        return;
    }
    if (f->cycle == 5 && w == 0x2AA && v == 0x55) {
        f->cycle = 6;
        return;
    }
    if (f->cycle == 6) {
        f->cycle = 0;
        if (!ensure_ram(f)) {
            return;
        }
        if (v == 0x10) { /* chip erase */
            memset(f->ram, 0xFF, f->size);
        } else if (v == 0x30) { /* sector erase */
            const int state = sector_state(f, off);
            u32 s = sector_base(f, off), n = sector_size(f, off);
            const u32 typical = n == FLASH_SECTOR ? f->part->erase_us : f->part->boot_us;
            u32 us = state == NG_FLASH_LOCKED ? FLASH_LOCKED_ERASE_US : state ? f->part->erase_max_us
                                                                              : typical;
            /* [DS] An erase first programs the whole sector to 0. [HYP] One
             * that fails has got that far. */
            if (s < f->size && state != NG_FLASH_LOCKED) {
                memset(f->ram + s, state ? 0x00 : 0xFF,
                       f->size - s < n ? f->size - s : n);
            }
            /* The data is erased at once; the part reads status until the
             * erase time has passed. */
            if (f->now && f->hz) {
                f->erasing = 1;
                f->suspended = 0;
                f->erase_sector = s;
                f->failed = state == NG_FLASH_FAILS;
                f->erase_end = *f->now + (u64)*f->hz / 1000000u * us;
                ng_log(NG_LOG_DEBUG, "%s: erases sector %06X at cycle %llu", f->name, (unsigned)s,
                       (unsigned long long)*f->now);
            }
        }
        return;
    }

    ng_bus_unhandled(f->bus, f->name, f->base + off, 1, size, v);
    f->cycle = 0;
}

static void flash_write(void *ctx, u32 off, u32 v, int size)
{
    NgFlash *f = (NgFlash *)ctx;
    const NgFlash was = *f;
    f->writes++;
    command(f, off, v, size);
    /* Most writes are steps of a command and leave reads as they are; the
     * others change what flash_direct says. */
    if (f->status != was.status || f->autoselect != was.autoselect || f->ram != was.ram) {
        ng_bus_changed(f->bus);
        return;
    }
    if (f->programming != was.programming || (f->programming && f->prog_off != was.prog_off)) {
        bank_changed(f, f->prog_off);
    }
    if (f->erasing != was.erasing || f->suspended != was.suspended ||
        (f->erasing && f->erase_sector != was.erase_sector)) {
        bank_changed(f, f->erase_sector);
    }
}

void ng_flash_reset(NgFlash *f)
{
    if (f->bus) {
        ng_bus_changed(f->bus);
    }
    f->cycle = 0;
    f->autoselect = 0;
    f->config = 0;
    f->status = 0;
    f->lock_setup = 0;
    memset(f->open, 0, sizeof f->open);
    f->erasing = 0;
    f->suspended = 0;
    f->programming = 0;
    f->failed = 0;
    f->reads = f->writes = 0;
}

void ng_flash_power_loss(NgFlash *f)
{
    u32 off, x;
    if (!f->ram || !f->now) {
        return;
    }
    program_update(f);
    erase_update(f);
    /* The same run again falls the same way. */
    x = (u32)*f->now ^ f->base ^ 0x6D2B79F5u;
    if (f->erasing && sector_state(f, f->erase_sector) != NG_FLASH_LOCKED) {
        u32 end = f->erase_sector + sector_size(f, f->erase_sector);
        for (off = f->erase_sector; off < end && off < f->size; off++) {
            x = x * 1664525u + 1013904223u;
            f->ram[off] = (u8)(x >> 24);
        }
        ng_log(NG_LOG_INFO, "%s: the power went during the erase of sector %06X", f->name, (unsigned)f->erase_sector);
    }
    if (f->programming && f->prog_off + 1 < f->size && !sector_state(f, f->prog_off)) {
        u16 v;
        x = x * 1664525u + 1013904223u;
        v = (u16)(f->prog_old & (f->prog_data | (x >> 16)));
        f->ram[f->prog_off] = (u8)v;
        f->ram[f->prog_off + 1] = (u8)(v >> 8);
        ng_log(NG_LOG_INFO, "%s: the power went while word %06X was programmed", f->name, (unsigned)f->prog_off);
    }
    ng_flash_reset(f);
}

void ng_flash_set_clock(NgFlash *f, const u64 *cycles, const u32 *hz)
{
    f->now = cycles;
    f->hz = hz;
}

void ng_flash_free(NgFlash *f)
{
    if (f->bus) {
        ng_bus_changed(f->bus);
    }
    if (f->ram) {
        free(f->ram);
        f->ram = NULL;
    }
}

void ng_flash_map_mirror(NgFlash *f, const char *name, u32 base, int cost_n, int cost_s)
{
    NgRegion *r = ng_bus_map_io(f->bus, name, base, f->part->size, flash_read, flash_write, f, cost_n, cost_s);
    if (r) {
        r->io_direct = flash_direct;
        r->kind = NG_MEM_FLASH;
        r->fill = f->part->fill;
        r->ifill = f->part->ifill;
        r->uses = &f->reads;
    }
}

void ng_flash_map(NgFlash *f, NgBus *bus, const char *name, u32 base,
                  const u8 *array, u32 size, int cost_n, int cost_s)
{
    ng_flash_map_part(f, bus, &part_64mbit, name, base, array, size, cost_n, cost_s);
}

void ng_flash_map_part(NgFlash *f, NgBus *bus, const NgFlashPart *part, const char *name, u32 base,
                       const u8 *array, u32 size, int cost_n, int cost_s)
{
    NgRegion *r;
    f->part = part;
    f->bus = bus;
    f->name = name;
    f->base = base;
    f->array = array;
    if (f->ram) {
        free(f->ram);
        f->ram = NULL;
    }
    f->size = size > part->size ? part->size : size;
    ng_flash_reset(f);
    r = ng_bus_map_io(bus, name, base, part->size, flash_read, flash_write, f, cost_n, cost_s);
    if (r) {
        r->io_direct = flash_direct;
        r->kind = NG_MEM_FLASH;
        r->fill = f->part->fill;
        r->ifill = f->part->ifill;
        r->uses = &f->reads;
    }
}

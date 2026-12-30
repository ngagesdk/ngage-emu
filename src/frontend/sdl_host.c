#include "fbusnet.h"
#include "gdbnet.h"
#include "host.h"
#include "input.h"
#include "layout.h"
#include "log.h"
#include "modemnet.h"
#include "monnet.h"
#include "netgw.h"
#include "pad.h"

#include <SDL3/SDL.h>
#include <stdio.h>

#include "frame_png.h"
#include "frame_qd_png.h"

/* Host frame period: events, keys and the screen are handled this often,
 * on the window's thread, whatever the emulation does on its own. */
#define HOST_FRAME_NS (1000000000ull / 60u)
/* Most emulated time the host owes the guest. When the emulation runs
 * slower than the phone, older debt is dropped: the guest's time runs
 * slower than wall-clock time instead of the emulation racing to catch
 * up. Up to 100 ms is kept, so after a short dip in speed the emulation
 * catches up and the sound it owes reaches the device. */
#define MAX_LAG_NS (HOST_FRAME_NS * 6u)

/* ---- --profile ----
 *
 * Where the host's time went (the emulation's thread: emulating, sound,
 * waiting; the window's thread: events and screen), what
 * the emulated CPU did (the code it was in, by 256 bytes; ARM or Thumb),
 * how much of the run the idle skip counted instead of running, and what
 * took the core's full paths (fast-path misses, device registers).
 *
 * The code is sampled by a thread of its own once a millisecond while the
 * emulation runs, so the samples follow host time: code that is slow to
 * emulate shows as often as it costs. It reads the CPU's PC and CPSR as
 * the emulation writes them; a sample may be an instruction off, which
 * does not matter at 256 bytes. Nothing here is on the emulation's own
 * path: the core counts only on its slow paths and in the idle skip. */
#define PROF_SLOTS 8192u
#define PROF_TOP   16

typedef struct Profile
{
    int on;
    Uint64 start, emu, sound, window, wait; /* ns */
    u64 cycles0, idle0;
    double emu_ns;
    u64 samples, thumb, lost;
    u32 *key; /* PROF_SLOTS: 256-byte block | 2, | 1 for Thumb; 0 = free */
    u64 *n;
    const NgMachine *m;
    SDL_Thread *thread;
    SDL_AtomicInt stop, busy; /* busy: the emulation is running */
} Profile;

static Profile prof;

static int SDLCALL prof_thread(void *data);

static void prof_start(const NgMachine *m, int on)
{
    SDL_zero(prof);
    if (on) {
        /* Allocated only when asked for, so that a run without it keeps
         * the same memory layout. */
        prof.key = (u32 *)SDL_calloc(PROF_SLOTS, sizeof *prof.key);
        prof.n = (u64 *)SDL_calloc(PROF_SLOTS, sizeof *prof.n);
        prof.on = prof.key && prof.n;
    }
    prof.start = SDL_GetTicksNS();
    prof.cycles0 = m->cpu.cycles;
    prof.idle0 = m->cpu.idle_skipped;
    prof.m = m;
    if (prof.on) {
        prof.thread = SDL_CreateThread(prof_thread, "profile", NULL);
        if (!prof.thread) {
            ng_log(NG_LOG_WARN, "--profile: no sampling thread: %s", SDL_GetError());
        }
    }
}

/* One sample: where the CPU is now (the sampling thread). */
static void prof_sample(const NgMachine *m)
{
    const volatile ArmCpu *c = &m->cpu;
    int thumb = (c->cpsr & PSR_T) != 0;
    u32 key = (c->pc & ~0xFFu) | (thumb ? 1u : 0u) | 2u, h, k;
    prof.samples++;
    prof.thumb += (u64)thumb;
    h = (key >> 8) * 2654435761u >> 19; /* 13 bits */
    for (k = 0; k < 64; k++) {
        u32 s = (h + k) & (PROF_SLOTS - 1u);
        if (prof.key[s] == key || !prof.key[s]) {
            prof.key[s] = key;
            prof.n[s]++;
            return;
        }
    }
    prof.lost++;
}

static int SDLCALL prof_thread(void *data)
{
    (void)data;
    while (!SDL_GetAtomicInt(&prof.stop)) {
        if (SDL_GetAtomicInt(&prof.busy)) {
            prof_sample(prof.m);
        }
        SDL_DelayNS(1000000);
    }
    return 0;
}

/* Marks the emulation as running (1) or not (0) for the sampler. */
static void prof_busy(int on)
{
    if (prof.on) {
        SDL_SetAtomicInt(&prof.busy, on);
    }
}

/* Time since *t, added to *sum; *t moves to now. */
static void prof_time(Uint64 *sum, Uint64 *t)
{
    Uint64 now = SDL_GetTicksNS();
    *sum += now - *t;
    *t = now;
}

static void prof_print(const NgMachine *m);

#define PROF_STR2(x) #x
#define PROF_STR(x)  PROF_STR2(x)

/* The compiler, the kind of build and the engine, which decide much of the speed. */
static void prof_build(int jit)
{
    const char *opt;
#if defined(__clang__) && defined(_MSC_VER)
    const char *cc = "clang-cl " __clang_version__;
#elif defined(__clang__)
    const char *cc = "clang " __clang_version__;
#elif defined(__GNUC__)
    const char *cc = "GCC " __VERSION__;
#elif defined(_MSC_VER)
    const char *cc = "MSVC cl " PROF_STR(_MSC_FULL_VER) " (clang-cl builds run about a third faster)";
#else
    const char *cc = "unknown compiler";
#endif
#ifdef NDEBUG
    opt = "optimised";
#else
    opt = "a DEBUG build, many times slower: build the Release configuration";
#endif
    printf("  build: %s, %s\n", cc, opt);
    printf("  engine: %s\n", jit ? "machine code" : "interpreter");
}

static void prof_report(const NgMachine *m)
{
    if (prof.thread) {
        SDL_SetAtomicInt(&prof.stop, 1);
        SDL_WaitThread(prof.thread, NULL);
        prof.thread = NULL;
    }
    prof_print(m);
    SDL_free(prof.key);
    SDL_free(prof.n);
    SDL_zero(prof);
}

static void prof_print(const NgMachine *m)
{
    Uint64 wall = SDL_GetTicksNS() - prof.start;
    u64 cycles = m->cpu.cycles - prof.cycles0;
    double mc = (double)cycles / 1e6, host = (double)(prof.emu + prof.sound + prof.wait);
    int i, j, top[PROF_TOP];
    if (!prof.on || !cycles || !wall) {
        return;
    }
    prof.on = 0;
    printf("profile: %.1f s, %.0fM cycles (phone clock now %u MHz)\n", (double)wall / 1e9, mc,
           (unsigned)(m->cpu_hz / 1000000u));
    if (prof.emu_ns > 0.0) {
        printf("  speed: %.0f%% of the phone over the run\n", prof.emu_ns * 100.0 / (double)wall);
    }
    prof_build(m->cpu.jit != NULL);
    {
        /* Cycles the idle skip counted instead of running cost next to
         * nothing: the rest is what the emulation really ran. */
        double idle = (double)(m->cpu.idle_skipped - prof.idle0) / 1e6;
        printf("  idle loop: %.0f%% of the cycles counted instead of run\n", idle * 100.0 / mc);
        printf("  emulation ran the other cycles at %.1fM per second of its own time\n",
               prof.emu ? (mc - idle) * 1e9 / (double)prof.emu : 0.0);
    }
    if (host > 0.0) {
        printf("  emulation thread: emulating %.1f%%, sound %.1f%%, waiting (ahead of the phone) %.1f%%\n",
               (double)prof.emu * 100.0 / host, (double)prof.sound * 100.0 / host,
               (double)prof.wait * 100.0 / host);
    }
    if (prof.window) {
        printf("  window thread (events, screen): busy %.1f%% of the run\n",
               (double)prof.window * 100.0 / (double)wall);
    }
    printf("  full-path accesses per million cycles: fetch %.0f, read %.0f, write %.0f;"
           " all remembered pages forgotten %llu times\n",
           (double)m->cpu.miss_fetch / mc, (double)m->cpu.miss_read / mc,
           (double)m->cpu.miss_write / mc, (unsigned long long)m->bus.gen);
    printf("  device registers per million cycles (reads, writes):\n");
    for (i = 0; i < m->bus.count; i++) {
        const NgRegion *r = &m->bus.region[i];
        if (r->io_reads + r->io_writes) {
            printf("    %-10s %10.1f %10.1f\n", r->name ? r->name : "?", (double)r->io_reads / mc,
                   (double)r->io_writes / mc);
        }
    }
    if (!prof.samples) {
        return;
    }
    printf("  CPU in Thumb in %.0f%% of %llu samples (one a millisecond of emulation);"
           " code sampled most (256-byte blocks):\n",
           (double)prof.thumb * 100.0 / (double)prof.samples, (unsigned long long)prof.samples);
    for (i = 0; i < PROF_TOP; i++) {
        top[i] = -1;
        for (j = 0; j < (int)PROF_SLOTS; j++) {
            int k, taken = 0;
            for (k = 0; k < i; k++) {
                taken |= top[k] == j;
            }
            if (prof.key[j] && !taken && (top[i] < 0 || prof.n[j] > prof.n[top[i]])) {
                top[i] = j;
            }
        }
        if (top[i] < 0) {
            break;
        }
        printf("    %08X %-5s %5.1f%%\n", (unsigned)(prof.key[top[i]] & ~0xFFu),
               (prof.key[top[i]] & 1u) ? "Thumb" : "ARM",
               (double)prof.n[top[i]] * 100.0 / (double)prof.samples);
    }
    if (prof.lost) {
        printf("    (%llu samples in blocks past the table)\n", (unsigned long long)prof.lost);
    }
}

/* Loads the model's bezel and finds the magenta area the LCD goes into. */
static SDL_Texture *load_frame(SDL_Renderer *ren, const NgModel *model, SDL_FRect *screen)
{
    const int qd = model->id == NG_MODEL_RH29;
    SDL_Surface *png = SDL_LoadPNG_IO(qd ? SDL_IOFromConstMem(frame_qd_png, sizeof frame_qd_png)
                                         : SDL_IOFromConstMem(frame_png, sizeof frame_png),
                                      true);
    SDL_Surface *rgba;
    SDL_Texture *tex;
    int x, y, x0 = FRAME_W, y0 = FRAME_H, x1 = -1, y1 = -1;
    if (!png) {
        ng_log(NG_LOG_WARN, "frame: %s", SDL_GetError());
        return NULL;
    }
    rgba = SDL_ConvertSurface(png, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(png);
    if (!rgba) {
        return NULL;
    }
    for (y = 0; y < rgba->h; y++) {
        const Uint8 *row = (const Uint8 *)rgba->pixels + y * rgba->pitch;
        for (x = 0; x < rgba->w; x++) {
            const Uint8 *p = row + x * 4;
            if (p[0] == 255 && p[1] == 0 && p[2] == 255) {
                if (x < x0) {
                    x0 = x;
                }
                if (x > x1) {
                    x1 = x;
                }
                if (y < y0) {
                    y0 = y;
                }
                if (y > y1) {
                    y1 = y;
                }
            }
        }
    }
    if (x1 < 0) {
        ng_log(NG_LOG_WARN, "frame: no magenta screen area found");
        x0 = (FRAME_W - NG_LCD_W) / 2;
        y0 = (FRAME_H - NG_LCD_H) / 2;
        x1 = x0 + NG_LCD_W - 1;
        y1 = y0 + NG_LCD_H - 1;
    }
    screen->x = (float)x0;
    screen->y = (float)y0;
    screen->w = (float)(x1 - x0 + 1);
    screen->h = (float)(y1 - y0 + 1);
    tex = SDL_CreateTextureFromSurface(ren, rgba);
    SDL_DestroySurface(rgba);
    if (tex) {
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    }
    return tex;
}

/* ---- sound: played in the window, and kept in a WAV file on request ---- */

typedef struct Sound
{
    SDL_AudioStream *play;
    SDL_IOStream *wav;
    Uint32 wav_bytes;
} Sound;

/* Most sound queued for the device before it is dropped, in bytes. */
#define SOUND_MAX_QUEUED ((int)(NG_AUDIO_HZ / 4u) * 2)
/* Sound arrives after each slice of emulation (1 ms at most) or, in the
 * headless run, each million cycles. Below SOUND_LOW the device would
 * soon run dry, a crackle: the queue is padded with silence up to
 * SOUND_LEAD, which then absorbs short dips in speed (a busy moment after
 * a key press) at the cost of that much delay. In bytes: 20 ms and
 * 100 ms. */
#define SOUND_LOW  ((int)(NG_AUDIO_HZ / 50u) * 2)
#define SOUND_LEAD ((int)(NG_AUDIO_HZ / 10u) * 2)

static void put_le(Uint8 *p, Uint32 v, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        p[i] = (Uint8)(v >> (8 * i));
    }
}

/* The 44-byte header of a 16-bit mono PCM WAV file of data bytes. */
/* A WAV file's sizes are 32 bits: about a day of sound, then no more. */
#define WAV_MAX 0xFFFF0000u

static void wav_header(Uint8 *h, Uint32 data)
{
    SDL_memcpy(h, "RIFF\0\0\0\0WAVEfmt ", 16);
    put_le(h + 4, 36u + data, 4);
    put_le(h + 16, 16, 4);
    put_le(h + 20, 1, 2); /* PCM */
    put_le(h + 22, 1, 2); /* mono */
    put_le(h + 24, NG_AUDIO_HZ, 4);
    put_le(h + 28, NG_AUDIO_HZ * 2u, 4);
    put_le(h + 32, 2, 2);
    put_le(h + 34, 16, 2);
    SDL_memcpy(h + 36, "data", 4);
    put_le(h + 40, data, 4);
}

static void sound_open(Sound *snd, const NgHostOptions *opt, int play)
{
    SDL_zerop(snd);
    if (opt->wav) {
        Uint8 h[44];
        snd->wav = SDL_IOFromFile(opt->wav, "wb");
        wav_header(h, 0);
        if (!snd->wav || SDL_WriteIO(snd->wav, h, sizeof h) != sizeof h) {
            ng_log(NG_LOG_WARN, "%s: %s", opt->wav, SDL_GetError());
        }
    }
    if (play) {
        SDL_AudioSpec spec;
        spec.format = SDL_AUDIO_S16;
        spec.channels = 1;
        spec.freq = (int)NG_AUDIO_HZ;
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO) ||
            !(snd->play = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL))) {
            ng_log(NG_LOG_WARN, "no sound: %s", SDL_GetError());
        } else {
            SDL_ResumeAudioStreamDevice(snd->play);
        }
    }
}

/* Moves the sound made so far to the device and the file. */
static void sound_pump(Sound *snd, NgMachine *m)
{
    s16 buf[1024];
    int n;
    while ((n = ng_machine_audio(m, buf, (int)SDL_arraysize(buf))) > 0) {
        if (snd->play) {
            int queued = SDL_GetAudioStreamQueued(snd->play);
            if (queued > SOUND_MAX_QUEUED) {
                SDL_ClearAudioStream(snd->play); /* the device fell behind */
            } else if (queued >= 0 && queued < SOUND_LOW) {
                static const s16 silence[SOUND_LEAD / 2] = { 0 };
                SDL_PutAudioStreamData(snd->play, silence, (SOUND_LEAD - queued) & ~1);
            }
            SDL_PutAudioStreamData(snd->play, buf, n * (int)sizeof buf[0]);
        }
        if (snd->wav && snd->wav_bytes < WAV_MAX) {
            Uint8 le[2 * SDL_arraysize(buf)];
            int i;
            for (i = 0; i < n; i++) {
                put_le(le + 2 * i, (Uint16)buf[i], 2);
            }
            snd->wav_bytes += (Uint32)SDL_WriteIO(snd->wav, le, (size_t)n * 2u);
        }
    }
}

static void sound_close(Sound *snd, NgMachine *m)
{
    sound_pump(snd, m);
    if (snd->play) {
        SDL_DestroyAudioStream(snd->play);
    }
    if (snd->wav) {
        Uint8 h[44];
        wav_header(h, snd->wav_bytes);
        if (SDL_SeekIO(snd->wav, 0, SDL_IO_SEEK_SET) != 0 || SDL_WriteIO(snd->wav, h, sizeof h) != sizeof h) {
            ng_log(NG_LOG_WARN, "WAV file: %s", SDL_GetError());
        }
        SDL_CloseIO(snd->wav);
    }
}

static const char *stop_name(ArmStop s)
{
    switch (s) {
    case ARM_STOP_BUS_FAULT:
        return "unmapped physical access";
    case ARM_STOP_UNSUPPORTED:
        return "guest used a feature that is not modelled yet";
    case ARM_STOP_BREAK:
        return "breakpoint";
    case ARM_STOP_POWER_OFF:
        return "the phone switched off";
    default:
        return "stopped";
    }
}

static int report_stop(NgMachine *m, ArmStop s)
{
    if (s == ARM_STOP_POWER_OFF) {
        /* The UEM cut the supplies: the display goes dark. Not a fault. */
        SDL_memset(m->framebuffer, 0, sizeof m->framebuffer);
        ng_log(NG_LOG_INFO, "the phone switched off at cycle %llu", (unsigned long long)m->cpu.cycles);
        return 0;
    }
    ng_log(NG_LOG_ERROR, "emulation stopped: %s", stop_name(s));
    arm_dump(&m->cpu);
    return 2;
}

/* The keys --press holds at cycle now, and the cycle that changes next
 * (or ~0). Presses last NG_HOST_PRESS_US at the CPU's top speed. */
static u32 pressed_keys(const NgHostOptions *opt, u64 now, u64 *next)
{
    const u64 hold = (u64)NG_CPU_MAX_HZ / 1000000u * NG_HOST_PRESS_US;
    u32 keys = 0;
    int k;
    *next = ~(u64)0;
    for (k = 0; k < opt->presses; k++) {
        u64 on = opt->press_at[k], off = on + hold;
        if (now >= on && now < off) {
            keys |= NG_KEY_BIT(opt->press_key[k]);
        }
        if (on > now && on < *next) {
            *next = on;
        }
        if (off > now && off < *next) {
            *next = off;
        }
    }
    return keys;
}

static int run_headless(NgMachine *m, const NgHostOptions *opt)
{
    u64 left = opt->max_cycles ? opt->max_cycles : (u64)NG_CPU_MAX_HZ * 10u;
    Sound snd;
    Uint64 t;
    GdbNet *gdb = NULL;
    NgFbusNet *fbus = NULL;
    NgMonNet *mon = NULL;
    if (opt->gdb_port && !(gdb = gdbnet_open(&m->cpu, opt->gdb_port, opt->gdb_wait))) {
        return 1;
    }
    if (opt->fbus_port && !(fbus = ng_fbusnet_open(&m->asic, opt->fbus_port))) {
        gdbnet_close(gdb);
        return 1;
    }
    if (opt->mon_port && !(mon = ng_monnet_open(m, opt->mon_port))) {
        ng_fbusnet_close(fbus);
        gdbnet_close(gdb);
        return 1;
    }
    sound_open(&snd, opt, 0);
    prof_start(m, opt->profile);
    t = prof.start;
    while (left) {
        u64 slice = left < 1000000u ? left : 1000000u;
        u64 before = m->cpu.cycles, next;
        u32 keys;
        int held = 0; /* a debugger or the monitor has the phone stopped */
        if (gdb) {
            gdbnet_poll(gdb);
            held = !gdbnet_runnable(gdb);
        }
        if (mon) {
            ng_monnet_poll(mon, held, 0);
            if (ng_monnet_quit(mon)) {
                break;
            }
            held |= !ng_monnet_runnable(mon);
        }
        if (opt->modem) {
            ng_modemnet_poll(opt->modem, &m->asic.cell, 1, SDL_GetTicks());
        }
        if (held) {
            SDL_Delay(1);
            continue;
        }
        keys = pressed_keys(opt, before, &next);
        if (keys != m->keys) {
            ng_log(NG_LOG_INFO, "keys %08X at cycle %llu", (unsigned)keys,
                   (unsigned long long)before);
            ng_machine_set_keys(m, keys);
        }
        if (next - before < slice) {
            slice = next - before;
        }
        ArmStop s;
        u64 done;
        prof_busy(1);
        s = ng_machine_run(m, slice);
        prof_busy(0);
        done = m->cpu.cycles - before;
        if (opt->net) {
            ng_netgw_poll(opt->net, m->cpu.cycles, m->cpu_hz);
        }
        if (fbus) {
            ng_fbusnet_poll(fbus);
        }
        if (prof.on) {
            prof_time(&prof.emu, &t);
        }
        sound_pump(&snd, m);
        if (prof.on) {
            prof_time(&prof.sound, &t);
        }
        if (s != ARM_STOP_BUDGET && gdb && gdbnet_stopped(gdb, s)) {
            ng_log(NG_LOG_INFO, "gdb: stopped at %08X (%s)", m->cpu.next_pc, stop_name(s));
        } else if (s != ARM_STOP_BUDGET) {
            sound_close(&snd, m);
            prof_report(m);
            ng_monnet_close(mon);
            ng_fbusnet_close(fbus);
            gdbnet_close(gdb);
            return report_stop(m, s);
        }
        left = done >= left ? 0 : left - done;
    }
    sound_close(&snd, m);
    prof_report(m);
    ng_monnet_close(mon);
    ng_fbusnet_close(fbus);
    gdbnet_close(gdb);
    ng_log(NG_LOG_INFO, "ran %llu cycles", (unsigned long long)m->cpu.cycles);
    arm_dump(&m->cpu);
    return 0;
}

/* What the window's thread and the emulation's thread share. */
typedef struct Shared
{
    NgMachine *m;
    const NgHostOptions *opt;
    Sound *snd;
    struct GdbNet *gdb; /* or NULL */
    NgFbusNet *fbus;    /* or NULL */
    NgMonNet *mon;      /* or NULL */
    SDL_AtomicInt quit;
    SDL_AtomicInt end; /* the monitor asked for the run to end */
    SDL_AtomicU32 keys;
    SDL_Mutex *lock; /* the rest */
    u16 fb[NG_LCD_W * NG_LCD_H];
    int fb_new;
    double emu_ns;
    int halted, code;
} Shared;

/* The emulation's thread: emulated time follows wall-clock time at the
 * CPU clock the guest has programmed; the guest never runs faster than
 * the hardware. It runs in slices of 1 ms, once that much is owed: a
 * clock change takes effect promptly, and the idle skip, which needs two
 * passes of the idle loop in one slice, has room to work (tiny slices
 * would run every pass). Keys are applied between slices. The screen goes
 * to the window's thread once a host frame. Only this thread touches the
 * machine while it runs. */
#define SLICE_NS 1000000u
static int SDLCALL emu_thread(void *data)
{
    Shared *sh = (Shared *)data;
    NgMachine *m = sh->m;
    Uint64 start_ns = SDL_GetTicksNS(), next_fb = start_ns, t = start_ns;
    double emu_ns = 0.0;               /* emulated time so far, against start_ns */
    int halted = 0, code = 0, off = 0; /* off: halted because it switched off */
    while (!SDL_GetAtomicInt(&sh->quit)) {
        Uint64 now = SDL_GetTicksNS();
        u32 keys = SDL_GetAtomicU32(&sh->keys);
        /* A debugger that has the phone stopped stops its time too. */
        int paused = 0;
        if (sh->gdb) {
            gdbnet_poll(sh->gdb);
            paused = !gdbnet_runnable(sh->gdb);
        }
        if (sh->mon) {
            ng_monnet_poll(sh->mon, paused, halted);
            paused |= !ng_monnet_runnable(sh->mon);
            if (off && !m->asic.power_off) { /* "power cycle" */
                off = halted = code = 0;
            }
            if (ng_monnet_quit(sh->mon)) {
                SDL_SetAtomicInt(&sh->end, 1);
            }
        }
        if (sh->opt->modem) {
            ng_modemnet_poll(sh->opt->modem, &m->asic.cell, !halted, SDL_GetTicks());
        }
        if (keys != m->keys) {
            ng_machine_set_keys(m, keys);
        }
        double owed = (double)(now - start_ns) - emu_ns;
        if (!halted && !paused && owed >= (double)SLICE_NS) {
            double hz = (double)m->cpu_hz;
            u64 want = (u64)(hz * SLICE_NS / 1e9), before = m->cpu.cycles;
            ArmStop s;
            prof_busy(1);
            s = ng_machine_run(m, want);
            prof_busy(0);
            if (sh->opt->net) {
                ng_netgw_poll(sh->opt->net, m->cpu.cycles, m->cpu_hz);
            }
            if (sh->fbus) {
                ng_fbusnet_poll(sh->fbus);
            }
            emu_ns += (double)(m->cpu.cycles - before) * 1e9 / hz;
            if (prof.on) {
                prof_time(&prof.emu, &t);
            }
            /* On a stop the machine freezes; the window stays open. */
            if (s != ARM_STOP_BUDGET && sh->gdb && gdbnet_stopped(sh->gdb, s)) {
                ng_log(NG_LOG_INFO, "gdb: stopped at %08X (%s)", m->cpu.next_pc, stop_name(s));
            } else if (s != ARM_STOP_BUDGET) {
                code = report_stop(m, s);
                halted = 1;
                off = s == ARM_STOP_POWER_OFF;
            }
            if (sh->opt->max_cycles && m->cpu.cycles >= sh->opt->max_cycles) {
                halted = 1;
            }
            now = SDL_GetTicksNS();
            if ((double)(now - start_ns) - emu_ns > (double)MAX_LAG_NS) {
                start_ns = now - (Uint64)emu_ns - MAX_LAG_NS;
            }
        } else {
            /* Less than a slice owed, or stopped. */
            if (halted || paused) {
                emu_ns = (double)(now - start_ns);
            }
            SDL_DelayNS(halted || paused ? SLICE_NS : SLICE_NS - (Uint64)(owed > 0.0 ? owed : 0.0));
            if (prof.on) {
                prof_time(&prof.wait, &t);
            }
        }
        sound_pump(sh->snd, m);
        if (prof.on) {
            prof_time(&prof.sound, &t);
        }
        now = SDL_GetTicksNS();
        if (now >= next_fb) {
            SDL_LockMutex(sh->lock);
            SDL_memcpy(sh->fb, m->framebuffer, sizeof sh->fb);
            sh->fb_new = 1;
            sh->emu_ns = emu_ns;
            sh->halted = halted;
            sh->code = code;
            SDL_UnlockMutex(sh->lock);
            next_fb = now + HOST_FRAME_NS;
        }
    }
    SDL_LockMutex(sh->lock);
    sh->emu_ns = emu_ns;
    sh->halted = halted;
    sh->code = code;
    SDL_UnlockMutex(sh->lock);
    return 0;
}

int ng_host_run(NgMachine *m, const NgHostOptions *opt)
{
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex, *frame;
    SDL_FRect screen = { (FRAME_W - NG_LCD_W) / 2.0f, (FRAME_H - NG_LCD_H) / 2.0f,
                         NG_LCD_W, NG_LCD_H };
    SDL_Thread *emu;
    Shared *sh;
    Uint64 next_frame_ns, title_ns, start_ns, t;
    double title_emu_ns = 0.0;
    int scale = opt->scale > 0 ? opt->scale : 1;
    /* LCD-only mode (small SBC displays): no bezel, the picture is the 176x208 screen. */
    const int lcd = opt->lcd_only || opt->lcd_fit;
    const int view_w = lcd ? NG_LCD_W : FRAME_W, view_h = lcd ? NG_LCD_H : FRAME_H;
    const SDL_RendererLogicalPresentation fit_mode =
        opt->lcd_fit ? SDL_LOGICAL_PRESENTATION_LETTERBOX : SDL_LOGICAL_PRESENTATION_INTEGER_SCALE;
    int code = 0, running = 1, fullscreen = 0, render_error = 0;
    NgInput input;
    Sound snd;

    if (opt->headless) {
        return run_headless(m, opt);
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD)) {
        ng_log(NG_LOG_ERROR, "SDL_Init: %s", SDL_GetError());
        return 1;
    }
    if (!SDL_CreateWindowAndRenderer("ngage-emu", view_w * scale, view_h * scale,
                                     SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_RESIZABLE | (opt->fullscreen ? SDL_WINDOW_FULLSCREEN : 0), &win, &ren)) {
        ng_log(NG_LOG_ERROR, "SDL window: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    /* No vsync: the window's thread paces itself below. */
    SDL_SetRenderVSync(ren, 0);
    if (lcd) {
        SDL_HideCursor();
    }
    /* In a window, fit the whole frame at an integer scale. */
    if (!SDL_SetRenderLogicalPresentation(ren, view_w, view_h, fit_mode)) {
        ng_log(NG_LOG_ERROR, "render presentation: %s", SDL_GetError());
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    SDL_SetDefaultTextureScaleMode(ren, SDL_SCALEMODE_NEAREST);
    tex = SDL_CreateTexture(ren, m->model->lcd_bits == 16 ? SDL_PIXELFORMAT_RGB565 : SDL_PIXELFORMAT_XRGB4444, SDL_TEXTUREACCESS_STREAMING, NG_LCD_W, NG_LCD_H);
    if (!tex) {
        ng_log(NG_LOG_ERROR, "phone screen: %s", SDL_GetError());
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    frame = lcd ? NULL : load_frame(ren, m->model, &screen);
    if (lcd) {
        screen.x = 0.0f;
        screen.y = 0.0f;
        screen.w = NG_LCD_W;
        screen.h = NG_LCD_H;
    }
    /* Gamepads already plugged in arrive as GAMEPAD_ADDED events too. */
    ng_input_init(&input);
    ng_log(NG_LOG_INFO, "controls: run \"ngage-emu keys\" for the layout");
    sound_open(&snd, opt, 1);

    /* The emulation runs on a thread of its own, so the window's work
     * (events, the screen) never takes time from it. */
    sh = (Shared *)SDL_calloc(1, sizeof *sh);
    if (sh) {
        sh->lock = SDL_CreateMutex();
    }
    if (!sh || !sh->lock) {
        ng_log(NG_LOG_ERROR, "out of memory");
        SDL_free(sh);
        sound_close(&snd, m);
        SDL_Quit();
        return 1;
    }
    sh->m = m;
    sh->opt = opt;
    sh->snd = &snd;
    if (opt->gdb_port && !(sh->gdb = gdbnet_open(&m->cpu, opt->gdb_port, opt->gdb_wait))) {
        ng_log(NG_LOG_ERROR, "cannot start the GDB server");
        SDL_DestroyMutex(sh->lock);
        SDL_free(sh);
        sound_close(&snd, m);
        SDL_Quit();
        return 1;
    }
    if (opt->fbus_port) {
        sh->fbus = ng_fbusnet_open(&m->asic, opt->fbus_port); /* the reason is logged; the phone runs without */
    }
    if (opt->mon_port) {
        sh->mon = ng_monnet_open(m, opt->mon_port); /* likewise */
    }
    SDL_SetAtomicU32(&sh->keys, m->keys);
    prof_start(m, opt->profile);
    start_ns = prof.start;
    emu = SDL_CreateThread(emu_thread, "emulation", sh);
    if (!emu) {
        ng_log(NG_LOG_ERROR, "emulation thread: %s", SDL_GetError());
        running = 0;
    }

    next_frame_ns = start_ns;
    title_ns = start_ns;
    while (running && !SDL_GetAtomicInt(&sh->end)) {
        SDL_Event ev;
        Uint64 now;
        double emu_ns;
        int halted;
        t = SDL_GetTicksNS();
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            }
            if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.scancode == SDL_SCANCODE_F11 && !ev.key.repeat) {
                if (!SDL_SetWindowFullscreen(win, !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN))) {
                    ng_log(NG_LOG_WARN, "fullscreen: %s", SDL_GetError());
                }
            }
            ng_input_event(&input, &ev);
        }
        if (fullscreen != !!(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN)) {
            fullscreen = !fullscreen;
            if (!SDL_SetRenderLogicalPresentation(ren, view_w, view_h,
                                                  fullscreen && !lcd ? SDL_LOGICAL_PRESENTATION_DISABLED : fit_mode)) {
                ng_log(NG_LOG_ERROR, "render presentation: %s", SDL_GetError());
                render_error = 1;
                break;
            }
        }
        /* Keys are sampled once per host frame (~16 ms), far finer than
         * the phone's own keypad scan. */
        SDL_SetAtomicU32(&sh->keys, ng_input_keys(&input) | ng_pad_keys(opt->pad));
        SDL_LockMutex(sh->lock);
        if (sh->fb_new) {
            SDL_UpdateTexture(tex, NULL, sh->fb, NG_LCD_W * 2);
            sh->fb_new = 0;
        }
        emu_ns = sh->emu_ns;
        halted = sh->halted;
        SDL_UnlockMutex(sh->lock);
        now = SDL_GetTicksNS();
        if (now - title_ns >= 1000000000ull) {
            /* Speed against the phone, once a second. */
            char title[64];
            SDL_snprintf(title, sizeof title, halted ? "ngage-emu - stopped" : "ngage-emu - %d%%",
                         (int)((emu_ns - title_emu_ns) * 100.0 / (double)(now - title_ns) + 0.5));
            SDL_SetWindowTitle(win, title);
            title_ns = now;
            title_emu_ns = emu_ns;
        }
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        if (fullscreen && !lcd) {
            int width, height;
            SDL_FRect frame_dst, screen_dst;
            if (!SDL_GetCurrentRenderOutputSize(ren, &width, &height)) {
                ng_log(NG_LOG_ERROR, "render output size: %s", SDL_GetError());
                render_error = 1;
                break;
            }
            if (width > 0 && height > 0) {
                ng_fullscreen_layout(width, height, &screen, &frame_dst, &screen_dst);
                if (frame) {
                    SDL_RenderTexture(ren, frame, NULL, &frame_dst);
                }
                SDL_RenderTexture(ren, tex, NULL, &screen_dst);
            }
        } else {
            if (frame) {
                SDL_RenderTexture(ren, frame, NULL, NULL);
            }
            SDL_RenderTexture(ren, tex, NULL, &screen);
        }
        SDL_RenderPresent(ren);
        now = SDL_GetTicksNS();
        if (prof.on) {
            prof.window += now - t;
        }
        /* Wait for the next host frame. */
        next_frame_ns += HOST_FRAME_NS;
        if (next_frame_ns > now) {
            SDL_DelayNS(next_frame_ns - now);
        } else {
            next_frame_ns = now;
        }
    }
    if (emu) {
        SDL_SetAtomicInt(&sh->quit, 1);
        SDL_WaitThread(emu, NULL);
    }
    code = render_error ? 1 : sh->code;
    ng_monnet_close(sh->mon);
    ng_fbusnet_close(sh->fbus);
    gdbnet_close(sh->gdb);
    sound_close(&snd, m);
    prof.emu_ns = sh->emu_ns;
    prof_report(m);
    SDL_DestroyMutex(sh->lock);
    SDL_free(sh);
    ng_input_quit(&input);
    SDL_DestroyTexture(tex);
    if (frame) {
        SDL_DestroyTexture(frame);
    }
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return code;
}

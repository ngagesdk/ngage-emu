#include "host.h"
#include "input.h"
#include "log.h"

#include <SDL3/SDL.h>

#include "frame_png.h"

#define FRAME_W 640
#define FRAME_H 480

/* Host frame period: events, keys and the screen are handled this often,
 * however slow the emulation. */
#define HOST_FRAME_NS (1000000000ull / 60u)
/* Most emulated time the host owes the guest. When the emulation runs
 * slower than the phone, older debt is dropped: the guest's time runs
 * slower than wall-clock time instead of the window stalling to catch up. */
#define MAX_LAG_NS (HOST_FRAME_NS * 2u)

/* Loads the device bezel and finds the magenta area the LCD goes into. */
static SDL_Texture *load_frame(SDL_Renderer *ren, SDL_FRect *screen)
{
    SDL_Surface *png = SDL_LoadPNG_IO(SDL_IOFromConstMem(frame_png, sizeof frame_png), true);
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

static const char *stop_name(ArmStop s)
{
    switch (s) {
    case ARM_STOP_BUS_FAULT:
        return "unmapped physical access";
    case ARM_STOP_UNSUPPORTED:
        return "guest used a feature that is not modelled yet";
    case ARM_STOP_BREAK:
        return "breakpoint";
    case ARM_STOP_RESET:
        return "the phone's software reset the phone (resets are not modelled yet)";
    default:
        return "stopped";
    }
}

static int report_stop(NgMachine *m, ArmStop s)
{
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
    while (left) {
        u64 slice = left < 1000000u ? left : 1000000u;
        u64 before = m->cpu.cycles, next;
        u32 keys = pressed_keys(opt, before, &next);
        if (keys != m->keys) {
            ng_log(NG_LOG_INFO, "keys %08X at cycle %llu", (unsigned)keys,
                   (unsigned long long)before);
            ng_machine_set_keys(m, keys);
        }
        if (next - before < slice) {
            slice = next - before;
        }
        ArmStop s = ng_machine_run(m, slice);
        u64 done = m->cpu.cycles - before;
        if (s != ARM_STOP_BUDGET) {
            return report_stop(m, s);
        }
        left = done >= left ? 0 : left - done;
    }
    ng_log(NG_LOG_INFO, "ran %llu cycles", (unsigned long long)m->cpu.cycles);
    arm_dump(&m->cpu);
    return 0;
}

int ng_host_run(NgMachine *m, const NgHostOptions *opt)
{
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex, *frame;
    SDL_FRect screen;
    Uint64 start_ns, next_frame_ns, title_ns;
    double emu_ns = 0.0; /* emulated time so far, against start_ns */
    double title_emu_ns = 0.0;
    int scale = opt->scale > 0 ? opt->scale : 1;
    int code = 0, running = 1, halted = 0;
    NgInput input;

    if (opt->headless) {
        return run_headless(m, opt);
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD)) {
        ng_log(NG_LOG_ERROR, "SDL_Init: %s", SDL_GetError());
        return 1;
    }
    if (!SDL_CreateWindowAndRenderer("ngage-emu", FRAME_W * scale, FRAME_H * scale,
                                     SDL_WINDOW_RESIZABLE | (opt->fullscreen ? SDL_WINDOW_FULLSCREEN : 0), &win, &ren)) {
        ng_log(NG_LOG_ERROR, "SDL window: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    /* No vsync: Present must not block the emulation, which paces itself
     * below. */
    SDL_SetRenderVSync(ren, 0);
    /* Whatever the window or screen size: the largest whole-number scale of
     * the 640x480 frame, centred, black around it, nearest-neighbour. */
    SDL_SetRenderLogicalPresentation(ren, FRAME_W, FRAME_H, SDL_LOGICAL_PRESENTATION_INTEGER_SCALE);
    SDL_SetDefaultTextureScaleMode(ren, SDL_SCALEMODE_NEAREST);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB4444, SDL_TEXTUREACCESS_STREAMING, NG_LCD_W, NG_LCD_H);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    frame = load_frame(ren, &screen);
    /* Gamepads already plugged in arrive as GAMEPAD_ADDED events too. */
    ng_input_init(&input);
    ng_log(NG_LOG_INFO, "controls: run \"ngage-emu keys\" for the layout");

    start_ns = SDL_GetTicksNS();
    next_frame_ns = start_ns;
    title_ns = start_ns;
    while (running) {
        SDL_Event ev;
        Uint64 now, elapsed, deadline;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            }
            if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.scancode == SDL_SCANCODE_F11 && !ev.key.repeat) {
                SDL_SetWindowFullscreen(win, !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN));
            }
            ng_input_event(&input, &ev);
        }
        {
            /* Keys are sampled once per host frame (~16 ms), far finer
             * than the phone's own keypad scan. */
            u32 keys = ng_input_keys(&input);
            if (keys != m->keys) {
                ng_machine_set_keys(m, keys);
            }
        }
        /* Emulated time follows wall-clock time at the CPU clock the guest
         * has programmed; the guest never runs faster than the hardware.
         * Run in slices of at most 1 ms so a clock change takes effect
         * promptly, and for one host frame of wall-clock time at most, so
         * the window keeps answering however slow the emulation is. */
        now = SDL_GetTicksNS();
        elapsed = now - start_ns;
        deadline = now + HOST_FRAME_NS;
        while (!halted && emu_ns < (double)elapsed && SDL_GetTicksNS() < deadline) {
            double hz = (double)m->cpu_hz;
            u64 want = (u64)(((double)elapsed - emu_ns) * hz / 1e9) + 1, before = m->cpu.cycles;
            ArmStop s;
            if (want > (u64)(hz / 1000.0)) {
                want = (u64)(hz / 1000.0);
            }
            s = ng_machine_run(m, want);
            emu_ns += (double)(m->cpu.cycles - before) * 1e9 / hz;
            /* On a stop the machine freezes; the window stays open. */
            if (s != ARM_STOP_BUDGET) {
                code = report_stop(m, s);
                halted = 1;
            }
            if (opt->max_cycles && m->cpu.cycles >= opt->max_cycles) {
                halted = 1;
            }
        }
        if (opt->max_cycles && m->cpu.cycles >= opt->max_cycles) {
            halted = 1;
        }
        now = SDL_GetTicksNS();
        if (halted) {
            emu_ns = (double)(now - start_ns);
        } else if ((double)(now - start_ns) - emu_ns > (double)MAX_LAG_NS) {
            start_ns = now - (Uint64)emu_ns - MAX_LAG_NS;
        }
        if (now - title_ns >= 1000000000ull) {
            /* Speed against the phone, once a second. */
            char title[64];
            SDL_snprintf(title, sizeof title, halted ? "ngage-emu - stopped" : "ngage-emu - %d%%",
                         (int)((emu_ns - title_emu_ns) * 100.0 / (double)(now - title_ns) + 0.5));
            SDL_SetWindowTitle(win, title);
            title_ns = now;
            title_emu_ns = emu_ns;
        }
        SDL_UpdateTexture(tex, NULL, m->framebuffer, NG_LCD_W * 2);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        if (frame) {
            SDL_RenderTexture(ren, frame, NULL, NULL);
        }
        SDL_RenderTexture(ren, tex, NULL, &screen);
        SDL_RenderPresent(ren);
        /* Caught up (or stopped): wait for the next host frame. */
        next_frame_ns += HOST_FRAME_NS;
        now = SDL_GetTicksNS();
        if (next_frame_ns > now) {
            SDL_DelayNS(next_frame_ns - now);
        } else {
            next_frame_ns = now;
        }
    }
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

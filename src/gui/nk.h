/* Nuklear with its SDL3 renderer backend, set up as this program uses it.
 * nk.c holds the code of both. */
#ifndef GUI_NK_H
#define GUI_NK_H

#include <SDL3/SDL.h>

#include <limits.h>

#define NK_INCLUDE_STANDARD_VARARGS
#define NK_INCLUDE_FONT_BAKING
#define NK_INCLUDE_DEFAULT_FONT
#define NK_INCLUDE_COMMAND_USERDATA
#define NK_INCLUDE_VERTEX_BUFFER_OUTPUT

/* SDL's types and functions instead of the C library's. */
#define NK_INT8                  Sint8
#define NK_UINT8                 Uint8
#define NK_INT16                 Sint16
#define NK_UINT16                Uint16
#define NK_INT32                 Sint32
#define NK_UINT32                Uint32
#define NK_SIZE_TYPE             uintptr_t
#define NK_POINTER_TYPE          uintptr_t
#define NK_BOOL                  bool
#define NK_ASSERT(condition)     SDL_assert(condition)
#define NK_STATIC_ASSERT(exp)    SDL_COMPILE_TIME_ASSERT(, exp)
#define NK_MEMSET(dst, c, len)   SDL_memset(dst, c, len)
#define NK_MEMCPY(dst, src, len) SDL_memcpy(dst, src, len)
#define NK_VSNPRINTF(s, n, f, a) SDL_vsnprintf(s, n, f, a)
#define NK_STRTOD(str, endptr)   SDL_strtod(str, endptr)
#define NK_DTOA(str, d)          gui_dtoa(str, d)
#define NK_INV_SQRT(f)           (1.0f / SDL_sqrtf(f))
#define NK_SIN(f)                SDL_sinf(f)
#define NK_COS(f)                SDL_cosf(f)

char *gui_dtoa(char *str, double d);

#include <nuklear.h>
#include <nuklear_sdl3_renderer.h>

#endif

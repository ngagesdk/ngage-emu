/* The code of Nuklear and of its SDL3 renderer backend (nk.h); built
 * without warnings, since none of it is ours. */
#include <SDL3/SDL.h>

#define STBTT_ifloor(x)  ((int)SDL_floor(x))
#define STBTT_iceil(x)   ((int)SDL_ceil(x))
#define STBTT_sqrt(x)    SDL_sqrt(x)
#define STBTT_pow(x, y)  SDL_pow(x, y)
#define STBTT_fmod(x, y) SDL_fmod(x, y)
#define STBTT_cos(x)     SDL_cosf(x)
#define STBTT_acos(x)    SDL_acos(x)
#define STBTT_fabs(x)    SDL_fabs(x)
#define STBTT_assert(x)  SDL_assert(x)
#define STBTT_strlen(x)  SDL_strlen(x)
#define STBTT_memcpy     SDL_memcpy
#define STBTT_memset     SDL_memset
#define stbtt_uint8      Uint8
#define stbtt_int8       Sint8
#define stbtt_uint16     Uint16
#define stbtt_int16      Sint16
#define stbtt_uint32     Uint32
#define stbtt_int32      Sint32
#define STBRP_SORT       SDL_qsort
#define STBRP_ASSERT     SDL_assert

#define NK_IMPLEMENTATION
#define NK_SDL3_RENDERER_IMPLEMENTATION
#include "nk.h"

/* str has NK_MAX_NUMBER_BUFFER bytes. */
char *gui_dtoa(char *str, double d)
{
    SDL_snprintf(str, NK_MAX_NUMBER_BUFFER, "%.17g", d);
    return str;
}

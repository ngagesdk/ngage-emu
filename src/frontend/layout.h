/* Fullscreen layout: fit the LCD opening, allowing the frame to be clipped. */
#ifndef NG_LAYOUT_H
#define NG_LAYOUT_H

#include <SDL3/SDL.h>

#define FRAME_W 640
#define FRAME_H 480

static void ng_fullscreen_layout(int width, int height, const SDL_FRect *opening,
                                 SDL_FRect *frame, SDL_FRect *screen)
{
    float scale_x = (float)width / opening->w;
    float scale_y = (float)height / opening->h;
    float scale = scale_x < scale_y ? scale_x : scale_y;
    if (scale >= 1.0f) {
        scale = (float)(int)scale;
    }
    screen->w = opening->w * scale;
    screen->h = opening->h * scale;
    screen->x = ((float)width - screen->w) / 2.0f;
    screen->y = ((float)height - screen->h) / 2.0f;
    frame->x = screen->x - opening->x * scale;
    frame->y = screen->y - opening->y * scale;
    frame->w = FRAME_W * scale;
    frame->h = FRAME_H * scale;
}

#endif

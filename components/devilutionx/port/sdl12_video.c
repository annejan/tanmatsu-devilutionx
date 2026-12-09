// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// SDL 1.2 video for DevilutionX, after tanmatsu-duke3d's port/sdl12_video.c
// (relicensed from GPL-3.0-or-later to MIT by its author for this port).
//
// The game sets an 8-bit mode and, built with SDL1_FORCE_DIRECT_RENDER,
// draws straight into the screen surface. SDL_Flip() ends a frame. Here that
// turns the palette indices into an RGB565 picture for display.c and hands
// the picture to the PPA task, which scales and rotates it onto the panel
// while the game draws the next frame. There are two pictures: the PPA reads
// one while the next frame is converted into the other.
//
// The game also makes surfaces of its own (the menus' art, the cursor, the
// videos). Those are plain 8-bit surfaces in PSRAM, and a blit copies the
// palette indices: every 8-bit surface of the game uses the game's palette.
//
// A palette change shows without a new frame, as on a VGA card.

#include <SDL.h>

#include <stdlib.h>
#include <string.h>

#include "crashlog.h"
#include "display.h"
#include "driver/ppa.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "sdl12_tanmatsu.h"

static char const TAG[] = "sdl-video";

// The panel is 800x480. Smaller modes are centred, or scaled up by the PPA.
#define MAX_W 800
#define MAX_H 480

// Kept with the screen surface: the palette as RGB565 for the CPU, and as
// ARGB8888 for the PPA.
struct private_hwdata {
    Uint16 lut[256];
    Uint32 clut[256];
};

static ppa_client_handle_t blend_client;  // NULL: the CPU converts

static SDL_Surface* screen;
static Uint16*      pictures[2];  // RGB565, alternating
static unsigned     frame_number;  // counts the frames the game has shown
static int          back;          // index of the picture to convert into
static bool         display_ready;
static bool         presented;  // the game has shown a frame in this mode

// A palette change that is not on the panel yet, and since when. One change
// is held back: the game often changes the palette and then draws a frame.
// A second change without a frame in between is a fade, and shows at once.
static bool    palette_pending;
static int64_t palette_pending_since;

static bool    show_fps;
static int     fps_now;  // frames in the last second
static int     fps_count;
static int64_t fps_second_start;

#ifndef DVX_RELEASE
static int64_t stat_convert_us;  // 8-bit to RGB565
static int64_t stat_present_us;  // in display_present_async()
static int64_t stat_start;
static int     stat_frames;
#endif

static IRAM_ATTR void convert(Uint16* out, const Uint8* in, const Uint16* lut, int n)
{
    // Four pixels at a time: one 32-bit read and two 32-bit writes instead
    // of four of each. The pictures are in PSRAM, so the number of accesses
    // is what costs.
    int i = 0;
    if ((((uintptr_t)in | (uintptr_t)out) & 3) == 0) {
        for (; i + 4 <= n; i += 4) {
            const uint32_t p = *(const uint32_t*)(in + i);
            uint32_t*      q = (uint32_t*)(out + i);
            q[0]             = lut[p & 0xFF] | ((uint32_t)lut[(p >> 8) & 0xFF] << 16);
            q[1]             = lut[(p >> 16) & 0xFF] | ((uint32_t)lut[p >> 24] << 16);
        }
    }
    for (; i < n; i++) {
        out[i] = lut[in[i]];
    }
}

// A 3x5 digit font for the frame rate, one bit for each pixel, top row first.
static const Uint16 digit_font[10] = {
    075557, 022222, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717,
};

static void draw_fps(Uint16* picture, int w, int h)
{
    if (w < 40 || h < 20) {
        return;
    }
    char text[8];
    int  len = snprintf(text, sizeof(text), "%d", fps_now);
    for (int c = 0; c < len; c++) {
        const Uint16 glyph = digit_font[text[c] - '0'];
        for (int y = 0; y < 5; y++) {
            for (int x = 0; x < 3; x++) {
                const bool on = (glyph >> (14 - (y * 3 + x))) & 1;
                // Each font pixel is 2x2, on a black box.
                for (int sy = 0; sy < 2; sy++) {
                    Uint16* p = picture + (2 + y * 2 + sy) * w + 2 + c * 8 + x * 2;
                    p[0] = p[1] = on ? 0xFFFF : 0;
                }
            }
        }
    }
}

// The screen into `picture` by the PPA. The blend takes the screen as both
// background and foreground, the foreground opaque, so the output is the
// screen in RGB565. False when the PPA is not there or failed: then the CPU
// converts.
static bool convert_ppa(Uint16* picture)
{
    if (blend_client == NULL) {
        return false;
    }
    const uint32_t                w  = (uint32_t)screen->w;
    const uint32_t                h  = (uint32_t)screen->h;
    const ppa_in_pic_blk_config_t in = {
        .buffer   = screen->pixels,
        .pic_w    = w,
        .pic_h    = h,
        .block_w  = w,
        .block_h  = h,
        .blend_cm = PPA_BLEND_COLOR_MODE_A8,  // read as L8 through the table
    };
    const ppa_blend_oper_config_t op = {
        .in_bg = in,
        .in_fg = in,
        .out =
            {
                .buffer      = picture,
                .buffer_size = ((size_t)w * h * 2 + 63) & ~(size_t)63,  // display_alloc_buffer()
                .pic_w       = w,
                .pic_h       = h,
                .blend_cm    = PPA_BLEND_COLOR_MODE_RGB565,
            },
        .bg_alpha_update_mode = PPA_ALPHA_FIX_VALUE,
        .bg_alpha_fix_val     = 255,
        .fg_alpha_update_mode = PPA_ALPHA_FIX_VALUE,
        .fg_alpha_fix_val     = 255,
        .mode                 = PPA_TRANS_MODE_BLOCKING,
    };
    ppa_blend_set_l8_clut(screen->hwdata->clut);
    const esp_err_t res = ppa_do_blend(blend_client, &op);
    ppa_blend_set_l8_clut(NULL);
    if (res != ESP_OK) {
        ESP_LOGW(TAG, "PPA blend failed (%s), converting with the CPU", esp_err_to_name(res));
        ppa_unregister_client(blend_client);
        blend_client = NULL;
        return false;
    }
#ifndef DVX_RELEASE
    // Once, in the debug build, after a few frames with a palette: convert
    // the same frame with the CPU too and count the pixels that differ.
    static int checked;
    if (checked >= 0 && ++checked == 120) {
        checked = -1;
        const size_t n   = (size_t)w * h;
        Uint16*      cpu = (Uint16*)heap_caps_malloc(n * 2, MALLOC_CAP_SPIRAM);
        if (cpu != NULL) {
            convert(cpu, (const Uint8*)screen->pixels, screen->hwdata->lut, (int)n);
            size_t differ = 0;
            for (size_t i = 0; i < n; i++) {
                differ += cpu[i] != picture[i];
            }
            ESP_LOGI(TAG, "PPA against CPU colour conversion: %u of %u pixels differ", (unsigned)differ, (unsigned)n);
            heap_caps_free(cpu);
        }
    }
#endif
    return true;
}

// Converts the screen into a picture and puts it on the panel.
static void present(void)
{
    if (screen == NULL || !display_ready) {
        return;
    }
#ifndef DVX_RELEASE
    const int64_t t0 = esp_timer_get_time();
#endif
    Uint16* picture = pictures[back];
    if (!convert_ppa(picture)) {
        convert(picture, (const Uint8*)screen->pixels, screen->hwdata->lut, screen->w * screen->h);
    }
    if (show_fps) {
        draw_fps(picture, screen->w, screen->h);
    }
#ifndef DVX_RELEASE
    const int64_t t1 = esp_timer_get_time();
#endif
    // display_present_async() returns once the previous picture is on the
    // panel, so the other picture is free to convert into.
    display_present_async(picture);
    back ^= 1;
    palette_pending = false;
#ifndef DVX_RELEASE
    stat_convert_us += t1 - t0;
    stat_present_us += esp_timer_get_time() - t1;
#endif
}

void sdl12_video_size(int* w, int* h)
{
    *w = screen ? screen->w : 640;
    *h = screen ? screen->h : 480;
}

void sdl12_video_toggle_fps(void)
{
    show_fps = !show_fps;
}

void sdl12_video_idle(void)
{
    // A single palette change, and no frame for 50 ms: the game is waiting
    // for a key or for a file, with the old colours still on the panel.
    if (palette_pending && presented && esp_timer_get_time() - palette_pending_since > 50000) {
        present();
    }
}

unsigned sdl12_video_frame_number(void)
{
    return frame_number;
}

// Surfaces

static void set_masks(SDL_PixelFormat* f, int depth, Uint32 r, Uint32 g, Uint32 b, Uint32 a)
{
    f->BitsPerPixel  = (Uint8)depth;
    f->BytesPerPixel = (Uint8)((depth + 7) / 8);
    f->Rmask         = r;
    f->Gmask         = g;
    f->Bmask         = b;
    f->Amask         = a;
    f->alpha         = 255;
    // Shift and loss of each channel, from its mask.
    Uint32  masks[4] = {r, g, b, a};
    Uint8*  shift[4] = {&f->Rshift, &f->Gshift, &f->Bshift, &f->Ashift};
    Uint8*  loss[4]  = {&f->Rloss, &f->Gloss, &f->Bloss, &f->Aloss};
    for (int i = 0; i < 4; i++) {
        Uint32 m = masks[i];
        int    s = 0, bits = 0;
        if (m != 0) {
            while ((m & 1) == 0) {
                m >>= 1;
                s++;
            }
            while (m & 1) {
                m >>= 1;
                bits++;
            }
        }
        *shift[i] = (Uint8)s;
        *loss[i]  = (Uint8)(8 - (bits > 8 ? 8 : bits));
    }
}

// A surface without pixels: the format, and a palette for 8 bits.
static SDL_Surface* new_surface(int width, int height, int depth, Uint32 r, Uint32 g, Uint32 b, Uint32 a)
{
    if (depth != 8 && depth != 16 && depth != 24 && depth != 32) {
        SDL_SetError("No %d-bit surfaces", depth);
        return NULL;
    }
    SDL_Surface*     s = (SDL_Surface*)calloc(1, sizeof(SDL_Surface));
    SDL_PixelFormat* f = (SDL_PixelFormat*)calloc(1, sizeof(SDL_PixelFormat));
    if (s == NULL || f == NULL) {
        free(s);
        free(f);
        SDL_SetError("Out of memory");
        return NULL;
    }
    if (depth == 8) {
        SDL_Palette* pal    = (SDL_Palette*)calloc(1, sizeof(SDL_Palette));
        SDL_Color*   colors = (SDL_Color*)calloc(256, sizeof(SDL_Color));
        if (pal == NULL || colors == NULL) {
            free(pal);
            free(colors);
            free(s);
            free(f);
            SDL_SetError("Out of memory");
            return NULL;
        }
        // Black to white, as SDL 1.2 starts an 8-bit surface.
        for (int i = 0; i < 256; i++) {
            colors[i].r = colors[i].g = colors[i].b = (Uint8)i;
        }
        pal->ncolors = 256;
        pal->colors  = colors;
        f->palette   = pal;
        r = g = b = a = 0;
    }
    set_masks(f, depth, r, g, b, a);
    s->format   = f;
    s->w        = width;
    s->h        = height;
    s->pitch    = (Uint16)(((width * f->BytesPerPixel) + 3) & ~3);
    s->refcount = 1;
    s->clip_rect.w = (Uint16)width;
    s->clip_rect.h = (Uint16)height;
    return s;
}

static void free_format(SDL_PixelFormat* f)
{
    if (f == NULL) {
        return;
    }
    if (f->palette != NULL) {
        free(f->palette->colors);
        free(f->palette);
    }
    free(f);
}

SDL_Surface* SDL_CreateRGBSurface(Uint32 flags, int width, int height, int depth, Uint32 Rmask, Uint32 Gmask,
                                  Uint32 Bmask, Uint32 Amask)
{
    SDL_Surface* s = new_surface(width, height, depth, Rmask, Gmask, Bmask, Amask);
    if (s == NULL) {
        return NULL;
    }
    s->flags = flags & (SDL_SWSURFACE | SDL_SRCALPHA);
    const size_t size = (size_t)s->pitch * (height > 0 ? height : 1);
    s->pixels         = heap_caps_calloc(1, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s->pixels == NULL) {
        s->pixels = calloc(1, size);
    }
    if (s->pixels == NULL) {
        ESP_LOGW(TAG, "No memory for a %dx%d surface of %d bits", width, height, depth);
        free_format(s->format);
        free(s);
        SDL_SetError("Out of memory");
        return NULL;
    }
    return s;
}

SDL_Surface* SDL_CreateRGBSurfaceFrom(void* pixels, int width, int height, int depth, int pitch, Uint32 Rmask,
                                      Uint32 Gmask, Uint32 Bmask, Uint32 Amask)
{
    SDL_Surface* s = new_surface(width, height, depth, Rmask, Gmask, Bmask, Amask);
    if (s == NULL) {
        return NULL;
    }
    s->flags  = SDL_PREALLOC;
    s->pixels = pixels;
    s->pitch  = (Uint16)pitch;
    return s;
}

void SDL_FreeSurface(SDL_Surface* s)
{
    // The screen stays: SDL_SetVideoMode() changes it.
    if (s == NULL || s == screen) {
        return;
    }
    if (--s->refcount > 0) {
        return;
    }
    if ((s->flags & SDL_PREALLOC) == 0) {
        heap_caps_free(s->pixels);
    }
    free_format(s->format);
    free(s);
}

SDL_Surface* SDL_ConvertSurface(SDL_Surface* src, SDL_PixelFormat* fmt, Uint32 flags)
{
    if (src == NULL || fmt == NULL) {
        SDL_SetError("SDL_ConvertSurface: no surface");
        return NULL;
    }
    if (fmt->BitsPerPixel != src->format->BitsPerPixel) {
        SDL_SetError("No conversion from %d to %d bits", src->format->BitsPerPixel, fmt->BitsPerPixel);
        return NULL;
    }
    SDL_Surface* s = SDL_CreateRGBSurface(flags, src->w, src->h, fmt->BitsPerPixel, fmt->Rmask, fmt->Gmask,
                                          fmt->Bmask, fmt->Amask);
    if (s == NULL) {
        return NULL;
    }
    if (src->format->palette != NULL && s->format->palette != NULL) {
        memcpy(s->format->palette->colors, src->format->palette->colors, 256 * sizeof(SDL_Color));
    }
    const int row = src->w * src->format->BytesPerPixel;
    for (int y = 0; y < src->h; y++) {
        memcpy((Uint8*)s->pixels + y * s->pitch, (const Uint8*)src->pixels + y * src->pitch, (size_t)row);
    }
    if (src->flags & SDL_SRCCOLORKEY) {
        s->flags |= SDL_SRCCOLORKEY;
        s->format->colorkey = src->format->colorkey;
    }
    return s;
}

SDL_bool SDL_SetClipRect(SDL_Surface* s, const SDL_Rect* rect)
{
    if (s == NULL) {
        return SDL_FALSE;
    }
    if (rect == NULL) {
        s->clip_rect.x = 0;
        s->clip_rect.y = 0;
        s->clip_rect.w = (Uint16)s->w;
        s->clip_rect.h = (Uint16)s->h;
        return SDL_TRUE;
    }
    int x0 = rect->x, y0 = rect->y, x1 = rect->x + rect->w, y1 = rect->y + rect->h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    if (x1 <= x0 || y1 <= y0) {
        s->clip_rect.x = s->clip_rect.y = 0;
        s->clip_rect.w = s->clip_rect.h = 0;
        return SDL_FALSE;
    }
    s->clip_rect.x = (Sint16)x0;
    s->clip_rect.y = (Sint16)y0;
    s->clip_rect.w = (Uint16)(x1 - x0);
    s->clip_rect.h = (Uint16)(y1 - y0);
    return SDL_TRUE;
}

int SDL_SetColorKey(SDL_Surface* s, Uint32 flag, Uint32 key)
{
    if (s == NULL) {
        return -1;
    }
    if (flag & SDL_SRCCOLORKEY) {
        s->flags |= SDL_SRCCOLORKEY;
        s->format->colorkey = key;
    } else {
        s->flags &= ~SDL_SRCCOLORKEY;
        s->format->colorkey = 0;
    }
    return 0;
}

int SDL_LockSurface(SDL_Surface* s)
{
    (void)s;
    return 0;
}

void SDL_UnlockSurface(SDL_Surface* s)
{
    (void)s;
}

// SDL 1.2's blit: clipped to the destination's clip rectangle, and
// `dstrect` gets the rectangle that was drawn. Both surfaces must have the
// same depth; 8-bit pixels are copied as they are.
int SDL_UpperBlit(SDL_Surface* src, SDL_Rect* srcrect, SDL_Surface* dst, SDL_Rect* dstrect)
{
    if (src == NULL || dst == NULL || src->pixels == NULL || dst->pixels == NULL) {
        SDL_SetError("SDL_UpperBlit: passed a NULL surface");
        return -1;
    }
    if (src->format->BitsPerPixel != dst->format->BitsPerPixel) {
        SDL_SetError("No blit from %d to %d bits", src->format->BitsPerPixel, dst->format->BitsPerPixel);
        return -1;
    }
    int sx = 0, sy = 0, w = src->w, h = src->h;
    if (srcrect != NULL) {
        sx = srcrect->x;
        sy = srcrect->y;
        w  = srcrect->w;
        h  = srcrect->h;
        // Clip to the source.
        if (sx < 0) {
            w += sx;
            sx = 0;
        }
        if (sy < 0) {
            h += sy;
            sy = 0;
        }
        if (sx + w > src->w) w = src->w - sx;
        if (sy + h > src->h) h = src->h - sy;
    }
    int dx = dstrect ? dstrect->x : 0;
    int dy = dstrect ? dstrect->y : 0;
    // Clip to the destination's clip rectangle.
    const SDL_Rect* c = &dst->clip_rect;
    if (dx < c->x) {
        const int d = c->x - dx;
        sx += d;
        w -= d;
        dx = c->x;
    }
    if (dy < c->y) {
        const int d = c->y - dy;
        sy += d;
        h -= d;
        dy = c->y;
    }
    if (dx + w > c->x + c->w) w = c->x + c->w - dx;
    if (dy + h > c->y + c->h) h = c->y + c->h - dy;
    if (dstrect != NULL) {
        dstrect->x = (Sint16)dx;
        dstrect->y = (Sint16)dy;
        dstrect->w = (Uint16)(w > 0 ? w : 0);
        dstrect->h = (Uint16)(h > 0 ? h : 0);
    }
    if (w <= 0 || h <= 0) {
        return 0;
    }
    const int bpp = src->format->BytesPerPixel;
    for (int y = 0; y < h; y++) {
        const Uint8* in  = (const Uint8*)src->pixels + (sy + y) * src->pitch + sx * bpp;
        Uint8*       out = (Uint8*)dst->pixels + (dy + y) * dst->pitch + dx * bpp;
        if ((src->flags & SDL_SRCCOLORKEY) && bpp == 1) {
            const Uint8 key = (Uint8)src->format->colorkey;
            for (int x = 0; x < w; x++) {
                if (in[x] != key) {
                    out[x] = in[x];
                }
            }
        } else if ((src->flags & SDL_SRCCOLORKEY) && bpp == 4) {
            const Uint32* i32 = (const Uint32*)in;
            Uint32*       o32 = (Uint32*)out;
            for (int x = 0; x < w; x++) {
                if (i32[x] != src->format->colorkey) {
                    o32[x] = i32[x];
                }
            }
        } else {
            memmove(out, in, (size_t)w * bpp);
        }
    }
    return 0;
}

// Nearest-neighbour stretch, the same depth on both sides.
int SDL_SoftStretch(SDL_Surface* src, SDL_Rect* srcrect, SDL_Surface* dst, SDL_Rect* dstrect)
{
    if (src == NULL || dst == NULL || src->format->BytesPerPixel != dst->format->BytesPerPixel) {
        SDL_SetError("SDL_SoftStretch: surfaces differ");
        return -1;
    }
    SDL_Rect s = srcrect ? *srcrect : (SDL_Rect){0, 0, (Uint16)src->w, (Uint16)src->h};
    SDL_Rect d = dstrect ? *dstrect : (SDL_Rect){0, 0, (Uint16)dst->w, (Uint16)dst->h};
    if (s.w == 0 || s.h == 0 || d.w == 0 || d.h == 0) {
        return 0;
    }
    const int bpp = src->format->BytesPerPixel;
    for (int y = 0; y < d.h; y++) {
        const int ty = d.y + y;
        if (ty < 0 || ty >= dst->h) {
            continue;
        }
        const int    syy = s.y + (y * s.h) / d.h;
        const Uint8* in  = (const Uint8*)src->pixels + syy * src->pitch;
        Uint8*       out = (Uint8*)dst->pixels + ty * dst->pitch;
        for (int x = 0; x < d.w; x++) {
            const int tx = d.x + x;
            if (tx < 0 || tx >= dst->w) {
                continue;
            }
            const int sxx = s.x + (x * s.w) / d.w;
            memcpy(out + tx * bpp, in + sxx * bpp, (size_t)bpp);
        }
    }
    return 0;
}

int SDL_FillRect(SDL_Surface* dst, SDL_Rect* dstrect, Uint32 color)
{
    if (dst == NULL || dst->pixels == NULL) {
        return 0;
    }
    int x0 = dstrect ? dstrect->x : 0;
    int y0 = dstrect ? dstrect->y : 0;
    int x1 = dstrect ? x0 + dstrect->w : dst->w;
    int y1 = dstrect ? y0 + dstrect->h : dst->h;
    const SDL_Rect* c = &dst->clip_rect;
    if (x0 < c->x) x0 = c->x;
    if (y0 < c->y) y0 = c->y;
    if (x1 > c->x + c->w) x1 = c->x + c->w;
    if (y1 > c->y + c->h) y1 = c->y + c->h;
    const int bpp = dst->format->BytesPerPixel;
    for (int y = y0; y < y1 && x1 > x0; y++) {
        Uint8* row = (Uint8*)dst->pixels + y * dst->pitch + x0 * bpp;
        if (bpp == 1) {
            memset(row, (int)color, (size_t)(x1 - x0));
        } else {
            for (int x = 0; x < x1 - x0; x++) {
                memcpy(row + x * bpp, &color, (size_t)bpp);
            }
        }
    }
    return 0;
}

int SDL_SetColors(SDL_Surface* s, SDL_Color* colors, int first, int ncolors)
{
    if (s == NULL || s->format->palette == NULL) {
        return 0;
    }
    SDL_Palette* p       = s->format->palette;
    bool         changed = false;
    for (int i = 0; i < ncolors && first + i < p->ncolors; i++) {
        const SDL_Color c    = colors[i];
        p->colors[first + i] = c;
        if (s->hwdata != NULL) {
            s->hwdata->clut[first + i] = 0xFF000000u | ((Uint32)c.r << 16) | ((Uint32)c.g << 8) | c.b;
            const Uint16 rgb = (Uint16)(((c.r >> 3) << 11) | ((c.g >> 2) << 5) | (c.b >> 3));
            if (s->hwdata->lut[first + i] != rgb) {
                s->hwdata->lut[first + i] = rgb;
                changed                   = true;
            }
        }
    }
    if (changed && s == screen && presented) {
        if (palette_pending) {
            present();  // the second change without a frame: a fade
        } else {
            palette_pending       = true;
            palette_pending_since = esp_timer_get_time();
        }
    }
    return 1;
}

int SDL_SetPalette(SDL_Surface* s, int flags, SDL_Color* colors, int first, int ncolors)
{
    (void)flags;
    return SDL_SetColors(s, colors, first, ncolors);
}

// The end of a frame. The game always means the whole screen.
void SDL_UpdateRect(SDL_Surface* s, Sint32 x, Sint32 y, Uint32 w, Uint32 h)
{
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    if (s != screen || !display_ready) {
        return;
    }
    present();
    presented = true;
    frame_number++;
    crashlog_progress();

    const int64_t now = esp_timer_get_time();
    fps_count++;
    if (now - fps_second_start >= 1000000) {
        fps_now          = (int)((fps_count * 1000000LL + 500000) / (now - fps_second_start));
        fps_count        = 0;
        fps_second_start = now;
    }
#ifndef DVX_RELEASE
    // The frame rate in the log every 5 s, and where a frame's time goes.
    stat_frames++;
    if (stat_start == 0) {
        stat_start      = now;
        stat_frames     = 0;
        stat_convert_us = 0;
        stat_present_us = 0;
    } else if (now - stat_start >= 5000000) {
        const double frame_ms   = (now - stat_start) / 1000.0 / stat_frames;
        const double convert_ms = stat_convert_us / 1000.0 / stat_frames;
        const double present_ms = stat_present_us / 1000.0 / stat_frames;
        ESP_LOGI(TAG, "%.1f fps at %dx%d: %.1f ms a frame, %.1f game, %.1f colour conversion, %.1f waiting for the panel",
                 1000.0 / frame_ms, screen->w, screen->h, frame_ms, frame_ms - convert_ms - present_ms, convert_ms,
                 present_ms);
        stat_start      = now;
        stat_frames     = 0;
        stat_convert_us = 0;
        stat_present_us = 0;
    }
#endif
}

void SDL_UpdateRects(SDL_Surface* s, int numrects, SDL_Rect* rects)
{
    (void)numrects;
    (void)rects;
    SDL_UpdateRect(s, 0, 0, 0, 0);
}

int SDL_Flip(SDL_Surface* s)
{
    SDL_UpdateRect(s, 0, 0, 0, 0);
    return 0;
}

int SDL_VideoModeOK(int width, int height, int bpp, Uint32 flags)
{
    (void)flags;
    (void)bpp;
    // Small modes too: the films ask for the film's size shaped like the
    // panel (320x192 for Diablo's, 400x240 for Hellfire's), and the PPA
    // scales them up to the panel.
    return (width >= 64 && height >= 64 && width <= MAX_W && height <= MAX_H) ? 8 : 0;
}

// The panel's own size first: the game then draws more of the dungeon, with
// square pixels and no scaling.
SDL_Rect** SDL_ListModes(SDL_PixelFormat* format, Uint32 flags)
{
    (void)format;
    (void)flags;
    static SDL_Rect  modes[] = {
        {0, 0, 800, 480},
        {0, 0, 640, 480},
    };
    static SDL_Rect* list[]  = {&modes[0], &modes[1], NULL};
    return list;
}

// Without memory for a new mode the game keeps the mode it has. It stops
// with an error only when there is no mode at all.
SDL_Surface* SDL_SetVideoMode(int width, int height, int bpp, Uint32 flags)
{
    ESP_LOGI(TAG, "Video mode %dx%d, %d bits asked for", width, height, bpp);
    // 0x0 means: the mode there is, as in SDL 1.2. The game asks for that
    // when the Fullscreen option changes (SetFullscreenMode() in
    // utils/display.cpp), and keeps drawing at the size it had.
    if (width == 0 || height == 0) {
        width  = (screen != NULL && screen->pixels != NULL) ? screen->w : MAX_W;
        height = (screen != NULL && screen->pixels != NULL) ? screen->h : MAX_H;
    }
    if (!SDL_VideoModeOK(width, height, bpp, flags)) {
        if (screen != NULL && screen->pixels != NULL) {
            ESP_LOGW(TAG, "No %dx%d mode: the game stays in %dx%d", width, height, screen->w, screen->h);
            return screen;
        }
        // A diablo.ini from a PC can ask for 1920x1080. The game takes the
        // size it gets from SDL_GetVideoInfo().
        ESP_LOGW(TAG, "No %dx%d mode: %dx%d instead", width, height, MAX_W, MAX_H);
        width  = MAX_W;
        height = MAX_H;
    }

    if (screen == NULL) {
        screen = new_surface(width, height, 8, 0, 0, 0, 0);
        struct private_hwdata* hw =
            (struct private_hwdata*)heap_caps_calloc(1, sizeof(struct private_hwdata), MALLOC_CAP_INTERNAL);
        if (screen == NULL || hw == NULL) {
            SDL_SetError("Out of memory");
            screen = NULL;
            return NULL;
        }
        // The palette starts black.
        memset(screen->format->palette->colors, 0, 256 * sizeof(SDL_Color));
        screen->hwdata = hw;
    }
    const bool had_mode = screen->pixels != NULL;
    if (had_mode && screen->w == width && screen->h == height) {
        return screen;
    }

    // The new screen and pictures, before the old ones go.
    const size_t size            = (size_t)width * height;
    void*        pixels          = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    Uint16*      new_pictures[2] = {display_alloc_buffer(width, height), display_alloc_buffer(width, height)};

    esp_err_t res = (pixels != NULL && new_pictures[0] != NULL && new_pictures[1] != NULL) ? ESP_OK : ESP_ERR_NO_MEM;
    if (res == ESP_OK) {
        if (display_ready) {
            display_present_wait();
        }
        display_set_pixel_aspect(1.0f);
        res = display_ready ? display_set_picture_size(width, height) : display_init(width, height);
        if (res != ESP_OK && had_mode) {
            display_set_picture_size(screen->w, screen->h);
        }
    }
    if (res != ESP_OK) {
        heap_caps_free(pixels);
        heap_caps_free(new_pictures[0]);
        heap_caps_free(new_pictures[1]);
        if (had_mode) {
            ESP_LOGW(TAG, "No %dx%d mode (%s): the game stays in %dx%d", width, height, esp_err_to_name(res),
                     screen->w, screen->h);
            return screen;
        }
        SDL_SetError("No %dx%d mode: %s", width, height, esp_err_to_name(res));
        return NULL;
    }

    heap_caps_free(screen->pixels);
    memset(pixels, 0, size);
    screen->pixels = pixels;
    for (int i = 0; i < 2; i++) {
        heap_caps_free(pictures[i]);
        pictures[i] = new_pictures[i];
    }
    if (blend_client == NULL) {
        const ppa_client_config_t config = {
            .oper_type             = PPA_OPERATION_BLEND,
            .max_pending_trans_num = 1,
        };
        if (ppa_register_client(&config, &blend_client) != ESP_OK) {
            ESP_LOGW(TAG, "No PPA blend client, converting with the CPU");
            blend_client = NULL;
        }
    }
    display_ready   = true;
    back            = 0;
    presented       = false;
    palette_pending = false;

    screen->flags       = SDL_HWSURFACE | SDL_HWPALETTE | SDL_FULLSCREEN;
    screen->w           = width;
    screen->h           = height;
    screen->pitch       = (Uint16)width;
    screen->clip_rect.x = 0;
    screen->clip_rect.y = 0;
    screen->clip_rect.w = (Uint16)width;
    screen->clip_rect.h = (Uint16)height;
    ESP_LOGI(TAG, "Video mode %dx%d, screen in %s", width, height,
             esp_ptr_external_ram(screen->pixels) ? "PSRAM" : "internal RAM");
    return screen;
}

SDL_Surface* SDL_GetVideoSurface(void)
{
    return screen;
}

void SDL_VideoQuit(void)
{
}

const SDL_VideoInfo* SDL_GetVideoInfo(void)
{
    static SDL_PixelFormat format;
    static SDL_VideoInfo   info;
    format.BitsPerPixel  = 8;
    format.BytesPerPixel = 1;
    info.vfmt            = &format;
    info.current_w       = screen ? screen->w : MAX_W;
    info.current_h       = screen ? screen->h : MAX_H;
    return &info;
}

char* SDL_VideoDriverName(char* namebuf, int maxlen)
{
    if (namebuf != NULL && maxlen > 0) {
        strncpy(namebuf, "tanmatsu", maxlen - 1);
        namebuf[maxlen - 1] = '\0';
    }
    return namebuf;
}

// Window manager: there is no window.

void SDL_WM_SetCaption(const char* title, const char* icon)
{
    (void)title;
    (void)icon;
}

void SDL_WM_SetIcon(SDL_Surface* icon, Uint8* mask)
{
    (void)icon;
    (void)mask;
}

int SDL_WM_ToggleFullScreen(SDL_Surface* surface)
{
    (void)surface;
    return 1;
}

SDL_GrabMode SDL_WM_GrabInput(SDL_GrabMode mode)
{
    static SDL_GrabMode grab = SDL_GRAB_OFF;
    if (mode != SDL_GRAB_QUERY) {
        grab = mode;
    }
    return grab;
}

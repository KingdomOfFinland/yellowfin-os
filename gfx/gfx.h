#ifndef YELLOWFIN_GFX_H
#define YELLOWFIN_GFX_H

#include <stdint.h>
#include "types.h"

typedef struct {
    int w, h;
    uint32_t *px;
} gfx_image;

int gfx_init(void);

uint32_t gfx_w(void);
uint32_t gfx_h(void);

void gfx_clear(uint32_t color);
void gfx_rect(int x, int y, int w, int h, uint32_t color);
void gfx_frame(int x, int y, int w, int h, uint32_t color);
void gfx_vgradient(int x, int y, int w, int h,
                   uint32_t top, uint32_t bottom);
void gfx_blend_rect(int x, int y, int w, int h,
                    uint32_t color, uint32_t alpha);

void gfx_text(int x, int y, const char *s, uint32_t fg);
void gfx_text_mono(int x, int y, const char *s, uint32_t fg);
int gfx_text_width(const char *s);

void gfx_flip(void);
void gfx_flip_rect(int x, int y, int w, int h);
void gfx_capture(void);

void gfx_blit(const gfx_image *im, int x, int y);
void gfx_blit_scaled(const gfx_image *im, int x, int y, int w, int h);

void gfx_getrect(int x, int y, int w, int h, uint32_t *buf);
void gfx_putrect(int x, int y, int w, int h, const uint32_t *buf);

#endif
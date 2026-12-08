/*
 * ApacheOS - BMW Panoramic iDrive X / xDrive Infotainment UI
 * Target: Lenovo Tab M7 LTE (TB-7305X) - 600x1024 portrait fb0 -> 1024x600 landscape
 * Pure Linux Framebuffer (/dev/fb0) + Evdev (/dev/input/event*) + stb_truetype
 * Zero external runtime dependencies, static ARMv7 binary.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/sysinfo.h>
#include <time.h>
#include <unistd.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#include "font_ttf.h"

#define W 1024
#define H 600

/* BMW iDrive X / xDrive Color Palette (ARGB32; auto-converted to RGBA_8888 in present_fb) */
#define COL_MAP_GROUND   0xFF131C28
#define COL_MAP_WATER    0xFF082238
#define COL_MAP_ROAD     0xFFB8C6D8
#define COL_MAP_ROAD_SHD 0xFF28364A
#define COL_MAP_ROAD_SEC 0xFF3E5066
#define COL_MAP_BLD_TOP  0xFF2D6399
#define COL_MAP_BLD_RIM  0xFF4C92D9
#define COL_MAP_BLD_FRT  0xFF17365C
#define COL_MAP_BLD_SID  0xFF0D2038
#define COL_BMW_SKY      0xFF00A8FF
#define COL_BMW_BLUE     0xFF005CE6
#define COL_M_RED        0xFFE62028
#define COL_WHITE        0xFFF5F8FF
#define COL_SILVER       0xFFB6C2D6
#define COL_MUTED        0xFF6B7994
#define COL_GREEN        0xFF1ED760
#define COL_AMBER        0xFFFFA514
#define COL_CYAN         0xFF33E1FF
#define COL_CARD_BORDER  0xFF29568F

static volatile int running = 1;
static uint32_t backbuf[W * H];
static uint32_t blurtmp[W * H];

static int fb_fd = -1;
static uint8_t *fb_mem = NULL;
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
static size_t fb_size = 0;
static int fb_page = 0;

/* Touch & keypad state */
static int touch_fd = -1;
static int kpd_fd = -1;
static int touch_raw_x = 0, touch_raw_y = 0;
static int touch_down = 0;
static int touch_just_pressed = 0;
static int prev_touch_down = 0;
static int prev_touch_x = 0, prev_touch_y = 0;
static int touch_x = 0, touch_y = 0;

/* Views */
enum {
    VIEW_HOME = 0,
    VIEW_SPORT = 1,
    VIEW_MEDIA = 2,
    VIEW_APPS = 3,
    VIEW_VEHICLE = 4,
    VIEW_SYSTEM = 5
};
static int current_view = VIEW_HOME;
static int brightness_level = 215;
static float climate_temp = 21.0f;

enum { MODE_RAIN = 0, MODE_ROAD = 1, MODE_DYNAMIC = 2, MODE_RACE = 3 };
static int ride_mode = MODE_DYNAMIC;
static const char *mode_names[4] = {"RAIN", "COMFORT", "xDRIVE", "SPORT+"};
static const uint32_t mode_colors[4] = {COL_CYAN, COL_BMW_SKY, COL_BMW_SKY, COL_M_RED};

/* Map camera & cruise state */
static float map_cam_x = 0.0f;
static float map_cam_y = 0.0f;
static float map_zoom = 1.0f;
static int map_cruise = 1;
static float anim_phase = 0.0f;

/* Media state */
static int media_playing = 1;
static int media_track = 0;
static float media_progress = 0.38f;
static const char *tracks[4] = {
    "Easy On Me",
    "Midnight Autobahn",
    "xDrive Horizon",
    "Bavarian Dusk"
};
static const char *artists[4] = {
    "Adele",
    "Synthwave Drive",
    "Hans Zimmer",
    "Night Rider FM"
};

static int lap_running = 0;
static int lap_ms = 0;

/* Font cache */
static stbtt_fontinfo font_info;
static int font_ready = 0;
#define NUM_FONT_SIZES 6
static const float font_sizes[NUM_FONT_SIZES] = {12.0f, 15.0f, 18.0f, 24.0f, 34.0f, 64.0f};
typedef struct {
    uint8_t *bmp;
    int w, h, xoff, yoff, advance;
} CachedGlyph;
static CachedGlyph glyph_cache[NUM_FONT_SIZES][96];

static void sig_handler(int s) { (void)s; running = 0; }

static inline uint32_t lerp_col(uint32_t c1, uint32_t c2, float t) {
    if (t <= 0.0f) return c1;
    if (t >= 1.0f) return c2;
    int it = (int)(t * 256.0f);
    int r1 = (c1 >> 16) & 0xFF, g1 = (c1 >> 8) & 0xFF, b1 = c1 & 0xFF;
    int r2 = (c2 >> 16) & 0xFF, g2 = (c2 >> 8) & 0xFF, b2 = c2 & 0xFF;
    int r = r1 + (((r2 - r1) * it) >> 8);
    int g = g1 + (((g2 - g1) * it) >> 8);
    int b = b1 + (((b2 - b1) * it) >> 8);
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline void blend_px(int x, int y, uint32_t col, uint8_t a) {
    if ((unsigned)x >= W || (unsigned)y >= H || a == 0) return;
    if (a == 255) { backbuf[y * W + x] = col; return; }
    uint32_t dst = backbuf[y * W + x];
    uint32_t inv = 255 - a;
    uint32_t r = ((((col >> 16) & 0xFF) * a) + (((dst >> 16) & 0xFF) * inv)) >> 8;
    uint32_t g = ((((col >> 8) & 0xFF) * a) + (((dst >> 8) & 0xFF) * inv)) >> 8;
    uint32_t b = (((col & 0xFF) * a) + ((dst & 0xFF) * inv)) >> 8;
    backbuf[y * W + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void fill_rect(int x, int y, int w, int h, uint32_t col) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w), y1 = (y + h) > H ? H : (y + h);
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = &backbuf[yy * W];
        for (int xx = x0; xx < x1; xx++) row[xx] = col;
    }
}

static void fill_rect_alpha(int x, int y, int w, int h, uint32_t col, uint8_t a) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w), y1 = (y + h) > H ? H : (y + h);
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) blend_px(xx, yy, col, a);
    }
}

static void fill_grad_h(int x, int y, int w, int h, uint32_t c_left, uint32_t c_right) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w), y1 = (y + h) > H ? H : (y + h);
    if (w <= 0) return;
    for (int xx = x0; xx < x1; xx++) {
        uint32_t col = lerp_col(c_left, c_right, (float)(xx - x) / (float)w);
        for (int yy = y0; yy < y1; yy++) backbuf[yy * W + xx] = col;
    }
}

static void draw_circle_aa(int cx, int cy, float r, uint32_t col, uint8_t alpha) {
    int x0 = (int)(cx - r - 2), y0 = (int)(cy - r - 2);
    int x1 = (int)(cx + r + 2), y1 = (int)(cy + r + 2);
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 >= W) x1 = W - 1; if (y1 >= H) y1 = H - 1;
    for (int yy = y0; yy <= y1; yy++) {
        float dy = (float)(yy - cy);
        for (int xx = x0; xx <= x1; xx++) {
            float dx = (float)(xx - cx);
            float d = sqrtf(dx * dx + dy * dy);
            if (d > r + 0.7f) continue;
            float cov = (d > r - 0.7f) ? (r + 0.7f - d) / 1.4f : 1.0f;
            if (cov > 0.0f) blend_px(xx, yy, col, (uint8_t)(cov * alpha));
        }
    }
}

static void draw_line_aa(int x0, int y0, int x1, int y1, int thickness, uint32_t col, uint8_t alpha) {
    int dx = abs(x1 - x0), dy = abs(y1 - y0);
    int steps = dx > dy ? dx : dy;
    if (steps == 0) return;
    float r = thickness * 0.5f;
    int ri = (int)ceilf(r);
    for (int i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        int px = x0 + (int)((x1 - x0) * t);
        int py = y0 + (int)((y1 - y0) * t);
        for (int oy = -ri; oy <= ri; oy++) {
            for (int ox = -ri; ox <= ri; ox++) {
                float d = sqrtf((float)(ox * ox + oy * oy));
                if (d <= r + 0.5f) {
                    float cov = (d > r - 0.5f) ? (r + 0.5f - d) : 1.0f;
                    if (cov > 0.0f) blend_px(px + ox, py + oy, col, (uint8_t)(cov * alpha));
                }
            }
        }
    }
}

/* Scanline Triangle & Convex Quad Rasterizer for True 3D Perspective Buildings */
static void fill_tri(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t col) {
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; t = x0; x0 = x1; x1 = t; }
    if (y1 > y2) { int t = y1; y1 = y2; y2 = t; t = x1; x1 = x2; x2 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; t = x0; x0 = x1; x1 = t; }
    if (y2 == y0) return;

    int total_h = y2 - y0;
    for (int y = y0; y <= y2; y++) {
        if ((unsigned)y >= H) continue;
        int second_half = (y > y1 || y1 == y0);
        int seg_h = second_half ? (y2 - y1) : (y1 - y0);
        if (seg_h == 0) continue;
        float alpha = (float)(y - y0) / (float)total_h;
        float beta = (float)(y - (second_half ? y1 : y0)) / (float)seg_h;
        int ax = x0 + (int)((x2 - x0) * alpha);
        int bx = second_half ? (x1 + (int)((x2 - x1) * beta)) : (x0 + (int)((x1 - x0) * beta));
        if (ax > bx) { int t = ax; ax = bx; bx = t; }
        if (ax < 0) ax = 0;
        if (bx >= W) bx = W - 1;
        uint32_t *row = &backbuf[y * W];
        for (int x = ax; x <= bx; x++) row[x] = col;
    }
}

static void fill_quad(int x0, int y0, int x1, int y1, int x2, int y2, int x3, int y3, uint32_t col) {
    fill_tri(x0, y0, x1, y1, x2, y2, col);
    fill_tri(x0, y0, x2, y2, x3, y3, col);
}

/* Fast 2-pass separable backdrop blur for genuine frosted glass */
static void blur_backdrop(int x, int y, int w, int h, int rad) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w), y1 = (y + h) > H ? H : (y + h);
    int div = rad * 2 + 1;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *src = &backbuf[yy * W];
        uint32_t *dst = &blurtmp[yy * W];
        for (int xx = x0; xx < x1; xx++) {
            uint32_t sr = 0, sg = 0, sb = 0;
            for (int k = -rad; k <= rad; k++) {
                int sx = xx + k;
                if (sx < x0) sx = x0; else if (sx >= x1) sx = x1 - 1;
                uint32_t p = src[sx];
                sr += (p >> 16) & 0xFF;
                sg += (p >> 8) & 0xFF;
                sb += p & 0xFF;
            }
            dst[xx] = 0xFF000000u | ((sr / div) << 16) | ((sg / div) << 8) | (sb / div);
        }
    }
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *dst = &backbuf[yy * W];
        for (int xx = x0; xx < x1; xx++) {
            uint32_t sr = 0, sg = 0, sb = 0;
            for (int k = -rad; k <= rad; k++) {
                int sy = yy + k;
                if (sy < y0) sy = y0; else if (sy >= y1) sy = y1 - 1;
                uint32_t p = blurtmp[sy * W + xx];
                sr += (p >> 16) & 0xFF;
                sg += (p >> 8) & 0xFF;
                sb += p & 0xFF;
            }
            dst[xx] = 0xFF000000u | ((sr / div) << 16) | ((sg / div) << 8) | (sb / div);
        }
    }
}

/* BMW iDrive X Frosted Glass Card with Real Backdrop Blur, Specular Rim & Azure Sweep */
static void draw_frosted_card(int x, int y, int w, int h, int r,
                              uint32_t tint_top, uint32_t tint_bot,
                              uint8_t bg_alpha, uint32_t border_col, int azure_glow) {
    /* Subtle soft drop shadow beneath card */
    fill_rect_alpha(x + 4, y + 6, w, h, 0xFF020408, 70);
    blur_backdrop(x + 2, y + 2, w - 4, h - 4, 4);

    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w), y1 = (y + h) > H ? H : (y + h);
    float fr = (float)r;

    for (int yy = y0; yy < y1; yy++) {
        float fy = (float)(yy - y) / (float)(h > 1 ? h - 1 : 1);
        uint32_t tint = lerp_col(tint_top, tint_bot, fy);
        for (int xx = x0; xx < x1; xx++) {
            int dx = 0, dy = 0;
            if (xx < x + r) dx = (x + r) - xx;
            else if (xx >= x + w - r) dx = xx - (x + w - r - 1);
            if (yy < y + r) dy = (y + r) - yy;
            else if (yy >= y + h - r) dy = yy - (y + h - r - 1);

            if (dx > 0 && dy > 0) {
                float d = sqrtf((float)(dx * dx + dy * dy));
                if (d > fr + 0.8f) continue;
                if (d > fr - 1.3f) {
                    float a = 1.0f - (d - (fr - 1.3f)) / 2.1f;
                    if (a < 0.0f) a = 0.0f;
                    if (a > 1.0f) a = 1.0f;
                    blend_px(xx, yy, border_col, (uint8_t)(a * 235.0f));
                    continue;
                }
            } else if (yy == y || yy == y + h - 1 || xx == x || xx == x + w - 1) {
                blend_px(xx, yy, yy == y ? COL_BMW_SKY : border_col, yy == y ? 185 : 220);
                continue;
            }

            uint32_t c = tint;
            if (azure_glow) {
                float gx = (float)(xx - (x + w * 0.38f)) / (w * 0.52f);
                float gy = (float)(yy - (y + h * 0.42f)) / (h * 0.62f);
                float g2 = gx * gx + gy * gy;
                if (g2 < 1.0f) {
                    float wgt = (1.0f - g2) * (1.0f - g2) * 0.68f;
                    c = lerp_col(c, 0xFF1F94FF, wgt);
                }
            }
            blend_px(xx, yy, c, bg_alpha);
        }
    }
}

static void fill_rounded_pill(int x, int y, int w, int h, int r, uint32_t col, uint8_t alpha) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w), y1 = (y + h) > H ? H : (y + h);
    float fr = (float)r;
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            int dx = 0, dy = 0;
            if (xx < x + r) dx = (x + r) - xx;
            else if (xx >= x + w - r) dx = xx - (x + w - r - 1);
            if (yy < y + r) dy = (y + r) - yy;
            else if (yy >= y + h - r) dy = yy - (y + h - r - 1);
            if (dx > 0 && dy > 0) {
                float d = sqrtf((float)(dx * dx + dy * dy));
                if (d > fr + 0.6f) continue;
                if (d > fr - 0.8f) {
                    float a = 1.0f - (d - (fr - 0.8f)) / 1.4f;
                    if (a < 0.0f) a = 0.0f;
                    blend_px(xx, yy, col, (uint8_t)(a * alpha));
                    continue;
                }
            }
            blend_px(xx, yy, col, alpha);
        }
    }
}

static void draw_aa_arc(int cx, int cy, int r_outer, int thickness,
                        float start_deg, float end_deg,
                        uint32_t c_start, uint32_t c_end, uint8_t alpha) {
    if (end_deg <= start_deg) return;
    int r_inner = r_outer - thickness;
    int pad = r_outer + 2;
    int x0 = cx - pad < 0 ? 0 : cx - pad, y0 = cy - pad < 0 ? 0 : cy - pad;
    int x1 = cx + pad >= W ? W - 1 : cx + pad, y1 = cy + pad >= H ? H - 1 : cy + pad;
    float span = end_deg - start_deg;
    for (int yy = y0; yy <= y1; yy++) {
        int dy = yy - cy;
        for (int xx = x0; xx <= x1; xx++) {
            int dx = xx - cx;
            float dist2 = (float)(dx * dx + dy * dy);
            if (dist2 > (float)((r_outer + 1) * (r_outer + 1)) ||
                dist2 < (float)((r_inner - 1) * (r_inner - 1))) continue;
            float deg = atan2f((float)dy, (float)dx) * 180.0f / 3.14159265f;
            if (deg < 0.0f) deg += 360.0f;
            float rel = deg - start_deg;
            if (rel < -90.0f) rel += 360.0f;
            if (rel < 0.0f || rel > span) continue;
            float dist = sqrtf(dist2), cov = 1.0f;
            if (dist > (float)r_outer - 0.8f) cov = (float)r_outer + 0.5f - dist;
            else if (dist < (float)r_inner + 0.8f) cov = dist - ((float)r_inner - 0.5f);
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            uint32_t col = (c_start == c_end) ? c_start : lerp_col(c_start, c_end, rel / span);
            blend_px(xx, yy, col, (uint8_t)(cov * alpha));
        }
    }
}

/* Font */
static void init_font(void) {
    if (stbtt_InitFont(&font_info, ui_font_ttf, stbtt_GetFontOffsetForIndex(ui_font_ttf, 0))) font_ready = 1;
    memset(glyph_cache, 0, sizeof(glyph_cache));
}

static int size_idx_for_px(float px) {
    int best = 0; float best_d = 9999.0f;
    for (int i = 0; i < NUM_FONT_SIZES; i++) {
        float d = fabsf(font_sizes[i] - px);
        if (d < best_d) { best_d = d; best = i; }
    }
    return best;
}

static CachedGlyph *get_glyph(int sidx, char c) {
    if (c < 32 || c > 126) c = '?';
    int ci = (int)c - 32;
    CachedGlyph *g = &glyph_cache[sidx][ci];
    if (!g->bmp && font_ready) {
        float scale = stbtt_ScaleForPixelHeight(&font_info, font_sizes[sidx]);
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&font_info, c, &adv, &lsb);
        g->advance = (int)(adv * scale + 0.5f);
        g->bmp = stbtt_GetCodepointBitmap(&font_info, 0, scale, c, &g->w, &g->h, &g->xoff, &g->yoff);
        if (!g->bmp) { g->bmp = (uint8_t *)calloc(1, 1); g->w = 0; g->h = 0; }
    }
    return g;
}

static void draw_text_sz(int x, int y, const char *s, uint32_t col, float px_size) {
    if (!font_ready || !s) return;
    int sidx = size_idx_for_px(px_size);
    int baseline = y + (int)(font_sizes[sidx] * 0.82f);
    int cx = x;
    while (*s) {
        CachedGlyph *g = get_glyph(sidx, *s);
        if (g->w > 0 && g->h > 0) {
            for (int row = 0; row < g->h; row++) {
                int py = baseline + g->yoff + row;
                if ((unsigned)py >= H) continue;
                for (int col_i = 0; col_i < g->w; col_i++) {
                    int px = cx + g->xoff + col_i;
                    if ((unsigned)px >= W) continue;
                    uint8_t a = g->bmp[row * g->w + col_i];
                    if (a > 4) blend_px(px, py, col, a);
                }
            }
        }
        cx += g->advance;
        s++;
    }
}

static int measure_text_w(const char *s, float px_size) {
    if (!font_ready || !s) return 0;
    int sidx = size_idx_for_px(px_size);
    int w = 0;
    while (*s) { w += get_glyph(sidx, *s)->advance; s++; }
    return w;
}

static void draw_text_centered(int cx, int y, const char *s, uint32_t col, float px_size) {
    draw_text_sz(cx - measure_text_w(s, px_size) / 2, y, s, col, px_size);
}

/* Crisp BMW Vector Icons */
static void draw_bmw_roundel(int cx, int cy, int r) {
    draw_circle_aa(cx, cy, (float)r, 0xFF141820, 255);
    draw_aa_arc(cx, cy, r, 2, 0.0f, 360.0f, COL_SILVER, COL_SILVER, 240);
    int ir = r - 4;
    for (int dy = -ir; dy <= ir; dy++) {
        for (int dx = -ir; dx <= ir; dx++) {
            if (dx * dx + dy * dy <= ir * ir) {
                int q = ((dx < 0) ^ (dy < 0)) ? 1 : 0;
                blend_px(cx + dx, cy + dy, q ? COL_WHITE : COL_BMW_SKY, 245);
            }
        }
    }
}

static void draw_icon_media(int cx, int cy, int kind, uint32_t col) {
    if (kind == 0) { /* Prev |< */
        fill_rect(cx - 8, cy - 7, 2, 14, col);
        fill_tri(cx - 5, cy, cx + 6, cy - 7, cx + 6, cy + 7, col);
    } else if (kind == 1) { /* Pause || */
        fill_rect(cx - 6, cy - 7, 4, 14, col);
        fill_rect(cx + 2, cy - 7, 4, 14, col);
    } else if (kind == 2) { /* Play > */
        fill_tri(cx - 5, cy - 8, cx + 7, cy, cx - 5, cy + 8, col);
    } else { /* Next >| */
        fill_tri(cx - 6, cy - 7, cx + 5, cy, cx - 6, cy + 7, col);
        fill_rect(cx + 6, cy - 7, 2, 14, col);
    }
}

static void draw_dock_icon(int cx, int cy, int idx, uint32_t col) {
    if (idx == 0) { /* Navigation chevron */
        fill_tri(cx, cy - 10, cx - 8, cy + 8, cx, cy + 3, col);
        fill_tri(cx, cy - 10, cx + 8, cy + 8, cx, cy + 3, lerp_col(col, COL_BMW_SKY, 0.35f));
    } else if (idx == 1) { /* Sport Gauge */
        draw_aa_arc(cx, cy + 2, 11, 3, 150.0f, 390.0f, col, col, 245);
        draw_line_aa(cx, cy + 2, cx + 6, cy - 4, 2, COL_M_RED, 255);
    } else if (idx == 2) { /* Music note */
        draw_circle_aa(cx - 4, cy + 6, 3.2f, col, 245);
        draw_circle_aa(cx + 5, cy + 4, 3.2f, col, 245);
        fill_rect(cx - 2, cy - 7, 2, 13, col);
        fill_rect(cx + 7, cy - 9, 2, 13, col);
        draw_line_aa(cx - 1, cy - 7, cx + 8, cy - 9, 3, col, 245);
    } else if (idx == 3) { /* Apps 2x2 grid */
        fill_rounded_pill(cx - 9, cy - 9, 7, 7, 2, col, 245);
        fill_rounded_pill(cx + 2, cy - 9, 7, 7, 2, col, 245);
        fill_rounded_pill(cx - 9, cy + 2, 7, 7, 2, col, 245);
        fill_rounded_pill(cx + 2, cy + 2, 7, 7, 2, col, 245);
    } else if (idx == 4) { /* xDrive Car / Chassis */
        fill_rounded_pill(cx - 11, cy - 2, 22, 8, 3, col, 235);
        fill_rounded_pill(cx - 7, cy - 7, 14, 6, 3, col, 235);
        draw_circle_aa(cx - 6, cy + 6, 3.0f, 0xFF070C14, 255);
        draw_circle_aa(cx + 6, cy + 6, 3.0f, 0xFF070C14, 255);
    } else { /* System Gear */
        draw_aa_arc(cx, cy, 9, 3, 0.0f, 360.0f, col, col, 240);
        draw_circle_aa(cx, cy, 3.0f, col, 240);
        for (int a = 0; a < 4; a++) {
            float ang = a * 0.7854f;
            int dx = (int)(cosf(ang) * 10.0f), dy = (int)(sinf(ang) * 10.0f);
            draw_line_aa(cx - dx, cy - dy, cx + dx, cy + dy, 2, col, 200);
        }
    }
}

/* =========================================================================
 * BMW iDRIVE X 3D-PERSPECTIVE FULL-SCREEN NAVIGATION MAP ENGINE
 * ========================================================================= */
static inline int project_map(float wx, float wy, float wz, int *sx, int *sy) {
    float rx = (wx - map_cam_x) * map_zoom;
    float ry = (wy - map_cam_y) * map_zoom;
    float depth = 250.0f - ry * 0.66f;
    if (depth < 38.0f) return 0;
    float persp = 325.0f / depth;
    *sx = 615 + (int)(rx * persp);
    *sy = 335 + (int)((ry * 0.70f - wz) * persp);
    return 1;
}

static void draw_3d_building(float wx, float wy, float bw, float bd, float bh) {
    int x0, y0, x1, y1, x2, y2, x3, y3;
    int tx0, ty0, tx1, ty1, tx2, ty2, tx3, ty3;
    if (!project_map(wx, wy, 0.0f, &x0, &y0)) return;
    if (!project_map(wx + bw, wy, 0.0f, &x1, &y1)) return;
    if (!project_map(wx + bw, wy + bd, 0.0f, &x2, &y2)) return;
    if (!project_map(wx, wy + bd, 0.0f, &x3, &y3)) return;
    if (!project_map(wx, wy, bh, &tx0, &ty0)) return;
    if (!project_map(wx + bw, wy, bh, &tx1, &ty1)) return;
    if (!project_map(wx + bw, wy + bd, bh, &tx2, &ty2)) return;
    if (!project_map(wx, wy + bd, bh, &tx3, &ty3)) return;

    int minx = x0 < x3 ? x0 : x3, maxx = x1 > x2 ? x1 : x2;
    int miny = ty0 < ty1 ? ty0 : ty1, maxy = y2 > y3 ? y2 : y3;
    if (maxx < 0 || minx >= W || maxy < 0 || miny >= H) return;

    /* Side wall (left or right depending on perspective relative to camera cx=615) */
    if (tx0 > x0 || x3 > x0) {
        fill_quad(x0, y0, x3, y3, tx3, ty3, tx0, ty0, COL_MAP_BLD_SID);
    }
    if (x1 > tx1 || x2 > x1) {
        fill_quad(x1, y1, x2, y2, tx2, ty2, tx1, ty1, COL_MAP_BLD_SID);
    }
    /* Front south-facing wall */
    fill_quad(x3, y3, x2, y2, tx2, ty2, tx3, ty3, COL_MAP_BLD_FRT);
    /* True perspective roof face + crisp edge highlight */
    fill_quad(tx0, ty0, tx1, ty1, tx2, ty2, tx3, ty3, COL_MAP_BLD_TOP);
    draw_line_aa(tx0, ty0, tx1, ty1, 1, COL_MAP_BLD_RIM, 210);
    draw_line_aa(tx3, ty3, tx2, ty2, 1, COL_MAP_BLD_RIM, 175);
}

static void render_idrive_x_map(void) {
    /* Horizon sky-to-map gradient + Mediterranean coastline on left */
    for (int y = 0; y < H; y++) {
        float fy = (float)y / (float)H;
        uint32_t row_c = lerp_col(0xFF0A121E, COL_MAP_GROUND, fy);
        int coast_x = 408 - (int)(125.0f * sinf(fy * 2.15f + 0.45f));
        uint32_t *row = &backbuf[y * W];
        for (int x = 0; x < W; x++) {
            if (x < coast_x) {
                row[x] = lerp_col(0xFF06192B, COL_MAP_WATER, fy);
            } else if (x < coast_x + 3) {
                row[x] = 0xFF174973;
            } else {
                row[x] = row_c;
            }
        }
    }

    /* Subtle map grid streets */
    for (int gx = -360; gx <= 600; gx += 88) {
        int sx0, sy0, sx1, sy1;
        if (project_map((float)gx, -300.0f, 0.0f, &sx0, &sy0) &&
            project_map((float)gx, 250.0f, 0.0f, &sx1, &sy1)) {
            draw_line_aa(sx0, sy0, sx1, sy1, 2, COL_MAP_ROAD_SEC, 165);
        }
    }
    for (int gy = -280; gy <= 240; gy += 76) {
        int sx0, sy0, sx1, sy1;
        if (project_map(-380.0f, (float)gy, 0.0f, &sx0, &sy0) &&
            project_map(620.0f, (float)gy, 0.0f, &sx1, &sy1)) {
            draw_line_aa(sx0, sy0, sx1, sy1, 2, COL_MAP_ROAD_SEC, 165);
        }
    }

    /* Winding coastal highway + glowing active BMW navigation route */
    float prev_x = -9999.0f, prev_y = -9999.0f;
    for (int i = -18; i <= 18; i++) {
        float wy = (float)i * 18.0f;
        float wx = 44.0f + 85.0f * sinf((wy + map_cam_y) * 0.008f) + 22.0f * cosf(wy * 0.015f);
        int sx, sy;
        if (project_map(wx, wy, 0.0f, &sx, &sy)) {
            if (prev_x > -9000.0f) {
                draw_line_aa((int)prev_x, (int)prev_y, sx, sy, 10, COL_MAP_ROAD_SHD, 220);
                draw_line_aa((int)prev_x, (int)prev_y, sx, sy, 7, COL_MAP_ROAD, 240);
                if (wy <= 95.0f) {
                    draw_line_aa((int)prev_x, (int)prev_y, sx, sy, 4, COL_BMW_SKY, 245);
                }
            }
            prev_x = (float)sx;
            prev_y = (float)sy;
        }
    }

    /* 3D Extruded Blue-Slate City Blocks (far-to-near painter order) */
    for (int row = -3; row <= 3; row++) {
        float wy = (float)row * 74.0f + fmodf(map_cam_y, 74.0f);
        for (int col = -2; col <= 5; col++) {
            float wx = -36.0f + (float)col * 78.0f;
            float road_x = 44.0f + 85.0f * sinf((wy + map_cam_y) * 0.008f);
            if (fabsf(wx - road_x) < 54.0f) continue;
            float bw = 42.0f + (float)(((abs(row * 3 + col * 5)) % 3) * 8);
            float bd = 38.0f + (float)(((abs(row * 5 + col * 2)) % 3) * 7);
            float bh = 16.0f + (float)(((abs(row * 7 + col * 13)) % 6) * 8);
            draw_3d_building(wx, wy, bw, bd, bh);
        }
    }

    /* Street label pill (like "Cote d'Azur" in BMW iDrive X) */
    fill_rounded_pill(636, 98, 132, 22, 10, 0xFF091322, 215);
    draw_text_centered(702, 103, "Cote d'Azur", COL_SILVER, 12.0f);

    /* Glowing BMW Blue 3D Navigation Chevron */
    int ax = 668, ay = 418;
    draw_circle_aa(ax, ay + 2, 28.0f, COL_BMW_SKY, 36);
    draw_circle_aa(ax, ay + 2, 18.0f, COL_BMW_SKY, 55);
    fill_tri(ax, ay - 18, ax - 16, ay + 14, ax, ay + 4, COL_BMW_SKY);
    fill_tri(ax, ay - 18, ax + 16, ay + 14, ax, ay + 4, 0xFF33C3FF);
    draw_line_aa(ax - 15, ay + 13, ax, ay + 4, 2, COL_WHITE, 235);
    draw_line_aa(ax + 15, ay + 13, ax, ay + 4, 2, COL_WHITE, 235);
}

/* Sysfs & Hardware */
static int read_sysfs_str(const char *path, char *buf, size_t len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, len - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
    return 0;
}

static int read_sysfs_int(const char *path, int def_val) {
    char buf[64];
    if (read_sysfs_str(path, buf, sizeof(buf)) < 0) return def_val;
    return atoi(buf);
}

static void write_brightness(int val) {
    if (val < 20) val = 20;
    if (val > 255) val = 255;
    brightness_level = val;
    int fd = open("/sys/class/leds/lcd-backlight/brightness", O_WRONLY);
    if (fd >= 0) {
        char buf[16];
        int n = snprintf(buf, sizeof(buf), "%d", val);
        write(fd, buf, n);
        close(fd);
    }
}

static int init_fb(void) {
    const char *fb_paths[] = {"/dev/fb0", "/dev/graphics/fb0", NULL};
    for (int i = 0; fb_paths[i]; i++) {
        fb_fd = open(fb_paths[i], O_RDWR);
        if (fb_fd >= 0) break;
    }
    if (fb_fd < 0) { perror("open fb0"); return -1; }
    if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(fb_fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        perror("fb ioctl");
        return -1;
    }
    fb_size = finfo.line_length * vinfo.yres_virtual;
    if (fb_size == 0) fb_size = vinfo.xres * vinfo.yres * (vinfo.bits_per_pixel / 8);
    fb_mem = mmap(NULL, fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb_mem == MAP_FAILED) { perror("mmap fb"); return -1; }
    fprintf(stderr, "ApacheOS FB: %ux%u bpp=%u stride=%u\n",
            vinfo.xres, vinfo.yres, vinfo.bits_per_pixel, finfo.line_length);
    return 0;
}

static void init_inputs(void) {
    char path[64], name[64];
    for (int i = 0; i < 8; i++) {
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        memset(name, 0, sizeof(name));
        ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
        if (strstr(name, "mtk-tpd") || strstr(name, "gt9") || strstr(name, "touch")) {
            touch_fd = fd;
            fprintf(stderr, "ApacheOS Touch: %s (%s)\n", path, name);
        } else if (strstr(name, "mtk-kpd")) {
            kpd_fd = fd;
            fprintf(stderr, "ApacheOS Keypad: %s (%s)\n", path, name);
        } else {
            close(fd);
        }
    }
}

static void poll_inputs(void) {
    touch_just_pressed = 0;
    prev_touch_down = touch_down;
    prev_touch_x = touch_x;
    prev_touch_y = touch_y;

    struct input_event ev;
    if (touch_fd >= 0) {
        while (read(touch_fd, &ev, sizeof(ev)) == sizeof(ev)) {
            if (ev.type == EV_ABS) {
                if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X) touch_raw_x = ev.value;
                else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y) touch_raw_y = ev.value;
                else if (ev.code == ABS_MT_TRACKING_ID) {
                    if (ev.value >= 0) {
                        if (!touch_down) touch_just_pressed = 1;
                        touch_down = 1;
                    } else {
                        touch_down = 0;
                    }
                }
            } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
                if (ev.value && !touch_down) touch_just_pressed = 1;
                touch_down = ev.value;
            } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
                if (vinfo.xres == 600 && vinfo.yres == 1024) {
                    touch_x = touch_raw_y;
                    touch_y = 600 - touch_raw_x;
                } else {
                    touch_x = touch_raw_x;
                    touch_y = touch_raw_y;
                }
                if (touch_x < 0) touch_x = 0;
                if (touch_x >= W) touch_x = W - 1;
                if (touch_y < 0) touch_y = 0;
                if (touch_y >= H) touch_y = H - 1;
            }
        }
    }
    if (kpd_fd >= 0) {
        while (read(kpd_fd, &ev, sizeof(ev)) == sizeof(ev)) {
            if (ev.type == EV_KEY && ev.value == 1) {
                if (ev.code == KEY_VOLUMEUP) write_brightness(brightness_level + 35);
                if (ev.code == KEY_VOLUMEDOWN) write_brightness(brightness_level - 35);
            }
        }
    }
}

static int hit_box(int x, int y, int w, int h) {
    return touch_just_pressed && touch_x >= x && touch_x <= (x + w) && touch_y >= y && touch_y <= (y + h);
}

static int drag_box(int x, int y, int w, int h) {
    return touch_down && touch_x >= x && touch_x <= (x + w) && touch_y >= y && touch_y <= (y + h);
}

static void present_fb(void) {
    if (!fb_mem) return;
    int portrait_hw = (vinfo.xres == 600 && vinfo.yres == 1024);
    int swap_rb = (vinfo.red.offset == 0 && vinfo.blue.offset == 16);
    uint32_t y_off = 0;
    if (vinfo.yres_virtual >= vinfo.yres * 2) {
        fb_page = 1 - fb_page;
        y_off = fb_page * vinfo.yres;
    }

    if (vinfo.bits_per_pixel == 32) {
        uint32_t stride32 = finfo.line_length / 4;
        uint32_t *dst = (uint32_t *)fb_mem + y_off * stride32;
        if (portrait_hw) {
            if (swap_rb) {
                for (int ly = 0; ly < H; ly++) {
                    int px = 599 - ly;
                    uint32_t *src_row = &backbuf[ly * W];
                    for (int lx = 0; lx < W; lx++) {
                        uint32_t c = src_row[lx];
                        dst[lx * stride32 + px] = (c & 0xFF00FF00u) | ((c & 0xFFu) << 16) | ((c >> 16) & 0xFFu);
                    }
                }
            } else {
                for (int ly = 0; ly < H; ly++) {
                    int px = 599 - ly;
                    uint32_t *src_row = &backbuf[ly * W];
                    for (int lx = 0; lx < W; lx++) dst[lx * stride32 + px] = src_row[lx];
                }
            }
        } else {
            for (int ly = 0; ly < H && ly < (int)vinfo.yres; ly++) {
                memcpy(&dst[ly * stride32], &backbuf[ly * W], W * 4);
            }
        }
    }
    vinfo.yoffset = y_off;
    vinfo.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
    if (ioctl(fb_fd, FBIOPAN_DISPLAY, &vinfo) < 0) {
        ioctl(fb_fd, FBIOPUT_VSCREENINFO, &vinfo);
    }
}

/* BMW Panoramic Vision Top Strip + Top-Right Status Pill */
static void draw_top_status(int bat_pct, float temp_c) {
    /* Full-width BMW Panoramic Vision Glass Header */
    fill_rect_alpha(0, 0, W, 38, 0xFF050912, 232);
    fill_rect(0, 38, W, 1, 0xFF1A3152);
    /* Subtle M-tricolor accent on top edge */
    fill_rect(0, 0, 341, 2, COL_BMW_SKY);
    fill_rect(341, 0, 342, 2, COL_BMW_BLUE);
    fill_rect(683, 0, 341, 2, COL_M_RED);

    /* Left: xDrive badge & mode */
    draw_text_sz(20, 10, "xDrive", COL_BMW_SKY, 15.0f);
    draw_text_sz(82, 11, mode_names[ride_mode], mode_colors[ride_mode], 15.0f);

    /* Center: BMW Roundel + Mini Now Playing */
    draw_bmw_roundel(402, 19, 13);
    fill_rounded_pill(428, 7, 196, 24, 12, 0xFF0D1B30, 210);
    draw_circle_aa(442, 19, 4.0f, COL_GREEN, 255);
    draw_text_sz(454, 11, tracks[media_track], COL_WHITE, 12.0f);

    /* Right: Eco/Power bar, temp, battery, clock */
    fill_grad_h(660, 22, 68, 4, COL_GREEN, COL_AMBER);
    fill_grad_h(728, 22, 42, 4, COL_AMBER, COL_BMW_SKY);
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char s[64];
    snprintf(s, sizeof(s), "%.0fC   BAT %d%%   %02d:%02d",
             temp_c, bat_pct, tm ? tm->tm_hour : 10, tm ? tm->tm_min : 59);
    draw_text_sz(786, 11, s, COL_WHITE, 15.0f);
}

/* Bottom Floating iDrive X Climate & Media Dock Bar (matches photo) */
static void draw_bottom_dock(void) {
    for (int y = 518; y < H; y++) {
        uint8_t a = (uint8_t)(175 + ((y - 518) * 78) / (H - 518));
        fill_rect_alpha(0, y, W, 1, 0xFF04070E, a);
    }
    fill_rect(0, 518, W, 1, 0xFF192B45);

    /* Left: Climate Control (- 21.0° +) with BMW blue-to-red gradient bar */
    draw_text_sz(46, 540, "-", COL_SILVER, 24.0f);
    char tstr[16];
    snprintf(tstr, sizeof(tstr), "%.1f", climate_temp);
    draw_text_centered(138, 542, tstr, COL_WHITE, 18.0f);
    draw_text_sz(216, 540, "+", COL_SILVER, 24.0f);
    fill_grad_h(66, 578, 148, 3, COL_BMW_SKY, COL_M_RED);
    if (hit_box(34, 524, 52, 62)) { climate_temp -= 0.5f; if (climate_temp < 16.0f) climate_temp = 16.0f; }
    if (hit_box(198, 524, 52, 62)) { climate_temp += 0.5f; if (climate_temp > 28.0f) climate_temp = 28.0f; }

    /* Center: 6 Anti-Aliased Vector iDrive X Icons */
    int start_x = 308;
    for (int i = 0; i < 6; i++) {
        int ix = start_x + i * 70;
        int iy = 528;
        int active = (current_view == i);
        if (active) {
            fill_rounded_pill(ix, iy, 56, 48, 14, COL_BMW_SKY, 50);
            fill_rect(ix + 14, iy + 46, 28, 3, COL_BMW_SKY);
        }
        draw_dock_icon(ix + 28, iy + 22, i, active ? COL_WHITE : COL_SILVER);
        if (hit_box(ix - 4, iy - 4, 64, 58)) current_view = i;
    }

    /* Right: Brightness / Mode Control (- 84% +) with blue-to-red gradient bar */
    draw_text_sz(766, 540, "-", COL_SILVER, 24.0f);
    char bstr[16];
    snprintf(bstr, sizeof(bstr), "%d%%", (brightness_level * 100) / 255);
    draw_text_centered(862, 542, bstr, COL_WHITE, 18.0f);
    draw_text_sz(944, 540, "+", COL_SILVER, 24.0f);
    fill_grad_h(788, 578, 148, 3, COL_BMW_SKY, COL_M_RED);
    if (hit_box(756, 524, 52, 62)) write_brightness(brightness_level - 35);
    if (hit_box(926, 524, 52, 62)) write_brightness(brightness_level + 35);
}

/* HOME VIEW: Full-screen 3D Map + Left Frosted Floating Cards */
static void render_home(int bat_pct, unsigned long free_mb, unsigned long total_mb) {
    if (touch_down && prev_touch_down && touch_x > 400 && touch_y < 515 && touch_y > 40) {
        map_cruise = 0;
        map_cam_x -= (float)(touch_x - prev_touch_x) * 0.8f;
        map_cam_y -= (float)(touch_y - prev_touch_y) * 0.8f;
    }

    /* Map zoom +/- & NAV floating buttons on right edge */
    draw_frosted_card(954, 154, 48, 48, 12, 0xFF101C30, 0xFF0A1220, 195, COL_CARD_BORDER, 0);
    draw_text_centered(978, 165, "+", COL_WHITE, 24.0f);
    if (hit_box(954, 154, 48, 48)) { map_zoom += 0.18f; if (map_zoom > 1.8f) map_zoom = 1.8f; }

    draw_frosted_card(954, 212, 48, 48, 12, 0xFF101C30, 0xFF0A1220, 195, COL_CARD_BORDER, 0);
    draw_text_centered(978, 223, "-", COL_WHITE, 24.0f);
    if (hit_box(954, 212, 48, 48)) { map_zoom -= 0.18f; if (map_zoom < 0.6f) map_zoom = 0.6f; }

    draw_frosted_card(954, 270, 48, 48, 12, 0xFF101C30, 0xFF0A1220, 195, map_cruise ? COL_BMW_SKY : COL_CARD_BORDER, 0);
    draw_text_centered(978, 287, "NAV", map_cruise ? COL_BMW_SKY : COL_MUTED, 12.0f);
    if (hit_box(954, 270, 48, 48)) map_cruise = !map_cruise;

    /* Floating Card 1 (Top-Left): Luminous BMW Azure xDrive / Navigation Assist Card */
    draw_frosted_card(44, 68, 344, 156, 18, 0xFF0F3366, 0xFF091B3A, 200, COL_BMW_SKY, 1);
    draw_text_sz(68, 82, "BMW xDrive  |  NAV ASSIST", COL_CYAN, 12.0f);
    float spd = map_cruise ? (42.0f + 24.0f * sinf(anim_phase * 0.8f)) : 0.0f;
    char sp_str[16];
    snprintf(sp_str, sizeof(sp_str), "%d", (int)spd);
    draw_text_sz(68, 102, sp_str, COL_WHITE, 64.0f);
    draw_text_sz(162, 138, "km/h", COL_SILVER, 18.0f);
    draw_text_sz(68, 174, "350m  Turn Right onto Cote d'Azur", COL_WHITE, 15.0f);

    unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
    char st_str[64];
    snprintf(st_str, sizeof(st_str), "AWD 40:60  |  BAT %d%%  |  %luM RAM", bat_pct, used_mb);
    draw_text_sz(68, 198, st_str, COL_SILVER, 12.0f);
    if (hit_box(44, 68, 344, 156)) current_view = VIEW_SPORT;

    /* Floating Card 2 (Bottom-Left): Spotify Frosted Glass Card (matches photo) */
    draw_frosted_card(44, 240, 344, 178, 18, 0xFF0D2347, 0xFF08142B, 210, COL_BMW_BLUE, 1);
    draw_circle_aa(74, 265, 6.0f, COL_GREEN, 255);
    draw_text_sz(88, 257, "Spotify", COL_SILVER, 15.0f);
    draw_text_sz(68, 288, tracks[media_track], COL_WHITE, 24.0f);
    draw_text_sz(68, 320, artists[media_track], COL_SILVER, 15.0f);

    /* Warm Golden-Amber Procedural Album Art on Right */
    draw_frosted_card(282, 258, 86, 86, 12, 0xFFE3A857, 0xFF4A2E1B, 245, COL_CARD_BORDER, 0);
    draw_circle_aa(325, 301, 24.0f, 0xFF1A120E, 190);
    draw_circle_aa(325, 301, 8.0f, 0xFFE3A857, 230);

    /* Crisp Vector Media Controls */
    draw_icon_media(102, 376, 0, COL_WHITE);
    draw_icon_media(162, 376, media_playing ? 1 : 2, COL_WHITE);
    draw_icon_media(222, 376, 3, COL_WHITE);
    fill_rect(68, 404, 296, 3, 0xFF1B2E4D);
    fill_rect(68, 404, (int)(296 * media_progress), 3, COL_BMW_SKY);

    if (hit_box(68, 354, 64, 46)) { media_track = (media_track + 3) % 4; media_progress = 0.0f; }
    if (hit_box(132, 354, 60, 46)) media_playing = !media_playing;
    if (hit_box(192, 354, 64, 46)) { media_track = (media_track + 1) % 4; media_progress = 0.0f; }

    /* Wireless Android Auto / Google Maps Quick-Connect Pill */
    draw_frosted_card(44, 434, 344, 50, 14, 0xFF0E2547, 0xFF08162E, 210, COL_CARD_BORDER, 0);
    draw_circle_aa(68, 459, 5.0f, COL_BMW_SKY, 255);
    draw_text_sz(82, 450, "Google Maps  •  Android Auto Ready", COL_WHITE, 15.0f);
    if (hit_box(44, 434, 344, 50)) current_view = VIEW_APPS;
}

/* SPORT VIEW: Dual-Pod M-Sport / xDrive Cluster */
static void render_sport(float temp_c) {
    draw_frosted_card(44, 58, 936, 446, 24, 0xFF0B1426, 0xFF070D19, 225, COL_CARD_BORDER, 0);
    draw_text_sz(76, 78, "BMW xDRIVE  |  M-SPORT TELEMETRY", COL_M_RED, 18.0f);

    float spd = map_cruise ? (42.0f + 78.0f * (0.5f + 0.5f * sinf(anim_phase * 0.9f))) : 0.0f;
    float rpm = map_cruise ? (1.8f + 6.2f * (0.5f + 0.5f * sinf(anim_phase * 1.1f))) : 0.8f;

    int lx = 266, ly = 264;
    draw_aa_arc(lx, ly, 134, 18, 135.0f, 405.0f, 0xFF1B263B, 0xFF1B263B, 255);
    draw_aa_arc(lx, ly, 134, 18, 135.0f, 135.0f + (spd / 200.0f) * 270.0f, COL_BMW_SKY, COL_CYAN, 255);
    char sb[16]; snprintf(sb, sizeof(sb), "%d", (int)spd);
    draw_text_centered(lx, ly - 38, sb, COL_WHITE, 64.0f);
    draw_text_centered(lx, ly + 36, "KM/H", COL_SILVER, 15.0f);

    int rx = 758, ry = 264;
    draw_aa_arc(rx, ry, 134, 18, 135.0f, 405.0f, 0xFF1B263B, 0xFF1B263B, 255);
    draw_aa_arc(rx, ry, 134, 18, 135.0f, 135.0f + (rpm / 8.0f) * 270.0f, COL_BMW_BLUE, rpm > 6.5f ? COL_M_RED : COL_AMBER, 255);
    char rb[16]; snprintf(rb, sizeof(rb), "%.1f", rpm);
    draw_text_centered(rx, ry - 38, rb, COL_WHITE, 64.0f);
    draw_text_centered(rx, ry + 36, "x1000 RPM", COL_SILVER, 15.0f);

    int gear = 1 + (int)(spd / 26.0f); if (gear > 8) gear = 8;
    char gb[8]; snprintf(gb, sizeof(gb), "D%d", map_cruise ? gear : 0);
    draw_frosted_card(452, 160, 120, 134, 18, 0xFF122342, 0xFF0A1428, 220, mode_colors[ride_mode], 1);
    draw_text_centered(512, 174, "xDRIVE", COL_SILVER, 15.0f);
    draw_text_centered(512, 206, map_cruise ? gb : "P", COL_WHITE, 34.0f);

    int secs = lap_ms / 1000;
    char lstr[64]; snprintf(lstr, sizeof(lstr), "LAP %02d:%02d.%02d   TEMP %.1fC", secs / 60, secs % 60, (lap_ms % 1000) / 10, temp_c);
    draw_text_sz(80, 444, lstr, COL_WHITE, 24.0f);
    draw_frosted_card(650, 430, 140, 50, 14, 0xFF132647, 0xFF0B162B, 220, lap_running ? COL_M_RED : COL_GREEN, 0);
    draw_text_centered(720, 446, lap_running ? "STOP" : "START LAP", COL_WHITE, 15.0f);
    if (hit_box(650, 430, 140, 50)) lap_running = !lap_running;
    draw_frosted_card(810, 430, 130, 50, 14, 0xFF132647, 0xFF0B162B, 220, COL_CARD_BORDER, 0);
    draw_text_centered(875, 446, "RESET", COL_SILVER, 15.0f);
    if (hit_box(810, 430, 130, 50)) { lap_running = 0; lap_ms = 0; }
}

/* MEDIA VIEW */
static void render_media(void) {
    draw_frosted_card(44, 58, 936, 446, 24, 0xFF0B1426, 0xFF070D19, 225, COL_CARD_BORDER, 0);
    draw_text_sz(80, 82, "BMW CONNECTED MEDIA", COL_BMW_SKY, 18.0f);
    draw_frosted_card(90, 136, 240, 240, 22, 0xFFE3A857, 0xFF4A2E1B, 245, COL_BMW_BLUE, 0);
    draw_circle_aa(210, 256, 68.0f, 0xFF1A120E, 190);
    draw_circle_aa(210, 256, 20.0f, 0xFFE3A857, 230);
    draw_text_sz(372, 148, tracks[media_track], COL_WHITE, 34.0f);
    draw_text_sz(372, 196, artists[media_track], COL_SILVER, 18.0f);
    for (int b = 0; b < 24; b++) {
        int bh = media_playing ? (12 + (int)(58.0f * fabsf(sinf(anim_phase * 3.4f + b * 0.55f)))) : 10;
        fill_rect(372 + b * 23, 314 - bh, 14, bh, b > 18 ? COL_M_RED : COL_BMW_SKY);
    }
    fill_rect(372, 340, 540, 8, 0xFF1D2940);
    fill_rect(372, 340, (int)(540 * media_progress), 8, COL_BMW_SKY);
    draw_frosted_card(372, 378, 160, 64, 16, 0xFF142442, 0xFF0B162A, 220, COL_CARD_BORDER, 0);
    draw_text_centered(452, 400, "PREV", COL_WHITE, 18.0f);
    if (hit_box(372, 378, 160, 64)) { media_track = (media_track + 3) % 4; media_progress = 0.0f; }
    draw_frosted_card(558, 378, 172, 64, 16, 0xFF0E387A, 0xFF08214A, 225, COL_BMW_SKY, 1);
    draw_text_centered(644, 400, media_playing ? "PAUSE" : "PLAY", COL_WHITE, 18.0f);
    if (hit_box(558, 378, 172, 64)) media_playing = !media_playing;
    draw_frosted_card(754, 378, 158, 64, 16, 0xFF142442, 0xFF0B162A, 220, COL_CARD_BORDER, 0);
    draw_text_centered(833, 400, "NEXT", COL_WHITE, 18.0f);
    if (hit_box(754, 378, 158, 64)) { media_track = (media_track + 1) % 4; media_progress = 0.0f; }
}

/* APPS LAUNCHER OVERLAY */
static void render_apps(void) {
    draw_frosted_card(80, 62, 864, 438, 24, 0xFF0C172B, 0xFF070E1B, 232, COL_BMW_BLUE, 1);
    draw_text_sz(116, 86, "BMW iDRIVE X APPLICATIONS", COL_WHITE, 24.0f);
    const char *app_names[6] = {"Google Maps (AA)", "xDrive Gauges", "Spotify Media", "Vehicle Status", "System Setup", "Cruise Demo"};
    const int targets[6] = {VIEW_HOME, VIEW_SPORT, VIEW_MEDIA, VIEW_VEHICLE, VIEW_SYSTEM, -1};
    for (int i = 0; i < 6; i++) {
        int col = i % 3, row = i / 3;
        int ax = 122 + col * 268, ay = 144 + row * 164;
        draw_frosted_card(ax, ay, 240, 140, 18, 0xFF142A4F, 0xFF0B1933, 225, COL_BMW_SKY, 1);
        draw_text_centered(ax + 120, ay + 58, app_names[i], COL_WHITE, 18.0f);
        if (hit_box(ax, ay, 240, 140)) {
            if (targets[i] >= 0) current_view = targets[i];
            else { map_cruise = !map_cruise; current_view = VIEW_HOME; }
        }
    }
}

/* VEHICLE TELEMETRY VIEW */
static void render_vehicle(int bat_pct, int volt_mv, int curr_ma, float temp_c,
                           long uptime_s, unsigned long free_mb, unsigned long total_mb) {
    draw_frosted_card(44, 58, 936, 446, 24, 0xFF0B1426, 0xFF070D19, 225, COL_CARD_BORDER, 0);
    draw_text_sz(80, 82, "BMW xDRIVE  |  VEHICLE & KERNEL DIAGNOSTICS", COL_BMW_SKY, 18.0f);
    char b[128];
    unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
    snprintf(b, sizeof(b), "BATTERY:  %d%%  |  %d mV  |  %d mA  |  %.1f C", bat_pct, volt_mv, curr_ma, temp_c);
    draw_text_sz(80, 140, b, COL_GREEN, 24.0f);
    snprintf(b, sizeof(b), "RAM USED: %lu MB / %lu MB   (Headless Linux 4.4.146+ ARMv7)", used_mb, total_mb);
    draw_text_sz(80, 192, b, COL_WHITE, 18.0f);
    snprintf(b, sizeof(b), "KERNEL:   4.4.146+ armv7l   |   UPTIME: %ld sec", uptime_s);
    draw_text_sz(80, 238, b, COL_SILVER, 18.0f);
    snprintf(b, sizeof(b), "DISPLAY:  1024x600 RGBA_8888 Double-Buffered (mtkfb)");
    draw_text_sz(80, 284, b, COL_SILVER, 18.0f);
    snprintf(b, sizeof(b), "INPUTS:   %s   |   %s", touch_fd >= 0 ? "gt9xx Touch" : "No Touch", kpd_fd >= 0 ? "mtk-kpd Keys" : "No Keys");
    draw_text_sz(80, 330, b, COL_CYAN, 18.0f);
    snprintf(b, sizeof(b), "WIRELESS: Wi-Fi AP + Bluetooth Android Auto Ready");
    draw_text_sz(80, 376, b, COL_SILVER, 18.0f);
    snprintf(b, sizeof(b), "AUDIO:    mt-snd-card (/dev/snd/pcmC0D0p)");
    draw_text_sz(80, 422, b, COL_AMBER, 18.0f);
}

/* SYSTEM SETTINGS VIEW */
static void render_system(void) {
    draw_frosted_card(44, 58, 936, 446, 24, 0xFF0B1426, 0xFF070D19, 225, COL_CARD_BORDER, 0);
    draw_text_sz(80, 82, "iDRIVE X SYSTEM SETTINGS", COL_BMW_SKY, 18.0f);
    char bbuf[64]; snprintf(bbuf, sizeof(bbuf), "DISPLAY BRIGHTNESS: %d%%", (brightness_level * 100) / 255);
    draw_text_sz(80, 134, bbuf, COL_WHITE, 18.0f);
    int sx = 80, sy = 172, sw = 864, sh = 44;
    draw_frosted_card(sx, sy, sw, sh, 12, 0xFF0F192B, 0xFF09101C, 220, COL_CARD_BORDER, 0);
    int fill = ((brightness_level - 20) * (sw - 8)) / (255 - 20); if (fill < 16) fill = 16;
    fill_rounded_pill(sx + 4, sy + 4, fill, sh - 8, 10, COL_BMW_SKY, 230);
    if (drag_box(sx, sy - 12, sw, sh + 24)) write_brightness(20 + ((touch_x - sx) * (255 - 20)) / sw);

    draw_text_sz(80, 246, "xDRIVE DRIVING MODE", COL_SILVER, 15.0f);
    for (int m = 0; m < 4; m++) {
        int mx = 80 + m * 220, my = 276;
        int active = (ride_mode == m);
        draw_frosted_card(mx, my, 204, 68, 16, 0xFF132442, 0xFF0B162A, 220, active ? mode_colors[m] : COL_CARD_BORDER, active);
        draw_text_centered(mx + 102, my + 24, mode_names[m], active ? mode_colors[m] : COL_SILVER, 18.0f);
        if (hit_box(mx, my, 204, 68)) ride_mode = m;
    }

    draw_frosted_card(80, 388, 260, 74, 16, 0xFF10316B, 0xFF0A1D42, 230, COL_BMW_SKY, 0);
    draw_text_centered(210, 415, "REBOOT SYSTEM", COL_WHITE, 18.0f);
    if (hit_box(80, 388, 260, 74)) { sync(); reboot(RB_AUTOBOOT); }

    draw_frosted_card(364, 388, 260, 74, 16, 0xFF5A0B12, 0xFF33060A, 230, COL_M_RED, 0);
    draw_text_centered(494, 415, "POWER OFF", COL_WHITE, 18.0f);
    if (hit_box(364, 388, 260, 74)) { sync(); reboot(RB_POWER_OFF); }
}

int main(void) {
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    if (init_fb() < 0) return 1;
    init_inputs();
    init_font();
    write_brightness(215);

    while (running) {
        poll_inputs();
        anim_phase += 0.033f;
        if (map_cruise) map_cam_y -= 1.4f;
        if (media_playing) {
            media_progress += 0.0015f;
            if (media_progress > 1.0f) { media_progress = 0.0f; media_track = (media_track + 1) % 4; }
        }
        if (lap_running) lap_ms += 33;

        int bat_pct = read_sysfs_int("/sys/class/power_supply/battery/capacity", 0);
        int volt_uv = read_sysfs_int("/sys/class/power_supply/battery/voltage_now", 0);
        int curr_ua = read_sysfs_int("/sys/class/power_supply/battery/current_now", 0);
        int temp_d = read_sysfs_int("/sys/class/power_supply/battery/temp", 300);

        struct sysinfo si;
        sysinfo(&si);
        unsigned long total_mb = (si.totalram * si.mem_unit) / (1024 * 1024);
        unsigned long free_mb = ((si.freeram + si.bufferram) * si.mem_unit) / (1024 * 1024);

        render_idrive_x_map();
        draw_top_status(bat_pct, temp_d / 10.0f);

        if (current_view == VIEW_HOME) render_home(bat_pct, free_mb, total_mb);
        else if (current_view == VIEW_SPORT) render_sport(temp_d / 10.0f);
        else if (current_view == VIEW_MEDIA) render_media();
        else if (current_view == VIEW_APPS) render_apps();
        else if (current_view == VIEW_VEHICLE) render_vehicle(bat_pct, volt_uv / 1000, curr_ua / 1000, temp_d / 10.0f, si.uptime, free_mb, total_mb);
        else render_system();

        draw_bottom_dock();
        present_fb();
        usleep(33000);
    }

    if (fb_mem && fb_mem != MAP_FAILED) munmap(fb_mem, fb_size);
    if (fb_fd >= 0) close(fb_fd);
    return 0;
}

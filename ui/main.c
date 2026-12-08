/*
 * ApacheOS - BMW Panoramic iDrive X Infotainment UI
 * Target: Lenovo Tab M7 LTE (TB-7305X) - 600x1024 portrait fb0 -> 1024x600 landscape
 * Pure Linux Framebuffer (/dev/fb0) + Evdev (/dev/input/event3) + stb_truetype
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

/* BMW iDrive X Color Palette (ARGB32; auto-converted to RGBA_8888 in present_fb) */
#define COL_MAP_GROUND   0xFF131D2B
#define COL_MAP_WATER    0xFF0A2438
#define COL_MAP_PARK     0xFF102833
#define COL_MAP_ROAD     0xFFB4C3D4
#define COL_MAP_ROAD_SEC 0xFF475B73
#define COL_MAP_BLD_TOP  0xFF285585
#define COL_MAP_BLD_FRT  0xFF163252
#define COL_MAP_BLD_SID  0xFF0F233B
#define COL_BMW_SKY      0xFF00A8FF
#define COL_BMW_BLUE     0xFF005CE6
#define COL_M_RED        0xFFE21B22
#define COL_WHITE        0xFFF5F8FF
#define COL_SILVER       0xFFB0BCD0
#define COL_MUTED        0xFF6B7994
#define COL_GREEN        0xFF1ED760
#define COL_AMBER        0xFFFFA514
#define COL_CYAN         0xFF33E1FF
#define COL_CARD_BORDER  0xFF24436E

static volatile int running = 1;
static uint32_t backbuf[W * H];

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

enum { MODE_RAIN = 0, MODE_ROAD = 1, MODE_DYNAMIC = 2, MODE_RACE = 3 };
static int ride_mode = MODE_DYNAMIC;
static const char *mode_names[4] = {"RAIN", "ROAD", "DYNAMIC", "RACE"};
static const uint32_t mode_colors[4] = {COL_CYAN, COL_BMW_SKY, COL_AMBER, COL_M_RED};

/* Map camera & cruise state */
static float map_cam_x = 0.0f;
static float map_cam_y = 0.0f;
static float map_zoom = 1.0f;
static int map_cruise = 1;
static float anim_phase = 0.0f;

/* Media state */
static int media_playing = 1;
static int media_track = 0;
static float media_progress = 0.36f;
static const char *tracks[4] = {
    "Easy On Me",
    "Midnight Autobahn",
    "M-Power Horizon",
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
static const float font_sizes[NUM_FONT_SIZES] = {13.0f, 15.0f, 18.0f, 24.0f, 34.0f, 68.0f};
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

static void draw_line_aa(int x0, int y0, int x1, int y1, int thickness, uint32_t col, uint8_t alpha) {
    int steps = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
    if (steps == 0) return;
    int r = thickness / 2;
    for (int i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        int px = x0 + (int)((x1 - x0) * t);
        int py = y0 + (int)((y1 - y0) * t);
        for (int dy = -r; dy <= r; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                blend_px(px + dx, py + dy, col, alpha);
            }
        }
    }
}

/* Translucent Frosted Glass Card with BMW Azure Internal Glow */
static void draw_frosted_card(int x, int y, int w, int h, int r,
                              uint32_t tint_top, uint32_t tint_bot,
                              uint8_t bg_alpha, uint32_t border_col, int azure_glow) {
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
                    blend_px(xx, yy, border_col, (uint8_t)(a * 230.0f));
                    continue;
                }
            } else if (yy == y || yy == y + h - 1 || xx == x || xx == x + w - 1) {
                blend_px(xx, yy, yy == y ? COL_BMW_SKY : border_col, yy == y ? 160 : 210);
                continue;
            }

            uint32_t c = tint;
            if (azure_glow) {
                float gx = (float)(xx - (x + w * 0.42f)) / (w * 0.55f);
                float gy = (float)(yy - (y + h * 0.48f)) / (h * 0.65f);
                float g2 = gx * gx + gy * gy;
                if (g2 < 1.0f) {
                    c = lerp_col(c, 0xFF1982DB, (1.0f - g2) * (1.0f - g2) * 0.58f);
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

/* =========================================================================
 * BMW iDRIVE X 3D-PERSPECTIVE FULL-SCREEN NAVIGATION MAP ENGINE
 * ========================================================================= */
static inline int project_map(float wx, float wy, float wz, int *sx, int *sy) {
    float rx = (wx - map_cam_x) * map_zoom;
    float ry = (wy - map_cam_y) * map_zoom;
    float depth = 260.0f - ry * 0.65f;
    if (depth < 40.0f) return 0;
    float persp = 320.0f / depth;
    *sx = 610 + (int)(rx * persp);
    *sy = 330 + (int)((ry * 0.72f - wz) * persp);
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

    /* Quick bounds reject */
    int minx = x0 < x3 ? x0 : x3, maxx = x1 > x2 ? x1 : x2;
    int miny = ty0 < ty1 ? ty0 : ty1, maxy = y2 > y3 ? y2 : y3;
    if (maxx < 0 || minx >= W || maxy < 0 || miny >= H) return;

    /* Front face (south edge y2..y3 -> ty2..ty3) */
    int fx0 = tx3 < x3 ? tx3 : x3;
    int fx1 = tx2 > x2 ? tx2 : x2;
    int fy_top = (ty3 + ty2) / 2;
    int fy_bot = (y3 + y2) / 2;
    if (fy_bot > fy_top && fx1 > fx0) {
        fill_rect(fx0, fy_top, fx1 - fx0, fy_bot - fy_top, COL_MAP_BLD_FRT);
    }
    /* Side wall */
    if (x2 > x1) {
        fill_rect(x1, ty1, x2 - x1 + 2, y2 - ty1, COL_MAP_BLD_SID);
    }
    /* Roof face (trapezoid approx) */
    int rx_l = (tx0 + tx3) / 2;
    int rx_r = (tx1 + tx2) / 2;
    if (ty3 > ty0 && rx_r > rx_l) {
        fill_rect(rx_l, ty0, rx_r - rx_l, ty3 - ty0, COL_MAP_BLD_TOP);
        fill_rect(rx_l, ty0, rx_r - rx_l, 1, 0xFF3A73AD);
    }
}

static void render_idrive_x_map(void) {
    /* Horizon sky-to-map gradient + ocean/coastline on left */
    for (int y = 0; y < H; y++) {
        float fy = (float)y / (float)H;
        uint32_t row_c = lerp_col(0xFF0A121E, COL_MAP_GROUND, fy);
        int coast_x = 395 - (int)(120.0f * sinf(fy * 2.1f + 0.4f));
        uint32_t *row = &backbuf[y * W];
        for (int x = 0; x < W; x++) {
            if (x < coast_x) {
                row[x] = lerp_col(0xFF071A2B, COL_MAP_WATER, fy);
            } else {
                row[x] = row_c;
            }
        }
    }

    /* Subtle map grid streets */
    for (int gx = -400; gx <= 600; gx += 90) {
        int sx0, sy0, sx1, sy1;
        if (project_map((float)gx, -320.0f, 0.0f, &sx0, &sy0) &&
            project_map((float)gx, 260.0f, 0.0f, &sx1, &sy1)) {
            draw_line_aa(sx0, sy0, sx1, sy1, 2, COL_MAP_ROAD_SEC, 180);
        }
    }
    for (int gy = -300; gy <= 240; gy += 80) {
        int sx0, sy0, sx1, sy1;
        if (project_map(-420.0f, (float)gy, 0.0f, &sx0, &sy0) &&
            project_map(620.0f, (float)gy, 0.0f, &sx1, &sy1)) {
            draw_line_aa(sx0, sy0, sx1, sy1, 2, COL_MAP_ROAD_SEC, 180);
        }
    }

    /* Winding main arterial highway + glowing active BMW navigation route */
    float prev_x = -9999.0f, prev_y = -9999.0f;
    for (int i = -18; i <= 18; i++) {
        float wy = (float)i * 18.0f;
        float wx = 40.0f + 85.0f * sinf((wy + map_cam_y) * 0.008f) + 25.0f * cosf(wy * 0.015f);
        int sx, sy;
        if (project_map(wx, wy, 0.0f, &sx, &sy)) {
            if (prev_x > -9000.0f) {
                draw_line_aa((int)prev_x, (int)prev_y, sx, sy, 8, COL_MAP_ROAD, 235);
                if (wy <= 95.0f) {
                    draw_line_aa((int)prev_x, (int)prev_y, sx, sy, 4, COL_BMW_SKY, 240);
                }
            }
            prev_x = (float)sx;
            prev_y = (float)sy;
        }
    }

    /* 3D Extruded Blue-Slate City Blocks (sorted far-to-near) */
    for (int row = -3; row <= 3; row++) {
        float wy = (float)row * 75.0f + fmodf(map_cam_y, 75.0f);
        for (int col = -2; col <= 5; col++) {
            float wx = -40.0f + (float)col * 82.0f;
            /* Leave highway corridor clear */
            float road_x = 40.0f + 85.0f * sinf((wy + map_cam_y) * 0.008f);
            if (fabsf(wx - road_x) < 55.0f) continue;
            float bh = 18.0f + (float)(((abs(row * 7 + col * 13)) % 5) * 9);
            draw_3d_building(wx, wy, 48.0f, 44.0f, bh);
        }
    }

    /* Street label pill (like "Cote d'Azur" in BMW iDrive X) */
    fill_rounded_pill(636, 98, 128, 22, 8, 0xFF0A1422, 210);
    draw_text_centered(700, 102, "NH-48 COASTAL", COL_SILVER, 13.0f);

    /* Glowing BMW Blue 3D Navigation Arrow */
    int ax = 668, ay = 418;
    fill_rounded_pill(ax - 28, ay - 22, 56, 48, 24, COL_BMW_SKY, 48);
    draw_line_aa(ax, ay - 18, ax - 16, ay + 14, 5, COL_BMW_SKY, 255);
    draw_line_aa(ax, ay - 18, ax + 16, ay + 14, 5, COL_BMW_SKY, 255);
    draw_line_aa(ax - 14, ay + 12, ax, ay + 4, 4, COL_WHITE, 255);
    draw_line_aa(ax + 14, ay + 12, ax, ay + 4, 4, COL_WHITE, 255);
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

/* Top-Right Floating BMW iDrive X Status Pill */
static void draw_top_status(int bat_pct, float temp_c) {
    /* Subtle top M-tricolor hairline */
    fill_rect(0, 0, 341, 3, COL_BMW_SKY);
    fill_rect(341, 0, 342, 3, COL_BMW_BLUE);
    fill_rect(683, 0, 341, 3, COL_M_RED);

    fill_rounded_pill(646, 12, 362, 32, 16, 0xFF070C16, 185);
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char s[64];
    snprintf(s, sizeof(s), "%.0fC   USB   BAT %d%%   %02d:%02d",
             temp_c, bat_pct, tm ? tm->tm_hour : 10, tm ? tm->tm_min : 59);
    draw_text_centered(827, 20, s, COL_WHITE, 15.0f);
}

/* Bottom Floating iDrive X Dock Bar (matches photo) */
static void draw_bottom_dock(void) {
    /* Bottom gradient fade */
    for (int y = 504; y < H; y++) {
        uint8_t a = (uint8_t)(165 + ((y - 504) * 85) / (H - 504));
        fill_rect_alpha(0, y, W, 1, 0xFF050810, a);
    }

    /* Left: Ride Mode Control (- DYNAMIC +) with blue-to-red bar */
    draw_text_sz(44, 536, "-", COL_SILVER, 24.0f);
    draw_text_centered(140, 539, mode_names[ride_mode], mode_colors[ride_mode], 18.0f);
    draw_text_sz(222, 536, "+", COL_SILVER, 24.0f);
    fill_rect(72, 574, 70, 3, COL_BMW_SKY);
    fill_rect(142, 574, 70, 3, COL_M_RED);
    if (hit_box(34, 524, 50, 54)) ride_mode = (ride_mode + 3) % 4;
    if (hit_box(204, 524, 50, 54)) ride_mode = (ride_mode + 1) % 4;

    /* Center: 6 iDrive X Icons */
    const char *icons[6] = {"MAP", "SPT", "MED", "APP", "BIK", "SYS"};
    int start_x = 308;
    for (int i = 0; i < 6; i++) {
        int ix = start_x + i * 70;
        int iy = 524;
        int active = (current_view == i);
        if (active) {
            fill_rounded_pill(ix, iy, 56, 48, 14, COL_BMW_SKY, 55);
            fill_rect(ix + 14, iy + 46, 28, 3, COL_BMW_SKY);
        }
        draw_text_centered(ix + 28, iy + 15, icons[i], active ? COL_WHITE : COL_SILVER, 15.0f);
        if (hit_box(ix - 4, iy - 4, 64, 56)) current_view = i;
    }

    /* Right: Display Brightness Control (- 84% +) with blue-to-red bar */
    draw_text_sz(766, 536, "-", COL_SILVER, 24.0f);
    char bstr[16];
    snprintf(bstr, sizeof(bstr), "%d%%", (brightness_level * 100) / 255);
    draw_text_centered(862, 539, bstr, COL_WHITE, 18.0f);
    draw_text_sz(944, 536, "+", COL_SILVER, 24.0f);
    fill_rect(794, 574, 70, 3, COL_BMW_SKY);
    fill_rect(864, 574, 70, 3, COL_M_RED);
    if (hit_box(756, 524, 50, 54)) write_brightness(brightness_level - 35);
    if (hit_box(926, 524, 50, 54)) write_brightness(brightness_level + 35);
}

/* HOME VIEW: Full-screen 3D Map + Left Frosted Floating Cards */
static void render_home(int bat_pct, unsigned long free_mb, unsigned long total_mb) {
    /* Allow touching/dragging on the right-side map to pan */
    if (touch_down && prev_touch_down && touch_x > 400 && touch_y < 510) {
        map_cruise = 0;
        map_cam_x -= (float)(touch_x - prev_touch_x) * 0.8f;
        map_cam_y -= (float)(touch_y - prev_touch_y) * 0.8f;
    }

    /* Map zoom +/- floating buttons on right edge */
    draw_frosted_card(954, 154, 48, 48, 12, 0xFF101C30, 0xFF0A1220, 195, COL_CARD_BORDER, 0);
    draw_text_centered(978, 165, "+", COL_WHITE, 24.0f);
    if (hit_box(954, 154, 48, 48)) { map_zoom += 0.18f; if (map_zoom > 1.8f) map_zoom = 1.8f; }

    draw_frosted_card(954, 212, 48, 48, 12, 0xFF101C30, 0xFF0A1220, 195, COL_CARD_BORDER, 0);
    draw_text_centered(978, 223, "-", COL_WHITE, 24.0f);
    if (hit_box(954, 212, 48, 48)) { map_zoom -= 0.18f; if (map_zoom < 0.6f) map_zoom = 0.6f; }

    draw_frosted_card(954, 270, 48, 48, 12, 0xFF101C30, 0xFF0A1220, 195, map_cruise ? COL_BMW_SKY : COL_CARD_BORDER, 0);
    draw_text_centered(978, 286, "NAV", map_cruise ? COL_BMW_SKY : COL_MUTED, 13.0f);
    if (hit_box(954, 270, 48, 48)) map_cruise = !map_cruise;

    /* Floating Card 1 (Top-Left): Glowing Blue Ride / Speed / Assist Card */
    draw_frosted_card(44, 118, 336, 154, 18, 0xFF0E2C59, 0xFF0A1D3D, 205, COL_BMW_SKY, 1);
    float spd = map_cruise ? (38.0f + 26.0f * sinf(anim_phase * 0.8f)) : 0.0f;
    char sp_str[16];
    snprintf(sp_str, sizeof(sp_str), "%d", (int)spd);
    draw_text_sz(68, 132, sp_str, COL_WHITE, 68.0f);
    draw_text_sz(166, 174, "km/h", COL_SILVER, 18.0f);

    draw_text_sz(68, 214, "350m  Turn Right onto NH-48", COL_WHITE, 15.0f);
    unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
    char st_str[64];
    snprintf(st_str, sizeof(st_str), "RTR 160 4V  |  BAT %d%%  |  %luM RAM", bat_pct, used_mb);
    draw_text_sz(68, 240, st_str, COL_CYAN, 13.0f);
    if (hit_box(44, 118, 336, 154)) current_view = VIEW_SPORT;

    /* Floating Card 2 (Bottom-Left): Spotify / Media Frosted Glass Card */
    draw_frosted_card(44, 290, 336, 168, 18, 0xFF0E2448, 0xFF09162E, 212, COL_BMW_BLUE, 1);
    /* Green Spotify dot + label */
    fill_rounded_pill(68, 310, 12, 12, 6, COL_GREEN, 255);
    draw_text_sz(88, 308, "Spotify", COL_SILVER, 15.0f);

    draw_text_sz(68, 338, tracks[media_track], COL_WHITE, 24.0f);
    draw_text_sz(68, 370, artists[media_track], COL_SILVER, 15.0f);

    /* Album Art Square on right */
    draw_frosted_card(276, 308, 86, 86, 12, 0xFFD99A4E, 0xFF3E2920, 235, COL_CARD_BORDER, 0);
    draw_text_centered(319, 340, "M", COL_WHITE, 24.0f);

    /* Media Controls */
    draw_text_centered(94, 414, "|<", COL_WHITE, 18.0f);
    draw_text_centered(158, 414, media_playing ? "||" : ">", COL_WHITE, 18.0f);
    draw_text_centered(222, 414, ">|", COL_WHITE, 18.0f);
    if (hit_box(66, 404, 56, 40)) { media_track = (media_track + 3) % 4; media_progress = 0.0f; }
    if (hit_box(130, 404, 56, 40)) media_playing = !media_playing;
    if (hit_box(194, 404, 56, 40)) { media_track = (media_track + 1) % 4; media_progress = 0.0f; }
}

/* SPORT VIEW: Dual-Pod M-Sport Cluster */
static void render_sport(float temp_c) {
    draw_frosted_card(44, 62, 936, 442, 24, 0xFF0B1426, 0xFF070D19, 225, COL_CARD_BORDER, 0);
    draw_text_sz(76, 84, "M-SPORT TELEMETRY CLUSTER", COL_M_RED, 18.0f);

    float spd = map_cruise ? (38.0f + 78.0f * (0.5f + 0.5f * sinf(anim_phase * 0.9f))) : 0.0f;
    float rpm = map_cruise ? (1.8f + 9.2f * (0.5f + 0.5f * sinf(anim_phase * 1.1f))) : 1.3f;

    int lx = 266, ly = 264;
    draw_aa_arc(lx, ly, 134, 18, 135.0f, 405.0f, 0xFF1B263B, 0xFF1B263B, 255);
    draw_aa_arc(lx, ly, 134, 18, 135.0f, 135.0f + (spd / 160.0f) * 270.0f, COL_BMW_SKY, COL_CYAN, 255);
    char sb[16]; snprintf(sb, sizeof(sb), "%d", (int)spd);
    draw_text_centered(lx, ly - 40, sb, COL_WHITE, 68.0f);
    draw_text_centered(lx, ly + 36, "KM/H", COL_SILVER, 15.0f);

    int rx = 758, ry = 264;
    draw_aa_arc(rx, ry, 134, 18, 135.0f, 405.0f, 0xFF1B263B, 0xFF1B263B, 255);
    draw_aa_arc(rx, ry, 134, 18, 135.0f, 135.0f + (rpm / 12.0f) * 270.0f, COL_BMW_BLUE, rpm > 9.0f ? COL_M_RED : COL_AMBER, 255);
    char rb[16]; snprintf(rb, sizeof(rb), "%.1f", rpm);
    draw_text_centered(rx, ry - 40, rb, COL_WHITE, 68.0f);
    draw_text_centered(rx, ry + 36, "x1000 RPM", COL_SILVER, 15.0f);

    int gear = 1 + (int)(spd / 26.0f); if (gear > 5) gear = 5;
    char gb[8]; snprintf(gb, sizeof(gb), "%d", map_cruise ? gear : 0);
    draw_frosted_card(458, 160, 108, 134, 18, 0xFF122342, 0xFF0A1428, 220, mode_colors[ride_mode], 1);
    draw_text_centered(512, 174, "GEAR", COL_SILVER, 15.0f);
    draw_text_centered(512, 200, map_cruise ? gb : "N", COL_WHITE, 68.0f);

    /* Lap Timer Bar */
    int secs = lap_ms / 1000;
    char lstr[32]; snprintf(lstr, sizeof(lstr), "LAP %02d:%02d.%02d   TEMP %.1fC", secs / 60, secs % 60, (lap_ms % 1000) / 10, temp_c);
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
    draw_frosted_card(44, 62, 936, 442, 24, 0xFF0B1426, 0xFF070D19, 225, COL_CARD_BORDER, 0);
    draw_text_sz(80, 88, "BMW CONNECTED MEDIA", COL_BMW_SKY, 18.0f);
    draw_frosted_card(90, 136, 240, 240, 22, 0xFFD99A4E, 0xFF3E2920, 235, COL_BMW_BLUE, 0);
    draw_text_centered(210, 234, "SPOTIFY", COL_WHITE, 24.0f);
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

/* APPS LAUNCHER OVERLAY (AAOS Style Grid) */
static void render_apps(void) {
    draw_frosted_card(80, 66, 864, 434, 24, 0xFF0C172B, 0xFF070E1B, 232, COL_BMW_BLUE, 1);
    draw_text_sz(116, 92, "APACHEOS APPLICATIONS", COL_WHITE, 24.0f);
    const char *app_names[6] = {"Navigation", "Sport Gauges", "Spotify Media", "Bike Telemetry", "System Setup", "Cruise Demo"};
    const int targets[6] = {VIEW_HOME, VIEW_SPORT, VIEW_MEDIA, VIEW_VEHICLE, VIEW_SYSTEM, -1};
    for (int i = 0; i < 6; i++) {
        int col = i % 3, row = i / 3;
        int ax = 122 + col * 268, ay = 148 + row * 164;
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
    draw_frosted_card(44, 62, 936, 442, 24, 0xFF0B1426, 0xFF070D19, 225, COL_CARD_BORDER, 0);
    draw_text_sz(80, 86, "VEHICLE & KERNEL DIAGNOSTICS", COL_BMW_SKY, 18.0f);
    char b[128];
    unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
    snprintf(b, sizeof(b), "BATTERY:  %d%%  |  %d mV  |  %d mA  |  %.1f C", bat_pct, volt_mv, curr_ma, temp_c);
    draw_text_sz(80, 144, b, COL_GREEN, 24.0f);
    snprintf(b, sizeof(b), "RAM USED: %lu MB / %lu MB   (Alpine Linux 3.20.3 ARMv7)", used_mb, total_mb);
    draw_text_sz(80, 196, b, COL_WHITE, 18.0f);
    snprintf(b, sizeof(b), "KERNEL:   4.4.146+ armv7l   |   UPTIME: %ld sec", uptime_s);
    draw_text_sz(80, 242, b, COL_SILVER, 18.0f);
    snprintf(b, sizeof(b), "DISPLAY:  1024x600 RGBA_8888 Double-Buffered (mtkfb)");
    draw_text_sz(80, 288, b, COL_SILVER, 18.0f);
    snprintf(b, sizeof(b), "INPUTS:   %s   |   %s", touch_fd >= 0 ? "gt9xx Touch" : "No Touch", kpd_fd >= 0 ? "mtk-kpd Keys" : "No Keys");
    draw_text_sz(80, 334, b, COL_CYAN, 18.0f);
    snprintf(b, sizeof(b), "USB LINK: CDC-ACM (/dev/ttyGS0) + RNDIS (172.16.42.1)");
    draw_text_sz(80, 380, b, COL_SILVER, 18.0f);
    snprintf(b, sizeof(b), "AUDIO:    mt-snd-card (/dev/snd/pcmC0D0p)");
    draw_text_sz(80, 426, b, COL_AMBER, 18.0f);
}

/* SYSTEM SETTINGS VIEW */
static void render_system(void) {
    draw_frosted_card(44, 62, 936, 442, 24, 0xFF0B1426, 0xFF070D19, 225, COL_CARD_BORDER, 0);
    draw_text_sz(80, 86, "iDRIVE X SYSTEM SETTINGS", COL_BMW_SKY, 18.0f);
    char bbuf[64]; snprintf(bbuf, sizeof(bbuf), "DISPLAY BRIGHTNESS: %d%%", (brightness_level * 100) / 255);
    draw_text_sz(80, 138, bbuf, COL_WHITE, 18.0f);
    int sx = 80, sy = 176, sw = 864, sh = 44;
    draw_frosted_card(sx, sy, sw, sh, 12, 0xFF0F192B, 0xFF09101C, 220, COL_CARD_BORDER, 0);
    int fill = ((brightness_level - 20) * (sw - 8)) / (255 - 20); if (fill < 16) fill = 16;
    fill_rounded_pill(sx + 4, sy + 4, fill, sh - 8, 10, COL_BMW_SKY, 230);
    if (drag_box(sx, sy - 12, sw, sh + 24)) write_brightness(20 + ((touch_x - sx) * (255 - 20)) / sw);

    draw_text_sz(80, 250, "RIDE MODE", COL_SILVER, 15.0f);
    for (int m = 0; m < 4; m++) {
        int mx = 80 + m * 220, my = 280;
        int active = (ride_mode == m);
        draw_frosted_card(mx, my, 204, 68, 16, 0xFF132442, 0xFF0B162A, 220, active ? mode_colors[m] : COL_CARD_BORDER, active);
        draw_text_centered(mx + 102, my + 24, mode_names[m], active ? mode_colors[m] : COL_SILVER, 18.0f);
        if (hit_box(mx, my, 204, 68)) ride_mode = m;
    }

    draw_frosted_card(80, 392, 260, 74, 16, 0xFF10316B, 0xFF0A1D42, 230, COL_BMW_SKY, 0);
    draw_text_centered(210, 419, "REBOOT SYSTEM", COL_WHITE, 18.0f);
    if (hit_box(80, 392, 260, 74)) { sync(); reboot(RB_AUTOBOOT); }

    draw_frosted_card(364, 392, 260, 74, 16, 0xFF5A0B12, 0xFF33060A, 230, COL_M_RED, 0);
    draw_text_centered(494, 419, "POWER OFF", COL_WHITE, 18.0f);
    if (hit_box(364, 392, 260, 74)) { sync(); reboot(RB_POWER_OFF); }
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

        /* Always render the live 3D map as the BMW iDrive X backdrop */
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

/*
 * ApacheOS - BMW Panoramic iDrive X / xDrive Infotainment UI
 * Target: Lenovo Tab M7 LTE (TB-7305X) - 600x1024 portrait fb0 -> 1024x600 landscape
 * Pure Linux Framebuffer (/dev/fb0) + Evdev (/dev/input/event*) + stb_truetype
 * Zero external runtime dependencies, static ARMv7 binary.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#ifndef __APPLE__
#include <linux/fb.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <sys/sysinfo.h>
#endif
#include "../tools/aa_shm.h"
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#include "font_ttf.h"
#include "icons.h"
#include "assets.h"

#define W 1024
#define H 600

/* Authentic BMW iDrive 8.5 / Panoramic iDrive X Obsidian Palette */
#define COL_BG_FOG       0xFF080C12
#define COL_MAP_GROUND   0xFF10161F
#define COL_MAP_WATER    0xFF091928
#define COL_MAP_CASING   0xFF070B10
#define COL_MAP_ROAD     0xFF2E3A4C
#define COL_MAP_ROAD_SEC 0xFF1E2836
#define COL_MAP_BLD_TOP  0xFF1E293B
#define COL_MAP_BLD_RIM  0xFF334155
#define COL_MAP_BLD_FRT  0xFF131B26
#define COL_MAP_BLD_SID  0xFF0C121A
#define COL_BMW_SKY      0xFF1C69D4
#define COL_BMW_GLOW     0xFF3B82F6
#define COL_BMW_BLUE     0xFF1D4ED8
#define COL_M_RED        0xFFE11D48
#define COL_WHITE        0xFFF8FAFC
#define COL_SILVER       0xFF94A3B8
#define COL_MUTED        0xFF64748B
#define COL_GREEN        0xFF1DB954
#define COL_AMBER        0xFFF59E0B
#define COL_CYAN         0xFF0EA5E9
#define COL_CARD_BORDER  0xFF263244

static volatile int running = 1;
static int launch_openauto = 0;
static int openauto_available = 0;
static uint32_t backbuf[W * H];
static uint32_t blurtmp[W * H];

static int fb_fd = -1;
static uint8_t *fb_mem = NULL;
#ifndef __APPLE__
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
#else
extern int mac_init_window(int w, int h, const char *title);
extern void mac_poll_inputs(int *tx, int *ty, int *tdown, int *running_flag);
extern void mac_present_fb(const uint32_t *buf, int w, int h);
#endif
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

/* Android Auto live H.264 shared frame + touch socket */
static aa_shm_t *aa_shm = NULL;
static int aa_sock = -1;
static struct sockaddr_un aa_sock_addr;
static int aa_fullscreen = 0;

static void init_aa_ipc(void) {
    if (!aa_shm) {
        int sfd = open(AA_SHM_PATH, O_RDONLY);
        if (sfd >= 0) {
            void *p = mmap(NULL, sizeof(aa_shm_t), PROT_READ, MAP_SHARED, sfd, 0);
            close(sfd);
            if (p != MAP_FAILED) aa_shm = (aa_shm_t *)p;
        }
    }
    if (aa_sock < 0) {
        aa_sock = socket(AF_UNIX, SOCK_DGRAM, 0);
        if (aa_sock >= 0) {
            memset(&aa_sock_addr, 0, sizeof(aa_sock_addr));
            aa_sock_addr.sun_family = AF_UNIX;
            snprintf(aa_sock_addr.sun_path, sizeof(aa_sock_addr.sun_path), "%s", AA_CTRL_SOCK);
        }
    }
}

static void aa_send_touch(uint8_t type, int x, int y) {
    if (aa_sock < 0) return;
    aa_touch_pkt_t pkt = { .type = type, .pad = {0,0,0},
                           .x = (uint32_t)(x < 0 ? 0 : (x >= W ? W - 1 : x)),
                           .y = (uint32_t)(y < 0 ? 0 : (y >= H ? H - 1 : y)) };
    sendto(aa_sock, &pkt, sizeof(pkt), 0, (struct sockaddr *)&aa_sock_addr, sizeof(aa_sock_addr));
}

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
static int brightness_level = 225;
static float climate_left = 21.0f;
static float climate_right = 20.5f;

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
static int show_assist_card = 1;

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

/* Font cache (2x oversampled + dual-weight gamma LUTs + kerning) */
static stbtt_fontinfo font_info;
static int font_ready = 0;
static uint8_t gamma_lut[256];
static uint8_t gamma_lut_light[256];
#define NUM_FONT_SIZES 8
static const float font_sizes[NUM_FONT_SIZES] = {11.0f, 13.0f, 15.0f, 18.0f, 22.0f, 26.0f, 34.0f, 60.0f};
typedef struct {
    uint8_t *bmp;
    int w, h, xoff, yoff;
    float advance;
} CachedGlyph;
static CachedGlyph glyph_cache[NUM_FONT_SIZES][96];

static const int8_t bayer4[4][4] = {
    {-4,  0, -3,  1},
    { 2, -2,  3, -1},
    {-3,  1, -4,  0},
    { 3, -1,  2, -2}
};

static inline uint32_t dither_px(int x, int y, uint32_t col) {
    int d = bayer4[y & 3][x & 3];
    int r = ((col >> 16) & 0xFF) + d;
    int g = ((col >> 8) & 0xFF) + d;
    int b = (col & 0xFF) + d;
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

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

static void fill_grad_h_pill(int x, int y, int w, int h, uint32_t c_left, uint32_t c_right) {
    if (w <= 0 || h <= 0) return;
    float r = h * 0.5f;
    for (int yy = y; yy < y + h; yy++) {
        float dy = ((float)yy + 0.5f) - ((float)y + r);
        for (int xx = x; xx < x + w; xx++) {
            float dx = 0.0f;
            if ((float)xx + 0.5f < (float)x + r) dx = ((float)x + r) - ((float)xx + 0.5f);
            else if ((float)xx + 0.5f > (float)(x + w) - r) dx = ((float)xx + 0.5f) - ((float)(x + w) - r);
            float d = sqrtf(dx * dx + dy * dy);
            if (d > r + 0.5f) continue;
            float cov = (d > r - 0.5f) ? (r + 0.5f - d) : 1.0f;
            uint32_t col = lerp_col(c_left, c_right, (float)(xx - x) / (float)w);
            blend_px(xx, yy, col, (uint8_t)(cov * 255.0f));
        }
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

/* Smooth capsule SDF line */
static void draw_line_aa(int x0, int y0, int x1, int y1, float thickness, uint32_t col, uint8_t alpha) {
    float fx0 = (float)x0, fy0 = (float)y0, fx1 = (float)x1, fy1 = (float)y1;
    float vx = fx1 - fx0, vy = fy1 - fy0;
    float len2 = vx * vx + vy * vy;
    float r = thickness * 0.5f;
    int pad = (int)ceilf(r) + 2;
    int minx = (x0 < x1 ? x0 : x1) - pad, maxx = (x0 > x1 ? x0 : x1) + pad;
    int miny = (y0 < y1 ? y0 : y1) - pad, maxy = (y0 > y1 ? y0 : y1) + pad;
    if (minx < 0) minx = 0; if (miny < 0) miny = 0;
    if (maxx >= W) maxx = W - 1; if (maxy >= H) maxy = H - 1;

    for (int yy = miny; yy <= maxy; yy++) {
        for (int xx = minx; xx <= maxx; xx++) {
            float px = (float)xx - fx0, py = (float)yy - fy0;
            float t = len2 > 0.001f ? (px * vx + py * vy) / len2 : 0.0f;
            if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
            float dx = px - t * vx, dy = py - t * vy;
            float d = sqrtf(dx * dx + dy * dy);
            if (d > r + 0.75f) continue;
            float cov = (d > r - 0.75f) ? (r + 0.75f - d) / 1.5f : 1.0f;
            if (cov > 0.0f) blend_px(xx, yy, col, (uint8_t)(cov * alpha));
        }
    }
}

/* Anti-Aliased Triangle & Convex Quad Rasterizer */
static inline float edge_fn(float ax, float ay, float bx, float by, float px, float py) {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

static void fill_tri_aa(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t col, uint8_t alpha) {
    float area = edge_fn(x0, y0, x1, y1, x2, y2);
    if (fabsf(area) < 0.01f) return;
    if (area < 0.0f) {
        float tx = x1, ty = y1; x1 = x2; y1 = y2; x2 = tx; y2 = ty;
    }
    float l0 = hypotf(x1 - x0, y1 - y0); if (l0 < 0.001f) l0 = 1.0f;
    float l1 = hypotf(x2 - x1, y2 - y1); if (l1 < 0.001f) l1 = 1.0f;
    float l2 = hypotf(x0 - x2, y0 - y2); if (l2 < 0.001f) l2 = 1.0f;
    float inv0 = 1.0f / l0, inv1 = 1.0f / l1, inv2 = 1.0f / l2;

    int minx = (int)floorf(fminf(x0, fminf(x1, x2))) - 1;
    int maxx = (int)ceilf(fmaxf(x0, fmaxf(x1, x2))) + 1;
    int miny = (int)floorf(fminf(y0, fminf(y1, y2))) - 1;
    int maxy = (int)ceilf(fmaxf(y0, fmaxf(y1, y2))) + 1;
    if (minx < 0) minx = 0; if (miny < 0) miny = 0;
    if (maxx >= W) maxx = W - 1; if (maxy >= H) maxy = H - 1;

    for (int py = miny; py <= maxy; py++) {
        float fy = (float)py + 0.5f;
        for (int px = minx; px <= maxx; px++) {
            float fx = (float)px + 0.5f;
            float d0 = edge_fn(x0, y0, x1, y1, fx, fy) * inv0;
            if (d0 < -0.7f) continue;
            float d1 = edge_fn(x1, y1, x2, y2, fx, fy) * inv1;
            if (d1 < -0.7f) continue;
            float d2 = edge_fn(x2, y2, x0, y0, fx, fy) * inv2;
            if (d2 < -0.7f) continue;
            float dmin = fminf(d0, fminf(d1, d2));
            float cov = (dmin >= 0.6f) ? 1.0f : (dmin + 0.7f) / 1.3f;
            if (cov > 0.0f) blend_px(px, py, col, (uint8_t)(cov * alpha));
        }
    }
}

static void fill_tri(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t col) {
    fill_tri_aa((float)x0, (float)y0, (float)x1, (float)y1, (float)x2, (float)y2, col, 255);
}

static void fill_quad_aa(int x0, int y0, int x1, int y1, int x2, int y2, int x3, int y3, uint32_t col, uint8_t alpha) {
    fill_tri_aa((float)x0, (float)y0, (float)x1, (float)y1, (float)x2, (float)y2, col, alpha);
    fill_tri_aa((float)x0, (float)y0, (float)x2, (float)y2, (float)x3, (float)y3, col, alpha);
}

/* 2-pass separable backdrop blur clipped strictly inside rounded-rect SDF */
static void blur_pass(int x0, int y0, int x1, int y1, int rad) {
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
                sr += (p >> 16) & 0xFF; sg += (p >> 8) & 0xFF; sb += p & 0xFF;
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
                sr += (p >> 16) & 0xFF; sg += (p >> 8) & 0xFF; sb += p & 0xFF;
            }
            dst[xx] = 0xFF000000u | ((sr / div) << 16) | ((sg / div) << 8) | (sb / div);
        }
    }
}

static void blur_backdrop_rounded(int x, int y, int w, int h, int r) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w), y1 = (y + h) > H ? H : (y + h);
    if (x1 <= x0 || y1 <= y0) return;

    /* Save unblurred pixels in corner regions so blur never leaks outside rounded corners */
    float fr = (float)r;
    float cx = (float)x + w * 0.5f, cy = (float)y + h * 0.5f;
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            blurtmp[yy * W + xx] = backbuf[yy * W + xx];
        }
    }
    /* Copy original to a small stack/static? We can use blurtmp? No, blur_pass uses blurtmp.
       Instead, only write blurred pixels back where sdf <= 0! To avoid losing original corners,
       we blur only [x+r .. x+w-r] and [y+r .. y+h-r] or accept 1-pass on inner box?
       Even better: blur_pass(x0, y0, x1, y1, 4) then blur_pass(x0, y0, x1, y1, 3) is fast,
       and to keep corners crisp, we can skip blurring pixels outside the rounded rect only if we
       save corners—or simply use a static corner-save buffer! */
    static uint32_t orig_save[W * H];
    for (int yy = y0; yy < y1; yy++) {
        memcpy(&orig_save[yy * W + x0], &backbuf[yy * W + x0], (size_t)(x1 - x0) * 4);
    }
    blur_pass(x0, y0, x1, y1, 4);
    blur_pass(x0, y0, x1, y1, 3);
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            float qx = fabsf((float)xx + 0.5f - cx) - (w * 0.5f - fr);
            float qy = fabsf((float)yy + 0.5f - cy) - (h * 0.5f - fr);
            float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
            float sdf = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f)) - fr;
            if (sdf > 0.5f) {
                backbuf[yy * W + xx] = orig_save[yy * W + xx];
            }
        }
    }
}

/*
 * BMW iDrive 8.5 / Panoramic iDrive X Obsidian Glass Card:
 * Deep dark translucent glass with 2-pass rounded-clipped frosted blur,
 * 1px subtle border, and crisp 1px top-edge specular highlight.
 */
static void draw_idrive_3d_card(int x, int y, int w, int h, int r,
                                uint32_t tint_top, uint32_t tint_bot,
                                uint8_t bg_alpha, uint32_t accent_col, int has_accent) {
    int x0 = x - 6 < 0 ? 0 : x - 6, y0 = y - 4 < 0 ? 0 : y - 4;
    int x1 = (x + w + 6) > W ? W : (x + w + 6), y1 = (y + h + 10) > H ? H : (y + h + 10);
    float fr = (float)r;
    float cx = (float)x + w * 0.5f, cy = (float)y + h * 0.5f;

    /* Soft ambient drop shadow */
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            float qx = fabsf((float)xx + 0.5f - cx) - (w * 0.5f - fr);
            float qy = fabsf((float)yy + 0.5f - (cy + 4.0f)) - (h * 0.5f - fr);
            float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
            float sdf = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f)) - fr;
            if (sdf > 0.0f && sdf < 8.0f) {
                float sa = (1.0f - sdf / 8.0f);
                blend_px(xx, yy, 0xFF020408, (uint8_t)(sa * sa * 105.0f));
            }
        }
    }

    blur_backdrop_rounded(x, y, w, h, r);

    x0 = x - 1 < 0 ? 0 : x - 1; y0 = y - 1 < 0 ? 0 : y - 1;
    x1 = (x + w + 1) > W ? W : (x + w + 1); y1 = (y + h + 1) > H ? H : (y + h + 1);

    for (int yy = y0; yy < y1; yy++) {
        float fy = (float)(yy - y) / (float)(h > 1 ? h - 1 : 1);
        float fy_c = fy < 0.0f ? 0.0f : (fy > 1.0f ? 1.0f : fy);
        uint32_t tint = lerp_col(tint_top, tint_bot, fy_c);
        for (int xx = x0; xx < x1; xx++) {
            float qx = fabsf((float)xx + 0.5f - cx) - (w * 0.5f - fr);
            float qy = fabsf((float)yy + 0.5f - cy) - (h * 0.5f - fr);
            float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
            float sdf = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f)) - fr;
            if (sdf > 0.6f) continue;

            float edge_cov = (sdf > -0.6f) ? (0.6f - sdf) / 1.2f : 1.0f;
            uint32_t col = dither_px(xx, yy, tint);
            blend_px(xx, yy, col, (uint8_t)(edge_cov * bg_alpha));

            /* Crisp 1px border + top-edge specular highlight */
            if (sdf > -1.25f) {
                float b_cov = edge_cov;
                if (has_accent) {
                    blend_px(xx, yy, accent_col, (uint8_t)(b_cov * 165.0f));
                } else {
                    float top_spec = (fy_c < 0.14f) ? (1.0f - fy_c / 0.14f) : 0.0f;
                    uint8_t ba = (uint8_t)(b_cov * (22.0f + top_spec * 32.0f));
                    blend_px(xx, yy, COL_WHITE, ba);
                }
            }
        }
    }
}

static void draw_frosted_card(int x, int y, int w, int h, int r,
                              uint32_t tint_top, uint32_t tint_bot,
                              uint8_t bg_alpha, uint32_t border_col, int has_accent) {
    draw_idrive_3d_card(x, y, w, h, r, tint_top, tint_bot, bg_alpha, border_col, has_accent);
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

/* Font (2x oversampled + gamma-corrected + kerning) */
static void init_font(void) {
    if (stbtt_InitFont(&font_info, ui_font_ttf, stbtt_GetFontOffsetForIndex(ui_font_ttf, 0))) font_ready = 1;
    memset(glyph_cache, 0, sizeof(glyph_cache));
    for (int i = 0; i < 256; i++) {
        float t = (float)i / 255.0f;
        gamma_lut[i] = (uint8_t)(powf(t, 1.0f / 1.75f) * 255.0f + 0.5f);
        gamma_lut_light[i] = (uint8_t)(powf(t, 1.0f / 1.05f) * 255.0f + 0.5f);
    }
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
        g->advance = (float)adv * scale;

        /* Rasterize at 2x and 2x2 downsample for crisp Retina-grade edges */
        int w2 = 0, h2 = 0, xo2 = 0, yo2 = 0;
        uint8_t *hi = stbtt_GetCodepointBitmap(&font_info, 0, scale * 2.0f, c, &w2, &h2, &xo2, &yo2);
        if (hi && w2 > 0 && h2 > 0) {
            int dw = (w2 + 1) / 2, dh = (h2 + 1) / 2;
            g->bmp = (uint8_t *)calloc((size_t)(dw * dh), 1);
            for (int y = 0; y < dh; y++) {
                for (int x = 0; x < dw; x++) {
                    int sum = 0;
                    for (int sy = 0; sy < 2; sy++) {
                        int ry = y * 2 + sy;
                        if (ry >= h2) continue;
                        for (int sx = 0; sx < 2; sx++) {
                            int rx = x * 2 + sx;
                            if (rx < w2) sum += hi[ry * w2 + rx];
                        }
                    }
                    g->bmp[y * dw + x] = (uint8_t)(sum >> 2);
                }
            }
            g->w = dw; g->h = dh;
            g->xoff = xo2 / 2; g->yoff = yo2 / 2;
            stbtt_FreeBitmap(hi, NULL);
        } else {
            if (hi) stbtt_FreeBitmap(hi, NULL);
            g->bmp = (uint8_t *)calloc(1, 1); g->w = 0; g->h = 0;
        }
    }
    return g;
}

static void draw_text_sz_alpha(int x, int y, const char *s, uint32_t col, float px_size, uint8_t alpha) {
    if (!font_ready || !s) return;
    int sidx = size_idx_for_px(px_size);
    float scale = stbtt_ScaleForPixelHeight(&font_info, font_sizes[sidx]);
    int baseline = y + (int)(font_sizes[sidx] * 0.82f);
    float cx = (float)x;
    char prev = 0;
    const uint8_t *glut = (font_sizes[sidx] >= 25.0f) ? gamma_lut_light : gamma_lut;
    while (*s) {
        if (prev) cx += (float)stbtt_GetCodepointKernAdvance(&font_info, prev, *s) * scale;
        CachedGlyph *g = get_glyph(sidx, *s);
        int ix = (int)(cx + 0.5f);
        if (g->w > 0 && g->h > 0) {
            for (int row = 0; row < g->h; row++) {
                int py = baseline + g->yoff + row;
                if ((unsigned)py >= H) continue;
                for (int col_i = 0; col_i < g->w; col_i++) {
                    int px = ix + g->xoff + col_i;
                    if ((unsigned)px >= W) continue;
                    uint8_t ga = glut[g->bmp[row * g->w + col_i]];
                    if (ga > 2) blend_px(px, py, col, (uint8_t)((ga * alpha) >> 8));
                }
            }
        }
        cx += g->advance;
        prev = *s;
        s++;
    }
}

static void draw_text_sz(int x, int y, const char *s, uint32_t col, float px_size) {
    draw_text_sz_alpha(x, y, s, col, px_size, 255);
}

static int measure_text_w(const char *s, float px_size) {
    if (!font_ready || !s) return 0;
    int sidx = size_idx_for_px(px_size);
    float scale = stbtt_ScaleForPixelHeight(&font_info, font_sizes[sidx]);
    float w = 0.0f;
    char prev = 0;
    while (*s) {
        if (prev) w += (float)stbtt_GetCodepointKernAdvance(&font_info, prev, *s) * scale;
        w += get_glyph(sidx, *s)->advance;
        prev = *s;
        s++;
    }
    return (int)(w + 0.5f);
}

static void draw_text_centered(int cx, int y, const char *s, uint32_t col, float px_size) {
    draw_text_sz(cx - measure_text_w(s, px_size) / 2, y, s, col, px_size);
}

/* Alpha-mask sprite blitter for baked 4x4 supersampled icons */
static void draw_icon_mask(int x, int y, int sz, const uint8_t *mask, uint32_t col, uint8_t alpha) {
    for (int row = 0; row < sz; row++) {
        int py = y + row;
        if ((unsigned)py >= H) continue;
        for (int col_i = 0; col_i < sz; col_i++) {
            int px = x + col_i;
            if ((unsigned)px >= W) continue;
            uint8_t a = mask[row * sz + col_i];
            if (a > 2) blend_px(px, py, col, (uint8_t)((a * alpha) >> 8));
        }
    }
}

/* Pre-baked ARGB sprite blitter */
static void draw_argb_sprite(int x, int y, int w, int h, const uint32_t *argb) {
    for (int row = 0; row < h; row++) {
        int py = y + row;
        if ((unsigned)py >= H) continue;
        for (int col_i = 0; col_i < w; col_i++) {
            int px = x + col_i;
            if ((unsigned)px >= W) continue;
            uint32_t c = argb[row * w + col_i];
            uint8_t a = (uint8_t)(c >> 24);
            if (a > 2) blend_px(px, py, c | 0xFF000000u, a);
        }
    }
}

/* Crisp Media Transport Icons */
static void draw_icon_media(int cx, int cy, int kind, uint32_t col) {
    if (kind == 0) { /* Prev |< */
        draw_line_aa(cx - 7, cy - 6, cx - 7, cy + 6, 2.2f, col, 245);
        fill_tri(cx - 4, cy, cx + 6, cy - 6, cx + 6, cy + 6, col);
    } else if (kind == 1) { /* Pause || */
        draw_line_aa(cx - 4, cy - 6, cx - 4, cy + 6, 3.0f, col, 245);
        draw_line_aa(cx + 4, cy - 6, cx + 4, cy + 6, 3.0f, col, 245);
    } else if (kind == 2) { /* Play > */
        fill_tri(cx - 4, cy - 7, cx + 7, cy, cx - 4, cy + 7, col);
    } else { /* Next >| */
        fill_tri(cx - 6, cy - 6, cx + 4, cy, cx - 6, cy + 6, col);
        draw_line_aa(cx + 7, cy - 6, cx + 7, cy + 6, 2.2f, col, 245);
    }
}

static void draw_dock_icon(int cx, int cy, int idx, uint32_t col, uint8_t alpha) {
    const uint8_t *masks[6] = {
        icon_media_28, icon_nav_28, icon_phone_28,
        icon_apps_28, icon_climate_28, icon_car_28
    };
    if (idx >= 0 && idx < 6) {
        draw_icon_mask(cx - 14, cy - 14, 28, masks[idx], col, alpha);
    }
}

/* =========================================================================
 * BMW iDRIVE X 3D-PERSPECTIVE FULL-SCREEN NAVIGATION MAP ENGINE
 * ========================================================================= */
static inline int project_map(float wx, float wy, float wz, int *sx, int *sy) {
    float rx = (wx - map_cam_x) * map_zoom;
    float ry = wy * map_zoom;
    float depth = 250.0f - ry * 0.66f;
    if (depth < 38.0f) return 0;
    float persp = 325.0f / depth;
    *sx = 620 + (int)(rx * persp);
    *sy = 330 + (int)((ry * 0.70f - wz) * persp);
    return 1;
}

static void draw_3d_building(float wx, float wy, float bw, float bd, float bh, int style) {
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

    /* Distance atmospheric fog fade near horizon */
    float fog = ((float)ty0 - 55.0f) / 145.0f;
    if (fog < 0.0f) fog = 0.0f; else if (fog > 1.0f) fog = 1.0f;
    uint32_t base_top = (style == 1) ? 0xFF23344D : COL_MAP_BLD_TOP;
    uint32_t base_frt = (style == 1) ? 0xFF162235 : COL_MAP_BLD_FRT;
    uint32_t c_sid = lerp_col(COL_BG_FOG, COL_MAP_BLD_SID, fog);
    uint32_t c_frt = lerp_col(COL_BG_FOG, base_frt, fog);
    uint32_t c_top = lerp_col(COL_BG_FOG, base_top, fog);
    uint32_t c_rim = lerp_col(COL_BG_FOG, (style == 1) ? 0xFF47668F : COL_MAP_BLD_RIM, fog);

    if (tx0 > x0 || x3 > x0) fill_quad_aa(x0, y0, x3, y3, tx3, ty3, tx0, ty0, c_sid, 235);
    if (x1 > tx1 || x2 > x1) fill_quad_aa(x1, y1, x2, y2, tx2, ty2, tx1, ty1, c_sid, 235);
    fill_quad_aa(x3, y3, x2, y2, tx2, ty2, tx3, ty3, c_frt, 242);
    /* Subtle architectural floor-band highlight on tall facades */
    if (bh > 24.0f && fog > 0.25f) {
        int mx0 = (x3 + tx3) / 2, my0 = (y3 + ty3) / 2;
        int mx1 = (x2 + tx2) / 2, my1 = (y2 + ty2) / 2;
        draw_line_aa(mx0, my0, mx1, my1, 1.0f, c_rim, (uint8_t)(70.0f * fog));
    }
    fill_quad_aa(tx0, ty0, tx1, ty1, tx2, ty2, tx3, ty3, c_top, 248);
    draw_line_aa(tx0, ty0, tx1, ty1, 1.1f, c_rim, (uint8_t)(185.0f * fog));
    draw_line_aa(tx0, ty0, tx3, ty3, 1.0f, c_rim, (uint8_t)(95.0f * fog));
}

static void render_idrive_x_map(void) {
    /* If Android Auto H.264 projection is active, blit live 1024x600 BGRA frame */
    if (aa_shm && aa_shm->magic == AA_SHM_MAGIC && aa_shm->active == 1) {
        memcpy(backbuf, aa_shm->pixels, (size_t)W * H * sizeof(uint32_t));
        return;
    }

    /* BMW iDrive X Sky-to-Horizon Atmospheric Glow + Deep Slate Terrain & Coastline */
    for (int y = 0; y < H; y++) {
        float fy = (float)y / (float)H;
        float fog = ((float)y - 45.0f) / 145.0f;
        if (fog < 0.0f) fog = 0.0f; else if (fog > 1.0f) fog = 1.0f;
        fog = fog * fog * (3.0f - 2.0f * fog);

        /* Subtle midnight-blue horizon band around y=95 */
        float h_glow = expf(-powf(((float)y - 95.0f) / 52.0f, 2.0f)) * 0.42f;
        uint32_t sky_c = lerp_col(0xFF050810, 0xFF0E2242, h_glow);

        uint32_t land_c = lerp_col(sky_c, COL_MAP_GROUND, fog);
        uint32_t water_c = lerp_col(sky_c, COL_MAP_WATER, fog);
        int coast_x = 475 - (int)(115.0f * sinf(fy * 2.1f + 0.5f));
        uint32_t *row = &backbuf[y * W];
        for (int x = 0; x < W; x++) {
            uint32_t base;
            if (x < coast_x - 3) {
                base = water_c;
            } else if (x <= coast_x + 2) {
                /* Subtle coastal shoreline highlight */
                base = lerp_col(sky_c, 0xFF1A3A5C, fog);
            } else {
                base = land_c;
            }
            row[x] = dither_px(x, y, base);
        }
    }

    /* Multi-pass cased roads (outer casing -> asphalt -> glowing BMW Blue active route) */
    int pts_x[32], pts_y[32], pts_valid[32];
    float pts_wy[32];
    int npts = 0;
    for (int i = -16; i <= 14 && npts < 32; i++) {
        float wy = (float)i * 18.0f;
        float wphase = wy + map_cam_y;
        float wx = 40.0f + 90.0f * sinf(wphase * 0.0085f) + 20.0f * cosf(wphase * 0.015f);
        int sx = 0, sy = 0;
        pts_wy[npts] = wy;
        pts_valid[npts] = project_map(wx, wy, 0.0f, &sx, &sy);
        pts_x[npts] = sx;
        pts_y[npts] = sy;

        /* Secondary spur roads */
        if (pts_valid[npts] && (i % 4 == 0)) {
            int bx, by;
            float bwx = wx + ((i % 8 == 0) ? 165.0f : -135.0f);
            if (project_map(bwx, wy - 28.0f, 0.0f, &bx, &by)) {
                draw_line_aa(sx, sy, bx, by, 7.5f, COL_MAP_CASING, 195);
                draw_line_aa(sx, sy, bx, by, 4.5f, COL_MAP_ROAD_SEC, 215);
            }
        }
        npts++;
    }

    /* Pass 1: Road casing */
    for (int i = 1; i < npts; i++) {
        if (pts_valid[i - 1] && pts_valid[i]) {
            draw_line_aa(pts_x[i - 1], pts_y[i - 1], pts_x[i], pts_y[i], 14.0f, COL_MAP_CASING, 225);
        }
    }
    /* Pass 2: Road asphalt */
    for (int i = 1; i < npts; i++) {
        if (pts_valid[i - 1] && pts_valid[i]) {
            draw_line_aa(pts_x[i - 1], pts_y[i - 1], pts_x[i], pts_y[i], 9.0f, COL_MAP_ROAD, 240);
        }
    }
    /* Pass 3: Active BMW Blue route + soft bloom + crisp center highlight */
    for (int i = 1; i < npts; i++) {
        if (pts_valid[i - 1] && pts_valid[i] && pts_wy[i] <= 95.0f && pts_wy[i] >= -120.0f) {
            draw_line_aa(pts_x[i - 1], pts_y[i - 1], pts_x[i], pts_y[i], 13.0f, COL_BMW_GLOW, 45);
            draw_line_aa(pts_x[i - 1], pts_y[i - 1], pts_x[i], pts_y[i], 5.0f, COL_BMW_SKY, 245);
            draw_line_aa(pts_x[i - 1], pts_y[i - 1], pts_x[i], pts_y[i], 1.6f, 0xFF7CC4FF, 190);
        }
    }

    /* Intersecting horizontal avenues */
    float av_scroll = fmodf(map_cam_y, 116.0f);
    for (int a = -2; a <= 1; a++) {
        float awy = (float)a * 116.0f - av_scroll;
        int ax0, ay0, ax1, ay1;
        if (project_map(-240.0f, awy, 0.0f, &ax0, &ay0) &&
            project_map(320.0f, awy, 0.0f, &ax1, &ay1)) {
            draw_line_aa(ax0, ay0, ax1, ay1, 8.0f, COL_MAP_CASING, 200);
            draw_line_aa(ax0, ay0, ax1, ay1, 5.0f, COL_MAP_ROAD_SEC, 220);
        }
    }

    /* Varied 3D Architectural City Blocks + Green Park Plazas */
    float bscroll = fmodf(map_cam_y, 58.0f);
    int base_row = (int)floorf(map_cam_y / 58.0f);
    for (int row = -5; row <= 3; row++) {
        float wy = (float)row * 58.0f - bscroll;
        int world_r = base_row + row;
        for (int col = -2; col <= 6; col++) {
            unsigned h = (unsigned)abs(world_r * 17 + col * 31);
            float jx = (float)((int)(h % 13) - 6);
            float jy = (float)((int)((h >> 2) % 11) - 5);
            float wx = -45.0f + (float)col * 64.0f + jx;
            float wphase = wy + jy + map_cam_y;
            float road_x = 40.0f + 90.0f * sinf(wphase * 0.0085f);
            if (fabsf(wx - road_x) < 50.0f) continue;
            if ((h % 7) == 0) {
                /* Subtle park plaza + tree canopy dot */
                int px, py;
                if (project_map(wx + 18.0f, wy + 16.0f, 0.0f, &px, &py) && py > 90) {
                    draw_circle_aa(px, py, 14.0f, 0xFF0E2320, 140);
                    draw_circle_aa(px - 4, py - 2, 4.5f, 0xFF163830, 180);
                    draw_circle_aa(px + 5, py + 2, 3.8f, 0xFF163830, 170);
                }
                continue;
            }
            float bw = 30.0f + (float)((h % 4) * 7);
            float bd = 28.0f + (float)(((h >> 3) % 4) * 6);
            float bh = 12.0f + (float)(((h >> 5) % 7) * 7);
            draw_3d_building(wx, wy + jy, bw, bd, bh, (h % 3 == 0) ? 1 : 0);
        }
    }

    /* Street label pill */
    draw_frosted_card(612, 84, 152, 24, 12, 0xFF0D1420, 0xFF080C14, 210, COL_CARD_BORDER, 0);
    draw_text_centered(688, 90, "Champs-Elysees", COL_SILVER, 11.0f);

    /* Sleek 3D BMW Navigation Puck with concentric ground ring */
    int ax = 660, ay = 434;
    draw_circle_aa(ax, ay + 4, 26.0f, 0xFF020408, 130);
    draw_aa_arc(ax, ay + 1, 22, 1, 0.0f, 360.0f, COL_BMW_GLOW, COL_BMW_GLOW, 95);
    draw_circle_aa(ax, ay, 18.0f, COL_BMW_GLOW, 55);
    fill_tri_aa((float)ax, (float)(ay - 19), (float)(ax - 15), (float)(ay + 13), (float)ax, (float)(ay + 4), COL_BMW_SKY, 255);
    fill_tri_aa((float)ax, (float)(ay - 19), (float)(ax + 15), (float)(ay + 13), (float)ax, (float)(ay + 4), 0xFF5EA8FF, 255);
    draw_line_aa(ax, ay - 19, ax - 15, ay + 13, 1.5f, COL_WHITE, 235);
    draw_line_aa(ax, ay - 19, ax + 15, ay + 13, 1.5f, COL_WHITE, 235);
    draw_line_aa(ax - 15, ay + 13, ax, ay + 4, 1.5f, COL_WHITE, 200);
    draw_line_aa(ax + 15, ay + 13, ax, ay + 4, 1.5f, COL_WHITE, 200);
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
#ifndef __APPLE__
    int fd = open("/sys/class/leds/lcd-backlight/brightness", O_WRONLY);
    if (fd >= 0) {
        char buf[16];
        int n = snprintf(buf, sizeof(buf), "%d", val);
        write(fd, buf, n);
        close(fd);
    }
#endif
}

static int hit_box(int x, int y, int w, int h) {
    return touch_just_pressed && touch_x >= x && touch_x <= (x + w) && touch_y >= y && touch_y <= (y + h);
}

static int drag_box(int x, int y, int w, int h) {
    return touch_down && touch_x >= x && touch_x <= (x + w) && touch_y >= y && touch_y <= (y + h);
}

#ifdef __APPLE__
static int init_fb(void) { return mac_init_window(W, H, "ApacheOS - BMW Panoramic iDrive X (macOS Preview)"); }
static void init_inputs(void) { touch_fd = 1; kpd_fd = 1; }
static void poll_inputs(void) {
    touch_just_pressed = 0;
    prev_touch_down = touch_down;
    prev_touch_x = touch_x;
    prev_touch_y = touch_y;
    int r = 1;
    mac_poll_inputs(&touch_x, &touch_y, &touch_down, &r);
    if (!r) running = 0;
    if (touch_down && !prev_touch_down) touch_just_pressed = 1;
}
static void present_fb(void) { mac_present_fb(backbuf, W, H); }
#else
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
        } else if (strstr(name, "mtk-kpd")) {
            kpd_fd = fd;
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
#endif

/* Floating Top-Right BMW iDrive 8.5 Status Cluster */
static void draw_top_status(int bat_pct, float temp_c) {
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char s[32];
    snprintf(s, sizeof(s), "%.0fC", temp_c);
    draw_text_sz(786, 18, s, COL_SILVER, 15.0f);

    draw_icon_mask(832, 18, 16, icon_wifi_16, COL_SILVER, 225);
    draw_icon_mask(858, 18, 16, icon_bt_16, COL_SILVER, 225);

    /* Clean battery pill */
    snprintf(s, sizeof(s), "%d%%", bat_pct);
    draw_text_sz(888, 18, s, COL_SILVER, 15.0f);

    snprintf(s, sizeof(s), "%02d:%02d", tm ? tm->tm_hour : 10, tm ? tm->tm_min : 59);
    draw_text_sz(946, 18, s, COL_WHITE, 15.0f);
}

/* Bottom BMW iDrive 8.5 Climate & App Dock Bar */
static void draw_bottom_dock(void) {
    for (int y = 516; y < H; y++) {
        uint8_t a = (uint8_t)(226 + ((y - 516) * 26) / (H - 516));
        fill_rect_alpha(0, y, W, 1, 0xFF06090F, a);
    }
    fill_rect_alpha(0, 516, W, 1, COL_WHITE, 28);

    /* Left Driver Climate Control: - 21.0° + */
    draw_text_sz(68, 536, "-", COL_SILVER, 22.0f);
    char t1[16]; snprintf(t1, sizeof(t1), "%.1f", climate_left);
    draw_text_centered(122, 540, t1, COL_WHITE, 18.0f);
    draw_aa_arc(146, 543, 3, 1, 0.0f, 360.0f, COL_SILVER, COL_SILVER, 220);
    draw_text_sz(164, 536, "+", COL_SILVER, 22.0f);
    fill_grad_h_pill(66, 574, 114, 3, COL_CYAN, COL_M_RED);
    if (hit_box(48, 522, 48, 62)) { climate_left -= 0.5f; if (climate_left < 16.0f) climate_left = 16.0f; }
    if (hit_box(152, 522, 48, 62)) { climate_left += 0.5f; if (climate_left > 28.0f) climate_left = 28.0f; }

    /* Center: 6 Monochrome Baked Vector Icons with subtle under-glow & pill */
    int start_x = 302;
    const int targets[6] = {VIEW_MEDIA, VIEW_HOME, VIEW_SPORT, VIEW_APPS, VIEW_SYSTEM, VIEW_VEHICLE};
    for (int i = 0; i < 6; i++) {
        int ix = start_x + i * 70;
        int iy = 532;
        int active = (current_view == targets[i]);
        if (active) {
            draw_circle_aa(ix + 24, iy + 22, 20.0f, COL_BMW_GLOW, 26);
            fill_grad_h_pill(ix + 13, 591, 22, 3, COL_BMW_GLOW, COL_WHITE);
        }
        draw_dock_icon(ix + 24, iy + 22, i, active ? COL_WHITE : COL_SILVER, active ? 255 : 145);
        if (hit_box(ix, iy - 6, 52, 60)) current_view = targets[i];
    }

    /* Right Passenger Climate Control: - 20.5° + */
    draw_text_sz(838, 536, "-", COL_SILVER, 22.0f);
    char t2[16]; snprintf(t2, sizeof(t2), "%.1f", climate_right);
    draw_text_centered(892, 540, t2, COL_WHITE, 18.0f);
    draw_aa_arc(916, 543, 3, 1, 0.0f, 360.0f, COL_SILVER, COL_SILVER, 220);
    draw_text_sz(934, 536, "+", COL_SILVER, 22.0f);
    fill_grad_h_pill(836, 574, 114, 3, COL_CYAN, COL_M_RED);
    if (hit_box(818, 522, 48, 62)) { climate_right -= 0.5f; if (climate_right < 16.0f) climate_right = 16.0f; }
    if (hit_box(922, 522, 48, 62)) { climate_right += 0.5f; if (climate_right > 28.0f) climate_right = 28.0f; }
}

/* HOME VIEW: Full-screen 3D Map + QuickSelect Sapphire-Obsidian Glass Stack */
static void render_home(int bat_pct, unsigned long free_mb, unsigned long total_mb) {
    if (touch_down && prev_touch_down && touch_x > 380 && touch_y < 516) {
        map_cruise = 0;
        map_cam_x -= (float)(touch_x - prev_touch_x) * 0.8f;
        map_cam_y -= (float)(touch_y - prev_touch_y) * 0.8f;
    }

    /* QuickSelect vertical page indicator dots on far left */
    fill_rounded_pill(10, 244, 4, 18, 2, COL_WHITE, 230);
    draw_circle_aa(12, 272, 2.0f, COL_SILVER, 110);
    draw_circle_aa(12, 284, 2.0f, COL_SILVER, 110);

    /* Card 1 (Top-Left): Turn-by-Turn / xDrive Live Glass Card */
    if (show_assist_card) {
        draw_idrive_3d_card(24, 52, 336, 200, 20, 0xFF101928, 0xFF080D16, 218, COL_CARD_BORDER, 0);

        /* Luminous BMW Blue turn-right badge */
        fill_rounded_pill(42, 72, 46, 46, 13, 0xFF172C4D, 235);
        draw_icon_mask(51, 81, 28, icon_turn_right_28, COL_WHITE, 255);

        draw_text_sz(100, 72, "250 m", COL_WHITE, 26.0f);
        draw_text_sz(100, 102, "Champs-Elysees", COL_SILVER, 13.0f);
        draw_text_sz(336, 68, "x", COL_MUTED, 15.0f);
        if (hit_box(324, 58, 36, 36)) show_assist_card = 0;

        /* Route progress bar */
        fill_rounded_pill(42, 138, 300, 3, 1, 0xFF1B2638, 220);
        fill_rounded_pill(42, 138, 178, 3, 1, COL_BMW_SKY, 245);

        float spd = map_cruise ? (42.0f + 24.0f * sinf(anim_phase * 0.8f)) : 0.0f;
        char eta[48];
        snprintf(eta, sizeof(eta), "xDRIVE  |  14 min  |  8.4 km");
        draw_text_sz(42, 154, eta, COL_SILVER, 13.0f);

        /* Subtle 1px divider */
        fill_rect_alpha(42, 188, 300, 1, COL_WHITE, 20);

        unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
        char sub[64];
        snprintf(sub, sizeof(sub), "%d km/h   |   BAT %d%%   |   %lu MB", (int)spd, bat_pct, used_mb);
        draw_text_sz(42, 206, sub, COL_SILVER, 13.0f);

        if (hit_box(24, 120, 300, 120)) current_view = VIEW_SPORT;
    }

    /* Card 2 (Bottom-Left): Spotify Media Glass Card */
    draw_idrive_3d_card(24, 268, 336, 200, 20, 0xFF101928, 0xFF080D16, 218, COL_CARD_BORDER, 0);

    /* Pre-baked Studio Album Cover */
    draw_argb_sprite(42, 286, 84, 84, asset_album_84);

    draw_circle_aa(148, 297, 4.5f, COL_GREEN, 255);
    draw_text_sz(158, 289, "SPOTIFY", COL_SILVER, 11.0f);
    draw_text_sz(142, 312, tracks[media_track], COL_WHITE, 18.0f);
    draw_text_sz(142, 338, artists[media_track], COL_SILVER, 13.0f);

    /* Progress bar */
    fill_rounded_pill(142, 366, 198, 3, 1, 0xFF1E293B, 220);
    fill_rounded_pill(142, 366, (int)(198 * media_progress), 3, 1, COL_GREEN, 245);

    /* Crisp Media Controls */
    fill_rect_alpha(42, 388, 300, 1, COL_WHITE, 20);
    draw_icon_media(92, 428, 0, COL_SILVER);
    draw_circle_aa(192, 428, 19.0f, 0xFF1A2538, 235);
    draw_aa_arc(192, 428, 19, 1, 0.0f, 360.0f, COL_WHITE, COL_WHITE, 35);
    draw_icon_media(192, 428, media_playing ? 1 : 2, COL_WHITE);
    draw_icon_media(292, 428, 3, COL_SILVER);

    if (hit_box(58, 404, 68, 48)) { media_track = (media_track + 3) % 4; media_progress = 0.0f; }
    if (hit_box(158, 404, 68, 48)) media_playing = !media_playing;
    if (hit_box(258, 404, 68, 48)) { media_track = (media_track + 1) % 4; media_progress = 0.0f; }
}

/* SPORT VIEW: Dual-Pod M-Sport / xDrive Cluster */
static void render_sport(float temp_c) {
    draw_idrive_3d_card(32, 50, 960, 452, 22, 0xFF0E1522, 0xFF070B12, 232, COL_CARD_BORDER, 0);
    /* Subtle M-Sport tri-color top bar */
    fill_rect(64, 50, 42, 3, COL_CYAN);
    fill_rect(106, 50, 42, 3, COL_BMW_BLUE);
    fill_rect(148, 50, 42, 3, COL_M_RED);
    draw_text_sz(64, 72, "BMW xDRIVE  |  M-SPORT TELEMETRY", COL_SILVER, 15.0f);

    float spd = map_cruise ? (42.0f + 78.0f * (0.5f + 0.5f * sinf(anim_phase * 0.9f))) : 0.0f;
    float rpm = map_cruise ? (1.8f + 6.2f * (0.5f + 0.5f * sinf(anim_phase * 1.1f))) : 0.8f;

    /* Left Speedometer Pod with concentric ring, radial ticks, numeric scale & glowing tip */
    int lx = 256, ly = 264;
    draw_aa_arc(lx, ly, 136, 14, 135.0f, 405.0f, 0xFF151E2C, 0xFF151E2C, 255);
    draw_aa_arc(lx, ly, 102, 1, 135.0f, 405.0f, COL_WHITE, COL_WHITE, 20);
    float spd_end = 135.0f + (spd / 200.0f) * 270.0f;
    draw_aa_arc(lx, ly, 136, 14, 135.0f, spd_end, COL_BMW_SKY, COL_CYAN, 255);
    float spd_rad = spd_end * 3.14159265f / 180.0f;
    draw_circle_aa(lx + (int)(cosf(spd_rad) * 129.0f), ly + (int)(sinf(spd_rad) * 129.0f), 9.0f, COL_CYAN, 110);
    draw_circle_aa(lx + (int)(cosf(spd_rad) * 129.0f), ly + (int)(sinf(spd_rad) * 129.0f), 4.0f, COL_WHITE, 245);
    for (int t = 0; t <= 10; t++) {
        float ang = (135.0f + t * 27.0f) * 3.14159265f / 180.0f;
        draw_line_aa(lx + (int)(cosf(ang) * 108.0f), ly + (int)(sinf(ang) * 108.0f),
                     lx + (int)(cosf(ang) * 116.0f), ly + (int)(sinf(ang) * 116.0f), 1.6f, COL_MUTED, 190);
        if (t % 2 == 0) {
            char nl[8]; snprintf(nl, sizeof(nl), "%d", t * 20);
            draw_text_centered(lx + (int)(cosf(ang) * 90.0f), ly + (int)(sinf(ang) * 90.0f) - 6, nl, COL_MUTED, 11.0f);
        }
    }
    char sb[16]; snprintf(sb, sizeof(sb), "%d", (int)spd);
    draw_text_centered(lx, ly - 36, sb, COL_WHITE, 60.0f);
    draw_text_centered(lx, ly + 36, "KM/H", COL_SILVER, 15.0f);

    /* Right Tachometer Pod with radial ticks, numeric scale & glowing tip */
    int rx = 768, ry = 264;
    draw_aa_arc(rx, ry, 136, 14, 135.0f, 405.0f, 0xFF151E2C, 0xFF151E2C, 255);
    draw_aa_arc(rx, ry, 102, 1, 135.0f, 405.0f, COL_WHITE, COL_WHITE, 20);
    float rpm_end = 135.0f + (rpm / 8.0f) * 270.0f;
    uint32_t rpm_tip = rpm > 6.5f ? COL_M_RED : COL_AMBER;
    draw_aa_arc(rx, ry, 136, 14, 135.0f, rpm_end, COL_BMW_BLUE, rpm_tip, 255);
    float rpm_rad = rpm_end * 3.14159265f / 180.0f;
    draw_circle_aa(rx + (int)(cosf(rpm_rad) * 129.0f), ry + (int)(sinf(rpm_rad) * 129.0f), 9.0f, rpm_tip, 110);
    draw_circle_aa(rx + (int)(cosf(rpm_rad) * 129.0f), ry + (int)(sinf(rpm_rad) * 129.0f), 4.0f, COL_WHITE, 245);
    for (int t = 0; t <= 8; t++) {
        float ang = (135.0f + t * 33.75f) * 3.14159265f / 180.0f;
        draw_line_aa(rx + (int)(cosf(ang) * 108.0f), ry + (int)(sinf(ang) * 108.0f),
                     rx + (int)(cosf(ang) * 116.0f), ry + (int)(sinf(ang) * 116.0f), 1.6f, t >= 7 ? COL_M_RED : COL_MUTED, 210);
        char nl[8]; snprintf(nl, sizeof(nl), "%d", t);
        draw_text_centered(rx + (int)(cosf(ang) * 90.0f), ry + (int)(sinf(ang) * 90.0f) - 6, nl, t >= 7 ? COL_M_RED : COL_MUTED, 11.0f);
    }
    char rb[16]; snprintf(rb, sizeof(rb), "%.1f", rpm);
    draw_text_centered(rx, ry - 36, rb, COL_WHITE, 60.0f);
    draw_text_centered(rx, ry + 36, "x1000 RPM", COL_SILVER, 15.0f);

    /* Center Gear & Live xDrive Torque Split */
    int gear = 1 + (int)(spd / 26.0f); if (gear > 8) gear = 8;
    char gb[8]; snprintf(gb, sizeof(gb), "D%d", map_cruise ? gear : 0);
    draw_idrive_3d_card(446, 156, 132, 134, 18, 0xFF121C2C, 0xFF0A1019, 228, mode_colors[ride_mode], 1);
    draw_text_centered(512, 174, "xDRIVE", COL_SILVER, 13.0f);
    draw_text_centered(512, 204, map_cruise ? gb : "P", COL_WHITE, 34.0f);

    int rear_pct = 55 + (int)(15.0f * sinf(anim_phase * 0.9f));
    int front_pct = 100 - rear_pct;
    char tq[32]; snprintf(tq, sizeof(tq), "F %d%%  |  R %d%%", front_pct, rear_pct);
    draw_text_centered(512, 310, tq, COL_SILVER, 13.0f);
    fill_rounded_pill(446, 334, 132, 5, 2, 0xFF1A2538, 220);
    fill_rounded_pill(446, 334, (132 * front_pct) / 100, 5, 2, COL_BMW_SKY, 240);

    int secs = lap_ms / 1000;
    char lstr[64]; snprintf(lstr, sizeof(lstr), "LAP %02d:%02d.%02d   |   TEMP %.1fC", secs / 60, secs % 60, (lap_ms % 1000) / 10, temp_c);
    draw_text_sz(64, 444, lstr, COL_WHITE, 18.0f);
    draw_frosted_card(658, 430, 144, 48, 14, 0xFF141D2B, 0xFF0C121C, 220, lap_running ? COL_M_RED : COL_GREEN, 1);
    draw_text_centered(730, 445, lap_running ? "STOP" : "START LAP", COL_WHITE, 15.0f);
    if (hit_box(658, 430, 144, 48)) lap_running = !lap_running;
    draw_frosted_card(818, 430, 130, 48, 14, 0xFF141D2B, 0xFF0C121C, 220, COL_CARD_BORDER, 0);
    draw_text_centered(883, 445, "RESET", COL_SILVER, 15.0f);
    if (hit_box(818, 430, 130, 48)) { lap_running = 0; lap_ms = 0; }
}

/* MEDIA VIEW */
static void render_media(void) {
    draw_idrive_3d_card(32, 50, 960, 452, 22, 0xFF0D131D, 0xFF080B12, 228, COL_CARD_BORDER, 0);
    draw_text_sz(68, 74, "CONNECTED MEDIA", COL_SILVER, 15.0f);
    /* 2x scaled pre-baked studio album art (168x168) */
    for (int sy = 0; sy < 168; sy++) {
        for (int sx = 0; sx < 168; sx++) {
            uint32_t c = asset_album_84[(sy >> 1) * 84 + (sx >> 1)];
            uint8_t a = (uint8_t)(c >> 24);
            if (a > 2) blend_px(88 + sx, 138 + sy, c | 0xFF000000u, a);
        }
    }
    draw_text_sz(304, 140, tracks[media_track], COL_WHITE, 34.0f);
    draw_text_sz(304, 188, artists[media_track], COL_SILVER, 18.0f);
    for (int b = 0; b < 24; b++) {
        int bh = media_playing ? (12 + (int)(58.0f * fabsf(sinf(anim_phase * 3.4f + b * 0.55f)))) : 10;
        fill_rounded_pill(304 + b * 25, 306 - bh, 13, bh, 4, b > 18 ? COL_M_RED : COL_BMW_SKY, 230);
    }
    fill_rounded_pill(304, 334, 596, 6, 3, 0xFF1D2940, 220);
    fill_rounded_pill(304, 334, (int)(596 * media_progress), 6, 3, COL_BMW_SKY, 245);
    draw_frosted_card(304, 376, 178, 60, 16, 0xFF141D2B, 0xFF0C121C, 220, COL_CARD_BORDER, 0);
    draw_text_centered(393, 397, "PREV", COL_WHITE, 18.0f);
    if (hit_box(304, 376, 178, 60)) { media_track = (media_track + 3) % 4; media_progress = 0.0f; }
    draw_frosted_card(506, 376, 192, 60, 16, 0xFF162C4E, 0xFF0E1D36, 225, COL_BMW_SKY, 1);
    draw_text_centered(602, 397, media_playing ? "PAUSE" : "PLAY", COL_WHITE, 18.0f);
    if (hit_box(506, 376, 192, 60)) media_playing = !media_playing;
    draw_frosted_card(722, 376, 178, 60, 16, 0xFF141D2B, 0xFF0C121C, 220, COL_CARD_BORDER, 0);
    draw_text_centered(811, 397, "NEXT", COL_WHITE, 18.0f);
    if (hit_box(722, 376, 178, 60)) { media_track = (media_track + 1) % 4; media_progress = 0.0f; }
}

/* APPS LAUNCHER OVERLAY */
static void render_apps(void) {
    draw_idrive_3d_card(64, 54, 896, 444, 22, 0xFF0D131D, 0xFF080B12, 232, COL_CARD_BORDER, 0);
    draw_text_sz(100, 78, "APPLICATIONS", COL_SILVER, 18.0f);
    const char *app_names[6] = {
        openauto_available ? "OpenAuto (AA)" : "Navigation",
        "xDrive Gauges", "Spotify Media", "Vehicle Status", "System Setup", "Cruise Demo"
    };
    const int targets[6] = {VIEW_HOME, VIEW_SPORT, VIEW_MEDIA, VIEW_VEHICLE, VIEW_SYSTEM, -1};
    for (int i = 0; i < 6; i++) {
        int col = i % 3, row = i / 3;
        int ax = 104 + col * 276, ay = 136 + row * 164;
        draw_idrive_3d_card(ax, ay, 248, 140, 18, 0xFF141D2B, 0xFF0C121C, 225, COL_CARD_BORDER, 0);
        draw_text_centered(ax + 124, ay + 58, app_names[i], COL_WHITE, 18.0f);
        if (hit_box(ax, ay, 248, 140)) {
            if (i == 0 && openauto_available) {
                FILE *f = fopen("/tmp/launch_openauto", "w");
                if (f) { fputs("1\n", f); fclose(f); }
                launch_openauto = 1;
                running = 0;
            } else if (targets[i] >= 0) {
                current_view = targets[i];
            } else {
                map_cruise = !map_cruise;
                current_view = VIEW_HOME;
            }
        }
    }
}

/* VEHICLE TELEMETRY VIEW */
static void render_vehicle(int bat_pct, int volt_mv, int curr_ma, float temp_c,
                           long uptime_s, unsigned long free_mb, unsigned long total_mb) {
    draw_idrive_3d_card(32, 50, 960, 452, 22, 0xFF0D131D, 0xFF080B12, 228, COL_CARD_BORDER, 0);
    draw_text_sz(68, 74, "BMW xDRIVE  |  VEHICLE & KERNEL DIAGNOSTICS", COL_SILVER, 15.0f);

    /* Studio-lit Top-Down 3D Car Render on Right */
    draw_argb_sprite(626, 134, 320, 170, asset_car_320x170);
    draw_frosted_card(646, 336, 280, 112, 16, 0xFF121B29, 0xFF0A0F18, 220, COL_CARD_BORDER, 0);
    draw_text_centered(786, 356, "xDRIVE AWD  |  NOMINAL", COL_GREEN, 15.0f);
    char vt[64];
    snprintf(vt, sizeof(vt), "MODE: %s   |   %.1f C", mode_names[ride_mode], temp_c);
    draw_text_centered(786, 392, vt, COL_SILVER, 15.0f);

    char b[128];
    unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
    snprintf(b, sizeof(b), "BATTERY:  %d%%  |  %d mV  |  %d mA", bat_pct, volt_mv, curr_ma);
    draw_text_sz(68, 134, b, COL_GREEN, 18.0f);
    snprintf(b, sizeof(b), "RAM USED: %lu MB / %lu MB", used_mb, total_mb);
    draw_text_sz(68, 184, b, COL_WHITE, 18.0f);
    snprintf(b, sizeof(b), "KERNEL:   4.4.146+ armv7l  |  %ld s", uptime_s);
    draw_text_sz(68, 232, b, COL_SILVER, 15.0f);
    snprintf(b, sizeof(b), "DISPLAY:  1024x600 RGBA_8888 (mtkfb)");
    draw_text_sz(68, 278, b, COL_SILVER, 15.0f);
    snprintf(b, sizeof(b), "INPUTS:   %s  |  %s", touch_fd >= 0 ? "gt9xx Touch" : "No Touch", kpd_fd >= 0 ? "mtk-kpd" : "No Keys");
    draw_text_sz(68, 324, b, COL_CYAN, 15.0f);
    snprintf(b, sizeof(b), "WIRELESS: Wi-Fi AP + BT Android Auto");
    draw_text_sz(68, 370, b, COL_SILVER, 15.0f);
    snprintf(b, sizeof(b), "AUDIO:    mt-snd-card (/dev/snd/pcmC0D0p)");
    draw_text_sz(68, 416, b, COL_AMBER, 15.0f);
}

/* SYSTEM SETTINGS VIEW */
static void render_system(void) {
    draw_idrive_3d_card(32, 50, 960, 452, 22, 0xFF0D131D, 0xFF080B12, 228, COL_CARD_BORDER, 0);
    draw_text_sz(68, 74, "SYSTEM SETTINGS", COL_SILVER, 15.0f);
    char bbuf[64]; snprintf(bbuf, sizeof(bbuf), "DISPLAY BRIGHTNESS: %d%%", (brightness_level * 100) / 255);
    draw_text_sz(68, 128, bbuf, COL_WHITE, 18.0f);
    int sx = 68, sy = 166, sw = 888, sh = 42;
    draw_frosted_card(sx, sy, sw, sh, 12, 0xFF141D2B, 0xFF0C121C, 220, COL_CARD_BORDER, 0);
    int fill = ((brightness_level - 20) * (sw - 8)) / (255 - 20); if (fill < 16) fill = 16;
    fill_rounded_pill(sx + 4, sy + 4, fill, sh - 8, 10, COL_BMW_SKY, 230);
    if (drag_box(sx, sy - 12, sw, sh + 24)) write_brightness(20 + ((touch_x - sx) * (255 - 20)) / sw);

    draw_text_sz(68, 240, "xDRIVE DRIVING MODE", COL_SILVER, 15.0f);
    for (int m = 0; m < 4; m++) {
        int mx = 68 + m * 226, my = 272;
        int active = (ride_mode == m);
        draw_idrive_3d_card(mx, my, 210, 68, 16, 0xFF141D2B, 0xFF0C121C, 220, active ? mode_colors[m] : COL_CARD_BORDER, active ? 1 : 0);
        draw_text_centered(mx + 105, my + 24, mode_names[m], active ? mode_colors[m] : COL_SILVER, 18.0f);
        if (hit_box(mx, my, 210, 68)) ride_mode = m;
    }

    draw_frosted_card(68, 388, 260, 72, 16, 0xFF142238, 0xFF0C1524, 230, COL_BMW_SKY, 1);
    draw_text_centered(198, 414, "REBOOT SYSTEM", COL_WHITE, 18.0f);
#ifndef __APPLE__
    if (hit_box(68, 388, 260, 72)) { sync(); reboot(RB_AUTOBOOT); }
#endif

    draw_frosted_card(352, 388, 260, 72, 16, 0xFF3A1016, 0xFF22090D, 230, COL_M_RED, 1);
    draw_text_centered(482, 414, "POWER OFF", COL_WHITE, 18.0f);
#ifndef __APPLE__
    if (hit_box(352, 388, 260, 72)) { sync(); reboot(RB_POWER_OFF); }
#else
    if (hit_box(352, 388, 260, 72)) { running = 0; }
#endif
}

int main(void) {
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    if (init_fb() < 0) return 1;
    init_inputs();
    init_font();
    init_aa_ipc();
    openauto_available = (access("/mnt/openauto/usr/local/bin/autoapp", X_OK) == 0);
    write_brightness(225);

    int aa_poll_div = 0;
    while (running) {
        if (!aa_shm && (++aa_poll_div % 30) == 0) init_aa_ipc();
        poll_inputs();
        anim_phase += 0.016f;
        if (map_cruise) map_cam_y -= 0.6f;
        if (media_playing) {
            media_progress += 0.0008f;
            if (media_progress > 1.0f) { media_progress = 0.0f; media_track = (media_track + 1) % 4; }
        }
        if (lap_running) lap_ms += 16;

#ifdef __APPLE__
        int bat_pct = 86;
        int volt_uv = 4120000;
        int curr_ua = 420000;
        int temp_d = 190;
        unsigned long total_mb = 906;
        unsigned long free_mb = 778;
        long uptime_s = (long)anim_phase;
#else
        int bat_pct = read_sysfs_int("/sys/class/power_supply/battery/capacity", 0);
        int volt_uv = read_sysfs_int("/sys/class/power_supply/battery/voltage_now", 0);
        int curr_ua = read_sysfs_int("/sys/class/power_supply/battery/current_now", 0);
        int temp_d = read_sysfs_int("/sys/class/power_supply/battery/temp", 300);

        struct sysinfo si;
        sysinfo(&si);
        unsigned long total_mb = (si.totalram * si.mem_unit) / (1024 * 1024);
        unsigned long free_mb = ((si.freeram + si.bufferram) * si.mem_unit) / (1024 * 1024);
        long uptime_s = si.uptime;
#endif

        int aa_live = (aa_shm && aa_shm->magic == AA_SHM_MAGIC && aa_shm->active == 1);
        render_idrive_x_map();

        if (aa_live && aa_fullscreen) {
            /* Fullscreen Android Auto with floating BMW return pill */
            if (hit_box(884, 14, 126, 36)) {
                aa_fullscreen = 0;
            } else {
                if (touch_just_pressed) aa_send_touch(0, touch_x, touch_y);
                else if (touch_down && (touch_x != prev_touch_x || touch_y != prev_touch_y)) aa_send_touch(2, touch_x, touch_y);
                else if (!touch_down && prev_touch_down) aa_send_touch(1, touch_x, touch_y);
            }
            draw_frosted_card(884, 14, 126, 36, 18, 0xFF0A1D42, 0xFF06122B, 220, COL_BMW_SKY, 0);
            draw_text_centered(947, 25, "BMW iDrive", COL_WHITE, 13.5f);
        } else {
            draw_top_status(bat_pct, temp_d / 10.0f);

            if (current_view == VIEW_HOME) render_home(bat_pct, free_mb, total_mb);
            else if (current_view == VIEW_SPORT) render_sport(temp_d / 10.0f);
            else if (current_view == VIEW_MEDIA) render_media();
            else if (current_view == VIEW_APPS) render_apps();
            else if (current_view == VIEW_VEHICLE) render_vehicle(bat_pct, volt_uv / 1000, curr_ua / 1000, temp_d / 10.0f, uptime_s, free_mb, total_mb);
            else render_system();

            if (openauto_available) {
                draw_frosted_card(748, 14, 124, 34, 17, 0xFF0A2A42, 0xFF071A2E, 225, COL_BMW_SKY, 0);
                draw_text_centered(810, 24, "OPENAUTO", COL_BMW_GLOW, 13.0f);
                if (hit_box(748, 14, 124, 34)) {
                    FILE *f = fopen("/tmp/launch_openauto", "w");
                    if (f) { fputs("1\n", f); fclose(f); }
                    launch_openauto = 1;
                    running = 0;
                }
            } else if (aa_live) {
                draw_frosted_card(748, 14, 124, 34, 17, 0xFF0A2A42, 0xFF071A2E, 225, COL_BMW_SKY, 0);
                draw_text_centered(810, 24, "AA FULL", COL_BMW_GLOW, 13.0f);
                if (hit_box(748, 14, 124, 34)) aa_fullscreen = 1;
            }

            draw_bottom_dock();
        }
        present_fb();
        usleep(16000);
    }

#ifndef __APPLE__
    if (touch_fd >= 0) close(touch_fd);
    if (kpd_fd >= 0 && kpd_fd != touch_fd) close(kpd_fd);
    if (fb_mem && fb_mem != MAP_FAILED) munmap(fb_mem, fb_size);
    if (fb_fd >= 0) close(fb_fd);
#endif
    return launch_openauto ? 42 : 0;
}

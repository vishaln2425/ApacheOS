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

#define W 1024
#define H 600

/* Authentic BMW iDrive X / xDrive Color Palette */
#define COL_MAP_GROUND   0xFF151E28
#define COL_MAP_WATER    0xFF0A2A42
#define COL_MAP_ROAD     0xFFC7D0DA
#define COL_MAP_ROAD_SEC 0xFF7B8999
#define COL_MAP_BLD_TOP  0xFF3363A3
#define COL_MAP_BLD_RIM  0xFF5690D6
#define COL_MAP_BLD_FRT  0xFF1C3C69
#define COL_MAP_BLD_SID  0xFF102442
#define COL_BMW_SKY      0xFF009DFF
#define COL_BMW_GLOW     0xFF1EB4FF
#define COL_BMW_BLUE     0xFF005AE0
#define COL_M_RED        0xFFE62028
#define COL_WHITE        0xFFF6F9FF
#define COL_SILVER       0xFFC2CDE0
#define COL_MUTED        0xFF6B7994
#define COL_GREEN        0xFF1ED760
#define COL_AMBER        0xFFFFA514
#define COL_CYAN         0xFF38D9FF
#define COL_CARD_BORDER  0xFF1E4C88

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

/* Font cache */
static stbtt_fontinfo font_info;
static int font_ready = 0;
#define NUM_FONT_SIZES 7
static const float font_sizes[NUM_FONT_SIZES] = {11.0f, 13.0f, 15.0f, 18.0f, 22.0f, 34.0f, 60.0f};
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

/* Scanline Triangle & Convex Quad Rasterizer */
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

/* Fast separable backdrop blur */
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

/*
 * BMW iDrive X 3D-Beveled Glass Card:
 * Matches the tilted 3D glass slab with a thick luminous electric-blue
 * bottom & left 3D rim/bevel, soft outer neon bloom, and diagonal azure aurora.
 */
static void draw_idrive_3d_card(int x, int y, int w, int h, int r,
                                uint32_t tint_top, uint32_t tint_bot,
                                uint8_t bg_alpha, uint32_t rim_col, int aurora_style) {
    /* Soft drop shadow + subtle bottom-left blue bloom */
    fill_rect_alpha(x + 2, y + 6, w + 4, h + 6, 0xFF010308, 85);
    blur_backdrop(x + 2, y + 2, w - 4, h - 4, 5);

    int x0 = x - 4 < 0 ? 0 : x - 4, y0 = y - 2 < 0 ? 0 : y - 2;
    int x1 = (x + w + 4) > W ? W : (x + w + 4), y1 = (y + h + 6) > H ? H : (y + h + 6);
    float fr = (float)r;

    for (int yy = y0; yy < y1; yy++) {
        float fy = (float)(yy - y) / (float)(h > 1 ? h - 1 : 1);
        uint32_t tint = lerp_col(tint_top, tint_bot, fy < 0.0f ? 0.0f : (fy > 1.0f ? 1.0f : fy));
        for (int xx = x0; xx < x1; xx++) {
            float fx = (float)(xx - x) / (float)(w > 1 ? w - 1 : 1);
            /* Signed distance to rounded rectangle */
            float cx = (float)x + w * 0.5f, cy = (float)y + h * 0.5f;
            float qx = fabsf((float)xx - cx) - (w * 0.5f - fr);
            float qy = fabsf((float)yy - cy) - (h * 0.5f - fr);
            float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
            float sdf = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f)) - fr;

            /* Outer soft blue glow along left & bottom edges */
            if (sdf > 0.5f) {
                if (sdf < 4.5f && (fx < 0.85f || fy > 0.25f)) {
                    float ga = (1.0f - (sdf - 0.5f) / 4.0f);
                    float edge_w = (fy > 0.7f ? 1.0f : 0.35f) + (fx < 0.15f ? 0.6f : 0.0f);
                    if (edge_w > 1.0f) edge_w = 1.0f;
                    blend_px(xx, yy, rim_col, (uint8_t)(ga * ga * edge_w * 90.0f));
                }
                continue;
            }

            /* 3D Extruded Bottom & Left Luminous Rim (3.5px on bottom/left, 1px subtle on top/right) */
            float rim_t = 1.1f;
            if (fy > 0.78f || fx < 0.06f) {
                float bl = 0.0f;
                if (fy > 0.85f) bl += (fy - 0.85f) / 0.15f;
                if (fx < 0.08f) bl += (0.08f - fx) / 0.08f;
                if (bl > 1.0f) bl = 1.0f;
                rim_t = 1.2f + bl * 2.8f;
            }
            if (sdf > -rim_t) {
                float cov = (sdf > -0.6f) ? (0.6f - sdf) / 1.2f : 1.0f;
                if (cov > 1.0f) cov = 1.0f;
                float bright = (fy > 0.80f || fx < 0.08f) ? 1.0f : 0.42f;
                uint32_t rc = lerp_col(0xFF1A3A66, rim_col, bright);
                blend_px(xx, yy, rc, (uint8_t)(cov * (120 + bright * 135)));
                continue;
            }

            /* Glass interior + BMW iDrive X diagonal cyan-blue aurora sweep */
            uint32_t c = tint;
            if (aurora_style == 1) {
                float gx = (fx - 0.38f) / 0.50f;
                float gy = (fy - 0.44f) / 0.56f;
                float g2 = gx * gx + gy * gy;
                if (g2 < 1.0f) {
                    float wgt = (1.0f - g2) * (1.0f - g2) * 0.82f;
                    c = lerp_col(c, 0xFF28A9FF, wgt);
                }
            } else if (aurora_style == 2) {
                float gx = (fx - 0.25f) / 0.60f;
                float gy = (fy - 0.82f) / 0.55f;
                float g2 = gx * gx + gy * gy;
                if (g2 < 1.0f) {
                    float wgt = (1.0f - g2) * (1.0f - g2) * 0.45f;
                    c = lerp_col(c, 0xFF0E68D9, wgt);
                }
            }
            blend_px(xx, yy, c, bg_alpha);
        }
    }
}

static void draw_frosted_card(int x, int y, int w, int h, int r,
                              uint32_t tint_top, uint32_t tint_bot,
                              uint8_t bg_alpha, uint32_t border_col, int azure_glow) {
    draw_idrive_3d_card(x, y, w, h, r, tint_top, tint_bot, bg_alpha, border_col, azure_glow ? 1 : 0);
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

/* Crisp BMW iDrive X Vector Icons */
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

static void draw_dock_icon(int cx, int cy, int idx, uint32_t col) {
    if (idx == 0) { /* Music Note (like BMW dock icon 1) */
        draw_circle_aa(cx - 4, cy + 5, 3.2f, col, 245);
        draw_circle_aa(cx + 5, cy + 3, 3.2f, col, 245);
        draw_line_aa(cx - 1, cy + 5, cx - 1, cy - 6, 2.0f, col, 245);
        draw_line_aa(cx + 8, cy + 3, cx + 8, cy - 8, 2.0f, col, 245);
        draw_line_aa(cx - 1, cy - 6, cx + 8, cy - 8, 2.8f, col, 245);
    } else if (idx == 1) { /* Navigation / Media Triangle (like BMW dock icon 2) */
        fill_tri(cx - 5, cy - 8, cx + 8, cy, cx - 5, cy + 8, col);
    } else if (idx == 2) { /* Phone Handset (like BMW dock icon 3) */
        draw_aa_arc(cx + 2, cy - 2, 10, 3, 125.0f, 225.0f, col, col, 245);
        draw_circle_aa(cx - 5, cy - 6, 2.5f, col, 245);
        draw_circle_aa(cx + 5, cy + 5, 2.5f, col, 245);
    } else if (idx == 3) { /* Apps 2x2 Grid (like BMW dock icon 4) */
        fill_rounded_pill(cx - 8, cy - 8, 6, 6, 1, col, 245);
        fill_rounded_pill(cx + 2, cy - 8, 6, 6, 1, col, 245);
        fill_rounded_pill(cx - 8, cy + 2, 6, 6, 1, col, 245);
        fill_rounded_pill(cx + 2, cy + 2, 6, 6, 1, col, 245);
    } else if (idx == 4) { /* Climate Fan / Sport (like BMW dock icon 5) */
        draw_circle_aa(cx, cy, 2.5f, col, 245);
        draw_line_aa(cx, cy - 9, cx, cy + 9, 2.2f, col, 235);
        draw_line_aa(cx - 8, cy - 4, cx + 8, cy + 4, 2.2f, col, 235);
        draw_line_aa(cx - 8, cy + 4, cx + 8, cy - 4, 2.2f, col, 235);
    } else { /* Car / Vehicle Silhouette (like BMW dock icon 6) */
        fill_rounded_pill(cx - 11, cy - 1, 22, 7, 3, col, 240);
        fill_rounded_pill(cx - 6, cy - 6, 12, 6, 3, col, 240);
        draw_circle_aa(cx - 6, cy + 6, 2.8f, 0xFF060A12, 255);
        draw_circle_aa(cx + 6, cy + 6, 2.8f, 0xFF060A12, 255);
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

    if (tx0 > x0 || x3 > x0) fill_quad(x0, y0, x3, y3, tx3, ty3, tx0, ty0, COL_MAP_BLD_SID);
    if (x1 > tx1 || x2 > x1) fill_quad(x1, y1, x2, y2, tx2, ty2, tx1, ty1, COL_MAP_BLD_SID);
    fill_quad(x3, y3, x2, y2, tx2, ty2, tx3, ty3, COL_MAP_BLD_FRT);
    fill_quad(tx0, ty0, tx1, ty1, tx2, ty2, tx3, ty3, COL_MAP_BLD_TOP);
    draw_line_aa(tx0, ty0, tx1, ty1, 1.0f, COL_MAP_BLD_RIM, 170);
}

static void render_idrive_x_map(void) {
    /* If Android Auto H.264 projection is active, blit live 1024x600 BGRA frame */
    if (aa_shm && aa_shm->magic == AA_SHM_MAGIC && aa_shm->active == 1) {
        memcpy(backbuf, aa_shm->pixels, (size_t)W * H * sizeof(uint32_t));
        return;
    }

    /* Deep Mediterranean sea on left + dark slate terrain on right */
    for (int y = 0; y < H; y++) {
        float fy = (float)y / (float)H;
        uint32_t row_c = lerp_col(0xFF0E1620, COL_MAP_GROUND, fy);
        int coast_x = 425 - (int)(135.0f * sinf(fy * 2.1f + 0.5f));
        uint32_t *row = &backbuf[y * W];
        for (int x = 0; x < W; x++) {
            if (x < coast_x) {
                row[x] = lerp_col(0xFF07233B, COL_MAP_WATER, fy);
            } else {
                row[x] = row_c;
            }
        }
    }

    /* Organic branching neighborhood streets (like Cote d'Azur in BMW iDrive X) */
    float prev_x = -9999.0f, prev_y = -9999.0f;
    for (int i = -16; i <= 14; i++) {
        float wy = (float)i * 18.0f;
        float wphase = wy + map_cam_y;
        float wx = 40.0f + 90.0f * sinf(wphase * 0.0085f) + 20.0f * cosf(wphase * 0.015f);
        int sx, sy;
        if (project_map(wx, wy, 0.0f, &sx, &sy)) {
            if (prev_x > -9000.0f) {
                /* Secondary coastal/hillside spur roads */
                if (i % 4 == 0) {
                    int bx, by;
                    float bwx = wx + ((i % 8 == 0) ? 160.0f : -130.0f);
                    if (project_map(bwx, wy - 28.0f, 0.0f, &bx, &by)) {
                        draw_line_aa(sx, sy, bx, by, 4.5f, COL_MAP_ROAD_SEC, 210);
                    }
                }
                /* Main silver arterial road + glowing active route */
                draw_line_aa((int)prev_x, (int)prev_y, sx, sy, 8.0f, COL_MAP_ROAD, 240);
                if (wy <= 95.0f && wy >= -120.0f) {
                    draw_line_aa((int)prev_x, (int)prev_y, sx, sy, 3.5f, COL_BMW_SKY, 225);
                }
            }
            prev_x = (float)sx;
            prev_y = (float)sy;
        }
    }

    /* Tightly clustered 3D Blue-Slate City Blocks */
    float bscroll = fmodf(map_cam_y, 58.0f);
    int base_row = (int)floorf(map_cam_y / 58.0f);
    for (int row = -5; row <= 3; row++) {
        float wy = (float)row * 58.0f - bscroll;
        int world_r = base_row + row;
        for (int col = -2; col <= 6; col++) {
            float wx = -45.0f + (float)col * 64.0f;
            float wphase = wy + map_cam_y;
            float road_x = 40.0f + 90.0f * sinf(wphase * 0.0085f);
            if (fabsf(wx - road_x) < 48.0f) continue;
            float bw = 38.0f + (float)(((abs(world_r * 3 + col * 5)) % 3) * 6);
            float bd = 34.0f + (float)(((abs(world_r * 5 + col * 2)) % 3) * 6);
            float bh = 14.0f + (float)(((abs(world_r * 7 + col * 13)) % 6) * 7);
            draw_3d_building(wx, wy, bw, bd, bh);
        }
    }

    /* Street label pill ("Cote d'Azur" in BMW iDrive X) */
    fill_rounded_pill(640, 86, 118, 22, 10, 0xFF0A1422, 220);
    draw_text_centered(699, 91, "Cote d'Azur", COL_SILVER, 11.0f);

    /* Glowing BMW Blue 3D Navigation Arrow (bottom-center-right like photo) */
    int ax = 640, ay = 436;
    draw_circle_aa(ax, ay + 2, 28.0f, COL_BMW_SKY, 38);
    draw_circle_aa(ax, ay + 2, 16.0f, COL_BMW_SKY, 65);
    fill_tri(ax, ay - 20, ax - 17, ay + 14, ax, ay + 4, COL_BMW_SKY);
    fill_tri(ax, ay - 20, ax + 17, ay + 14, ax, ay + 4, 0xFF47CCFF);
    draw_line_aa(ax - 16, ay + 13, ax, ay + 4, 2.0f, COL_WHITE, 230);
    draw_line_aa(ax + 16, ay + 13, ax, ay + 4, 2.0f, COL_WHITE, 230);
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

/* Floating Top-Right BMW iDrive X Status Cluster (full-bleed map underneath, matches photo!) */
static void draw_top_status(int bat_pct, float temp_c) {
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char s[64];
    snprintf(s, sizeof(s), "%.0fC    BT    %d%%    %02d:%02d",
             temp_c, bat_pct, tm ? tm->tm_hour : 10, tm ? tm->tm_min : 59);
    draw_text_sz(748, 22, s, COL_WHITE, 15.0f);
}

/* Bottom BMW iDrive X Climate & Media Dock Bar (exact match to photo) */
static void draw_bottom_dock(void) {
    for (int y = 512; y < H; y++) {
        uint8_t a = (uint8_t)(155 + ((y - 512) * 95) / (H - 512));
        fill_rect_alpha(0, y, W, 1, 0xFF060B12, a);
    }

    /* Left Climate Control: - 21.0° + with glowing 3D blue-to-red pill bar */
    draw_text_sz(64, 536, "-", COL_SILVER, 22.0f);
    char t1[16]; snprintf(t1, sizeof(t1), "%.1f", climate_left);
    draw_text_centered(140, 538, t1, COL_WHITE, 18.0f);
    draw_text_sz(206, 536, "+", COL_SILVER, 22.0f);
    fill_grad_h_pill(72, 574, 140, 4, COL_BMW_SKY, COL_M_RED);
    if (hit_box(46, 522, 50, 62)) { climate_left -= 0.5f; if (climate_left < 16.0f) climate_left = 16.0f; }
    if (hit_box(192, 522, 50, 62)) { climate_left += 0.5f; if (climate_left > 28.0f) climate_left = 28.0f; }

    /* Center: 6 Refined BMW iDrive X Vector Icons (no boxy square borders) */
    int start_x = 304;
    const int targets[6] = {VIEW_MEDIA, VIEW_HOME, VIEW_SPORT, VIEW_APPS, VIEW_SYSTEM, VIEW_VEHICLE};
    for (int i = 0; i < 6; i++) {
        int ix = start_x + i * 68;
        int iy = 532;
        int active = (current_view == targets[i]);
        if (active) {
            draw_circle_aa(ix + 24, iy + 20, 20.0f, COL_BMW_SKY, 35);
            fill_grad_h_pill(ix + 10, iy + 42, 28, 3, COL_BMW_SKY, COL_CYAN);
        }
        draw_dock_icon(ix + 24, iy + 20, i, active ? COL_WHITE : COL_SILVER);
        if (hit_box(ix, iy - 6, 52, 56)) current_view = targets[i];
    }

    /* Right Climate Control: - 20.5° + with glowing 3D blue-to-red pill bar */
    draw_text_sz(784, 536, "-", COL_SILVER, 22.0f);
    char t2[16]; snprintf(t2, sizeof(t2), "%.1f", climate_right);
    draw_text_centered(860, 538, t2, COL_WHITE, 18.0f);
    draw_text_sz(926, 536, "+", COL_SILVER, 22.0f);
    fill_grad_h_pill(792, 574, 140, 4, COL_BMW_SKY, COL_M_RED);
    if (hit_box(768, 522, 50, 62)) { climate_right -= 0.5f; if (climate_right < 16.0f) climate_right = 16.0f; }
    if (hit_box(912, 522, 50, 62)) { climate_right += 0.5f; if (climate_right > 28.0f) climate_right = 28.0f; }
}

/* HOME VIEW: Full-screen 3D Map + Left 3D-Beveled Frosted Glass Cards */
static void render_home(int bat_pct, unsigned long free_mb, unsigned long total_mb) {
    if (touch_down && prev_touch_down && touch_x > 400 && touch_y < 512) {
        map_cruise = 0;
        map_cam_x -= (float)(touch_x - prev_touch_x) * 0.8f;
        map_cam_y -= (float)(touch_y - prev_touch_y) * 0.8f;
    }

    /* Subtle left-edge pill handle (matches white pill on far left in photo) */
    fill_rounded_pill(22, 278, 8, 22, 4, COL_SILVER, 180);

    /* Card 1 (Top-Left): Luminous Azure BMW xDrive / Park Assist 3D Glass Card */
    if (show_assist_card) {
        draw_idrive_3d_card(64, 96, 338, 168, 18, 0xFF10366E, 0xFF0A2044, 212, COL_BMW_GLOW, 1);
        draw_text_sz(90, 118, "xDrive", COL_WHITE, 22.0f);
        draw_text_sz(374, 114, "x", COL_SILVER, 15.0f);
        if (hit_box(360, 104, 34, 34)) show_assist_card = 0;

        float spd = map_cruise ? (42.0f + 24.0f * sinf(anim_phase * 0.8f)) : 0.0f;
        char sp_str[32];
        snprintf(sp_str, sizeof(sp_str), "%d km/h", (int)spd);
        draw_text_sz(90, 158, sp_str, COL_WHITE, 22.0f);

        unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
        char sub[64];
        snprintf(sub, sizeof(sub), "Turn Right  |  BAT %d%%  |  %lu MB", bat_pct, used_mb);
        draw_text_sz(90, 200, sub, COL_SILVER, 15.0f);
        if (hit_box(64, 140, 290, 120)) current_view = VIEW_SPORT;
    }

    /* Card 2 (Bottom-Left): Spotify 3D Glass Card (matches photo 1:1) */
    draw_idrive_3d_card(64, 286, 338, 178, 18, 0xFF0E2346, 0xFF08142B, 222, COL_BMW_SKY, 2);
    draw_circle_aa(98, 314, 7.0f, COL_GREEN, 255);
    draw_text_sz(112, 306, "Spotify", COL_SILVER, 15.0f);
    draw_text_sz(90, 338, tracks[media_track], COL_WHITE, 22.0f);
    draw_text_sz(90, 370, artists[media_track], COL_SILVER, 13.0f);

    /* Album Art Square on Right */
    draw_frosted_card(298, 306, 84, 84, 10, 0xFFE3A857, 0xFF4A2E1B, 245, COL_CARD_BORDER, 0);
    draw_circle_aa(340, 348, 22.0f, 0xFF1A120E, 190);
    draw_circle_aa(340, 348, 7.0f, 0xFFE3A857, 230);

    /* Vector Media Controls + Crosshair */
    draw_icon_media(106, 426, 0, COL_WHITE);
    draw_icon_media(162, 426, media_playing ? 1 : 2, COL_WHITE);
    draw_icon_media(218, 426, 3, COL_WHITE);
    draw_aa_arc(340, 426, 9, 2, 0.0f, 360.0f, COL_SILVER, COL_SILVER, 190);
    draw_circle_aa(340, 426, 2.5f, COL_SILVER, 190);

    if (hit_box(76, 404, 58, 46)) { media_track = (media_track + 3) % 4; media_progress = 0.0f; }
    if (hit_box(134, 404, 58, 46)) media_playing = !media_playing;
    if (hit_box(192, 404, 58, 46)) { media_track = (media_track + 1) % 4; media_progress = 0.0f; }
}

/* SPORT VIEW: Dual-Pod M-Sport / xDrive Cluster */
static void render_sport(float temp_c) {
    draw_idrive_3d_card(44, 58, 936, 446, 24, 0xFF0B1426, 0xFF070D19, 225, COL_BMW_SKY, 2);
    draw_text_sz(76, 78, "BMW xDRIVE  |  M-SPORT TELEMETRY", COL_M_RED, 18.0f);

    float spd = map_cruise ? (42.0f + 78.0f * (0.5f + 0.5f * sinf(anim_phase * 0.9f))) : 0.0f;
    float rpm = map_cruise ? (1.8f + 6.2f * (0.5f + 0.5f * sinf(anim_phase * 1.1f))) : 0.8f;

    int lx = 266, ly = 264;
    draw_aa_arc(lx, ly, 134, 18, 135.0f, 405.0f, 0xFF1B263B, 0xFF1B263B, 255);
    draw_aa_arc(lx, ly, 134, 18, 135.0f, 135.0f + (spd / 200.0f) * 270.0f, COL_BMW_SKY, COL_CYAN, 255);
    char sb[16]; snprintf(sb, sizeof(sb), "%d", (int)spd);
    draw_text_centered(lx, ly - 38, sb, COL_WHITE, 60.0f);
    draw_text_centered(lx, ly + 36, "KM/H", COL_SILVER, 15.0f);

    int rx = 758, ry = 264;
    draw_aa_arc(rx, ry, 134, 18, 135.0f, 405.0f, 0xFF1B263B, 0xFF1B263B, 255);
    draw_aa_arc(rx, ry, 134, 18, 135.0f, 135.0f + (rpm / 8.0f) * 270.0f, COL_BMW_BLUE, rpm > 6.5f ? COL_M_RED : COL_AMBER, 255);
    char rb[16]; snprintf(rb, sizeof(rb), "%.1f", rpm);
    draw_text_centered(rx, ry - 38, rb, COL_WHITE, 60.0f);
    draw_text_centered(rx, ry + 36, "x1000 RPM", COL_SILVER, 15.0f);

    int gear = 1 + (int)(spd / 26.0f); if (gear > 8) gear = 8;
    char gb[8]; snprintf(gb, sizeof(gb), "D%d", map_cruise ? gear : 0);
    draw_idrive_3d_card(452, 160, 120, 134, 18, 0xFF122342, 0xFF0A1428, 220, mode_colors[ride_mode], 1);
    draw_text_centered(512, 174, "xDRIVE", COL_SILVER, 15.0f);
    draw_text_centered(512, 206, map_cruise ? gb : "P", COL_WHITE, 34.0f);

    int secs = lap_ms / 1000;
    char lstr[64]; snprintf(lstr, sizeof(lstr), "LAP %02d:%02d.%02d   TEMP %.1fC", secs / 60, secs % 60, (lap_ms % 1000) / 10, temp_c);
    draw_text_sz(80, 444, lstr, COL_WHITE, 22.0f);
    draw_frosted_card(650, 430, 140, 50, 14, 0xFF132647, 0xFF0B162B, 220, lap_running ? COL_M_RED : COL_GREEN, 0);
    draw_text_centered(720, 446, lap_running ? "STOP" : "START LAP", COL_WHITE, 15.0f);
    if (hit_box(650, 430, 140, 50)) lap_running = !lap_running;
    draw_frosted_card(810, 430, 130, 50, 14, 0xFF132647, 0xFF0B162B, 220, COL_CARD_BORDER, 0);
    draw_text_centered(875, 446, "RESET", COL_SILVER, 15.0f);
    if (hit_box(810, 430, 130, 50)) { lap_running = 0; lap_ms = 0; }
}

/* MEDIA VIEW */
static void render_media(void) {
    draw_idrive_3d_card(44, 58, 936, 446, 24, 0xFF0B1426, 0xFF070D19, 225, COL_BMW_SKY, 2);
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
    draw_idrive_3d_card(80, 62, 864, 438, 24, 0xFF0C172B, 0xFF070E1B, 232, COL_BMW_SKY, 2);
    draw_text_sz(116, 86, "BMW iDRIVE X APPLICATIONS", COL_WHITE, 22.0f);
    const char *app_names[6] = {
        openauto_available ? "OpenAuto (AA)" : "Google Maps (AA)",
        "xDrive Gauges", "Spotify Media", "Vehicle Status", "System Setup", "Cruise Demo"
    };
    const int targets[6] = {VIEW_HOME, VIEW_SPORT, VIEW_MEDIA, VIEW_VEHICLE, VIEW_SYSTEM, -1};
    for (int i = 0; i < 6; i++) {
        int col = i % 3, row = i / 3;
        int ax = 122 + col * 268, ay = 144 + row * 164;
        draw_idrive_3d_card(ax, ay, 240, 140, 18, 0xFF142A4F, 0xFF0B1933, 225, COL_BMW_SKY, 1);
        draw_text_centered(ax + 120, ay + 58, app_names[i], COL_WHITE, 18.0f);
        if (hit_box(ax, ay, 240, 140)) {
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
    draw_idrive_3d_card(44, 58, 936, 446, 24, 0xFF0B1426, 0xFF070D19, 225, COL_BMW_SKY, 2);
    draw_text_sz(80, 82, "BMW xDRIVE  |  VEHICLE & KERNEL DIAGNOSTICS", COL_BMW_SKY, 18.0f);
    char b[128];
    unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
    snprintf(b, sizeof(b), "BATTERY:  %d%%  |  %d mV  |  %d mA  |  %.1f C", bat_pct, volt_mv, curr_ma, temp_c);
    draw_text_sz(80, 140, b, COL_GREEN, 22.0f);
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
    draw_idrive_3d_card(44, 58, 936, 446, 24, 0xFF0B1426, 0xFF070D19, 225, COL_BMW_SKY, 2);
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
        draw_idrive_3d_card(mx, my, 204, 68, 16, 0xFF132442, 0xFF0B162A, 220, active ? mode_colors[m] : COL_CARD_BORDER, active ? 1 : 0);
        draw_text_centered(mx + 102, my + 24, mode_names[m], active ? mode_colors[m] : COL_SILVER, 18.0f);
        if (hit_box(mx, my, 204, 68)) ride_mode = m;
    }

    draw_frosted_card(80, 388, 260, 74, 16, 0xFF10316B, 0xFF0A1D42, 230, COL_BMW_SKY, 0);
    draw_text_centered(210, 415, "REBOOT SYSTEM", COL_WHITE, 18.0f);
#ifndef __APPLE__
    if (hit_box(80, 388, 260, 74)) { sync(); reboot(RB_AUTOBOOT); }
#endif

    draw_frosted_card(364, 388, 260, 74, 16, 0xFF5A0B12, 0xFF33060A, 230, COL_M_RED, 0);
    draw_text_centered(494, 415, "POWER OFF", COL_WHITE, 18.0f);
#ifndef __APPLE__
    if (hit_box(364, 388, 260, 74)) { sync(); reboot(RB_POWER_OFF); }
#else
    if (hit_box(364, 388, 260, 74)) { running = 0; }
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
        anim_phase += 0.033f;
        if (map_cruise) map_cam_y -= 1.2f;
        if (media_playing) {
            media_progress += 0.0015f;
            if (media_progress > 1.0f) { media_progress = 0.0f; media_track = (media_track + 1) % 4; }
        }
        if (lap_running) lap_ms += 33;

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
        usleep(33000);
    }

#ifndef __APPLE__
    if (touch_fd >= 0) close(touch_fd);
    if (kpd_fd >= 0 && kpd_fd != touch_fd) close(kpd_fd);
    if (fb_mem && fb_mem != MAP_FAILED) munmap(fb_mem, fb_size);
    if (fb_fd >= 0) close(fb_fd);
#endif
    return launch_openauto ? 42 : 0;
}

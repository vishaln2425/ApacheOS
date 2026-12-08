/*
 * ApacheOS - BMW iDrive 8.5 / Motorrad M-Sport Infotainment UI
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

/* Landscape virtual resolution */
#define W 1024
#define H 600

/* BMW iDrive 8.5 / M Motorsport Color Palette (ARGB32) */
#define COL_BG_DEEP      0xFF050811
#define COL_CARD_TOP     0xFF151B2C
#define COL_CARD_BOT     0xFF0C101B
#define COL_CARD_BORDER  0xFF25304A
#define COL_BMW_SKY      0xFF00A8FF
#define COL_BMW_BLUE     0xFF0055D4
#define COL_BMW_NAVY     0xFF002E7A
#define COL_M_RED        0xFFE21B22
#define COL_M_RED_DARK   0xFF5A0B12
#define COL_WHITE        0xFFF4F7FF
#define COL_SILVER       0xFFA6B1C8
#define COL_MUTED        0xFF5E6982
#define COL_GREEN        0xFF10E88A
#define COL_AMBER        0xFFFFA514
#define COL_CYAN         0xFF28E0FF

static volatile int running = 1;
static uint32_t backbuf[W * H];
static uint32_t bg_cache[W * H];

static int fb_fd = -1;
static uint8_t *fb_mem = NULL;
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
static size_t fb_size = 0;

/* Touch & keypad state (landscape coordinates) */
static int touch_fd = -1;
static int kpd_fd = -1;
static int touch_raw_x = 0, touch_raw_y = 0;
static int touch_down = 0;
static int touch_just_pressed = 0;
static int touch_x = 0, touch_y = 0;

/* Navigation & UI state */
enum {
    TAB_HOME = 0,
    TAB_SPORT = 1,
    TAB_MEDIA = 2,
    TAB_VEHICLE = 3,
    TAB_SYSTEM = 4
};
static int current_tab = TAB_HOME;
static int brightness_level = 210;

enum { MODE_RAIN = 0, MODE_ROAD = 1, MODE_DYNAMIC = 2, MODE_RACE = 3 };
static int ride_mode = MODE_DYNAMIC;
static const char *mode_names[4] = {"RAIN", "ROAD", "DYNAMIC", "RACE"};
static const uint32_t mode_colors[4] = {COL_CYAN, COL_BMW_SKY, COL_AMBER, COL_M_RED};

static int demo_sweep = 1;
static float anim_phase = 0.0f;
static int media_playing = 1;
static int media_track = 0;
static float media_progress = 0.34f;
static const char *tracks[4] = {
    "Midnight Autobahn - Synthwave",
    "M-Power Horizon - Hans Drive",
    "Apex Telemetry - Night Run",
    "Bavarian Dusk - Chill Mix"
};
static const char *artists[4] = {
    "BMW Soundscape  |  FLAC",
    "Motorrad Studio |  320k",
    "ApacheOS Audio  |  Hi-Res",
    "Night Rider FM  |  Live"
};

static int lap_running = 0;
static int lap_ms = 0;

/* TrueType font + glyph cache */
static stbtt_fontinfo font_info;
static int font_ready = 0;

#define NUM_FONT_SIZES 6
static const float font_sizes[NUM_FONT_SIZES] = {13.0f, 16.0f, 20.0f, 26.0f, 38.0f, 76.0f};
typedef struct {
    uint8_t *bmp;
    int w, h, xoff, yoff, advance;
} CachedGlyph;
static CachedGlyph glyph_cache[NUM_FONT_SIZES][96];

static void sig_handler(int s) {
    (void)s;
    running = 0;
}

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
    if (a == 255) {
        backbuf[y * W + x] = col;
        return;
    }
    uint32_t dst = backbuf[y * W + x];
    uint32_t inv = 255 - a;
    uint32_t r = ((((col >> 16) & 0xFF) * a) + (((dst >> 16) & 0xFF) * inv)) >> 8;
    uint32_t g = ((((col >> 8) & 0xFF) * a) + (((dst >> 8) & 0xFF) * inv)) >> 8;
    uint32_t b = (((col & 0xFF) * a) + ((dst & 0xFF) * inv)) >> 8;
    backbuf[y * W + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void fill_rect(int x, int y, int w, int h, uint32_t col) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w);
    int y1 = (y + h) > H ? H : (y + h);
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = &backbuf[yy * W];
        for (int xx = x0; xx < x1; xx++) {
            row[xx] = col;
        }
    }
}

static void fill_rect_alpha(int x, int y, int w, int h, uint32_t col, uint8_t a) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w);
    int y1 = (y + h) > H ? H : (y + h);
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            blend_px(xx, yy, col, a);
        }
    }
}

/* Anti-aliased rounded glass card with vertical gradient & 1px specular border */
static void draw_glass_card(int x, int y, int w, int h, int r,
                            uint32_t top_col, uint32_t bot_col, uint32_t border_col) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w);
    int y1 = (y + h) > H ? H : (y + h);
    float fr = (float)r;

    for (int yy = y0; yy < y1; yy++) {
        float fy = (float)(yy - y) / (float)(h > 1 ? h - 1 : 1);
        uint32_t fill_c = lerp_col(top_col, bot_col, fy);
        for (int xx = x0; xx < x1; xx++) {
            int dx = 0, dy = 0;
            if (xx < x + r) dx = (x + r) - xx;
            else if (xx >= x + w - r) dx = xx - (x + w - r - 1);
            if (yy < y + r) dy = (y + r) - yy;
            else if (yy >= y + h - r) dy = yy - (y + h - r - 1);

            if (dx > 0 && dy > 0) {
                float d = sqrtf((float)(dx * dx + dy * dy));
                if (d > fr + 0.8f) continue;
                if (d > fr - 1.2f) {
                    float a = 1.0f - (d - (fr - 1.2f)) / 2.0f;
                    if (a < 0.0f) a = 0.0f;
                    if (a > 1.0f) a = 1.0f;
                    blend_px(xx, yy, border_col, (uint8_t)(a * 255.0f));
                } else {
                    backbuf[yy * W + xx] = fill_c;
                }
            } else {
                if (yy == y || yy == y + h - 1 || xx == x || xx == x + w - 1) {
                    if (yy == y) {
                        blend_px(xx, yy, COL_WHITE, 26);
                    } else {
                        backbuf[yy * W + xx] = border_col;
                    }
                } else {
                    backbuf[yy * W + xx] = fill_c;
                }
            }
        }
    }
}

static void fill_rounded_pill(int x, int y, int w, int h, int r, uint32_t col, uint8_t alpha) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > W ? W : (x + w);
    int y1 = (y + h) > H ? H : (y + h);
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

/* Smooth anti-aliased gradient arc */
static void draw_aa_arc(int cx, int cy, int r_outer, int thickness,
                        float start_deg, float end_deg,
                        uint32_t c_start, uint32_t c_end, uint8_t alpha) {
    if (end_deg <= start_deg) return;
    int r_inner = r_outer - thickness;
    int pad = r_outer + 2;
    int x0 = cx - pad < 0 ? 0 : cx - pad;
    int y0 = cy - pad < 0 ? 0 : cy - pad;
    int x1 = cx + pad >= W ? W - 1 : cx + pad;
    int y1 = cy + pad >= H ? H - 1 : cy + pad;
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
            /* Normalize relative to start_deg (supports wrap past 360) */
            float rel = deg - start_deg;
            if (rel < -90.0f) rel += 360.0f;
            if (rel < 0.0f || rel > span) continue;

            float dist = sqrtf(dist2);
            float cov = 1.0f;
            if (dist > (float)r_outer - 0.8f) {
                cov = (float)r_outer + 0.5f - dist;
            } else if (dist < (float)r_inner + 0.8f) {
                cov = dist - ((float)r_inner - 0.5f);
            }
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;

            uint32_t col = (c_start == c_end) ? c_start : lerp_col(c_start, c_end, rel / span);
            blend_px(xx, yy, col, (uint8_t)(cov * alpha));
        }
    }
}

static void draw_line_aa(int x0, int y0, int x1, int y1, int thickness, uint32_t col) {
    int steps = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
    if (steps == 0) return;
    for (int i = 0; i <= steps; i++) {
        float t = (float)i / (float)steps;
        int px = x0 + (int)((x1 - x0) * t);
        int py = y0 + (int)((y1 - y0) * t);
        fill_rect(px - thickness / 2, py - thickness / 2, thickness, thickness, col);
    }
}

/* Font Initialization & Cached Rendering */
static void init_font(void) {
    if (stbtt_InitFont(&font_info, ui_font_ttf, stbtt_GetFontOffsetForIndex(ui_font_ttf, 0))) {
        font_ready = 1;
    }
    memset(glyph_cache, 0, sizeof(glyph_cache));
}

static int size_idx_for_px(float px) {
    int best = 0;
    float best_d = 9999.0f;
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
        if (!g->bmp) {
            /* Space or empty glyph */
            g->bmp = (uint8_t *)calloc(1, 1);
            g->w = 0; g->h = 0;
        }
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
    while (*s) {
        w += get_glyph(sidx, *s)->advance;
        s++;
    }
    return w;
}

static void draw_text_centered(int cx, int y, const char *s, uint32_t col, float px_size) {
    int w = measure_text_w(s, px_size);
    draw_text_sz(cx - w / 2, y, s, col, px_size);
}

/* Pre-render atmospheric BMW iDrive 8.5 ambient background once */
static void build_bg_cache(void) {
    for (int y = 0; y < H; y++) {
        float fy = (float)y / (float)H;
        uint32_t base = lerp_col(0xFF060A15, 0xFF03050B, fy);
        for (int x = 0; x < W; x++) {
            float dx1 = (float)(x - 310) / 360.0f;
            float dy1 = (float)(y - 310) / 280.0f;
            float d1 = dx1 * dx1 + dy1 * dy1;
            uint32_t c = base;
            if (d1 < 1.0f) {
                float g = (1.0f - d1) * (1.0f - d1) * 0.35f;
                c = lerp_col(c, 0xFF0C3A7A, g);
            }
            float dx2 = (float)(x - 860) / 340.0f;
            float dy2 = (float)(y - 160) / 260.0f;
            float d2 = dx2 * dx2 + dy2 * dy2;
            if (d2 < 1.0f) {
                float g = (1.0f - d2) * (1.0f - d2) * 0.22f;
                c = lerp_col(c, 0xFF420E1D, g);
            }
            bg_cache[y * W + x] = c;
        }
    }
}

/* Sysfs & Hardware Helpers */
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

static int fb_page = 0;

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
                    for (int lx = 0; lx < W; lx++) {
                        dst[lx * stride32 + px] = src_row[lx];
                    }
                }
            }
        } else {
            for (int ly = 0; ly < H && ly < (int)vinfo.yres; ly++) {
                memcpy(&dst[ly * stride32], &backbuf[ly * W], W * 4);
            }
        }
    } else if (vinfo.bits_per_pixel == 16) {
        uint32_t stride16 = finfo.line_length / 2;
        uint16_t *dst = (uint16_t *)fb_mem + y_off * stride16;
        if (portrait_hw) {
            for (int ly = 0; ly < H; ly++) {
                int px = 599 - ly;
                for (int lx = 0; lx < W; lx++) {
                    uint32_t c = backbuf[ly * W + lx];
                    dst[lx * stride16 + px] = (uint16_t)((((c >> 16) & 0xF8) << 8) |
                                                         (((c >> 8) & 0xFC) << 3) |
                                                         ((c & 0xF8) >> 3));
                }
            }
        }
    }
    vinfo.yoffset = y_off;
    vinfo.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
    if (ioctl(fb_fd, FBIOPAN_DISPLAY, &vinfo) < 0) {
        ioctl(fb_fd, FBIOPUT_VSCREENINFO, &vinfo);
    }
}

/* BMW M-Sport Top Status Bar */
static void draw_header(int bat_pct, const char *bat_status, float temp_c) {
    /* M Motorsport Tricolor Top Glow Strip */
    fill_rect(0, 0, 341, 4, COL_BMW_SKY);
    fill_rect(341, 0, 342, 4, COL_BMW_BLUE);
    fill_rect(683, 0, 341, 4, COL_M_RED);

    fill_rect_alpha(0, 4, W, 54, 0xFF070B16, 220);
    fill_rect(0, 58, W, 1, COL_CARD_BORDER);

    /* Slanted BMW M-style accent bars + Brand */
    for (int i = 0; i < 3; i++) {
        uint32_t mc = (i == 0) ? COL_BMW_SKY : (i == 1 ? COL_BMW_BLUE : COL_M_RED);
        int bx = 24 + i * 10;
        draw_line_aa(bx, 40, bx + 8, 22, 6, mc);
    }
    draw_text_sz(64, 19, "APACHEOS", COL_WHITE, 26.0f);
    draw_text_sz(206, 24, "iDRIVE 8.5  |  RTR 160 4V", COL_MUTED, 16.0f);

    /* Tappable Ride Mode Pill */
    fill_rounded_pill(474, 14, 166, 34, 12, mode_colors[ride_mode], 38);
    draw_glass_card(474, 14, 166, 34, 12, 0xFF1A2236, 0xFF101624, mode_colors[ride_mode]);
    draw_text_centered(557, 23, mode_names[ride_mode], mode_colors[ride_mode], 16.0f);
    if (hit_box(474, 14, 166, 34)) {
        ride_mode = (ride_mode + 1) % 4;
    }

    /* Right Telemetry: Time, Temp, Battery */
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char clk[64];
    snprintf(clk, sizeof(clk), "%.1f C   %02d:%02d",
             temp_c, tm ? tm->tm_hour : 12, tm ? tm->tm_min : 0);
    draw_text_sz(686, 23, clk, COL_SILVER, 16.0f);

    /* Battery Pill */
    uint32_t bcol = bat_pct < 20 ? COL_M_RED : (strstr(bat_status, "Charging") ? COL_CYAN : COL_GREEN);
    draw_glass_card(866, 15, 134, 32, 10, 0xFF141B2D, 0xFF0D121F, COL_CARD_BORDER);
    int fill_w = (bat_pct * 24) / 100;
    if (fill_w < 2) fill_w = 2;
    fill_rect(880, 25, 28, 12, 0xFF202A42);
    fill_rect(882, 27, fill_w, 8, bcol);
    fill_rect(908, 28, 3, 6, COL_SILVER);
    char bstr[16];
    snprintf(bstr, sizeof(bstr), "%d%%", bat_pct);
    draw_text_sz(922, 23, bstr, bcol, 16.0f);
}

/* BMW iDrive Left Vertical Dock */
static void draw_dock_icon(int idx, int cx, int cy, uint32_t col) {
    if (idx == 0) {
        /* Home / Cockpit icon */
        draw_line_aa(cx - 12, cy + 2, cx, cy - 11, 2, col);
        draw_line_aa(cx, cy - 11, cx + 12, cy + 2, 2, col);
        fill_rect(cx - 9, cy + 2, 2, 10, col);
        fill_rect(cx + 7, cy + 2, 2, 10, col);
        fill_rect(cx - 9, cy + 11, 18, 2, col);
    } else if (idx == 1) {
        /* Sport Gauges icon */
        draw_aa_arc(cx, cy + 2, 13, 2, 135.0f, 405.0f, col, col, 255);
        draw_line_aa(cx, cy + 2, cx + 7, cy - 5, 2, COL_M_RED);
    } else if (idx == 2) {
        /* Media icon */
        fill_rect(cx - 9, cy + 3, 5, 6, col);
        fill_rect(cx + 3, cy + 1, 5, 6, col);
        fill_rect(cx - 5, cy - 9, 2, 15, col);
        fill_rect(cx + 7, cy - 11, 2, 15, col);
        draw_line_aa(cx - 5, cy - 9, cx + 8, cy - 11, 3, col);
    } else if (idx == 3) {
        /* Vehicle / Telemetry icon */
        fill_rect(cx - 11, cy - 8, 22, 16, col);
        fill_rect(cx - 9, cy - 6, 18, 12, 0xFF0E1320);
        draw_line_aa(cx - 7, cy + 2, cx - 2, cy - 3, 2, COL_CYAN);
        draw_line_aa(cx - 2, cy - 3, cx + 2, cy + 3, 2, COL_CYAN);
        draw_line_aa(cx + 2, cy + 3, cx + 7, cy - 4, 2, COL_CYAN);
    } else {
        /* System / Settings sliders icon */
        fill_rect(cx - 11, cy - 6, 22, 2, col);
        fill_rect(cx - 11, cy, 22, 2, col);
        fill_rect(cx - 11, cy + 6, 22, 2, col);
        fill_rect(cx - 5, cy - 9, 5, 8, COL_BMW_SKY);
        fill_rect(cx + 3, cy - 3, 5, 8, COL_M_RED);
        fill_rect(cx - 2, cy + 3, 5, 8, COL_BMW_SKY);
    }
}

static void draw_idrive_dock(void) {
    draw_glass_card(14, 74, 74, 510, 20, 0xFF111625, 0xFF0A0E18, COL_CARD_BORDER);
    const char *names[5] = {"HOME", "SPORT", "MEDIA", "BIKE", "SYS"};
    for (int i = 0; i < 5; i++) {
        int bx = 21;
        int by = 92 + i * 96;
        int bw = 60, bh = 80;
        int active = (current_tab == i);
        if (active) {
            fill_rounded_pill(bx, by, bw, bh, 14, COL_BMW_BLUE, 70);
            fill_rect(14, by + 16, 4, bh - 32, COL_BMW_SKY);
        }
        draw_dock_icon(i, bx + 30, by + 28, active ? COL_WHITE : COL_SILVER);
        draw_text_centered(bx + 30, by + 54, names[i], active ? COL_WHITE : COL_MUTED, 13.0f);
        if (hit_box(bx - 4, by - 4, bw + 8, bh + 8)) {
            current_tab = i;
        }
    }
}

/* Compute animated or idle speed/RPM values */
static void get_cluster_values(float *speed_out, float *rpm_out, const char **gear_out) {
    if (demo_sweep) {
        float s = 0.5f + 0.5f * sinf(anim_phase * 0.9f);
        float s2 = 0.5f + 0.5f * sinf(anim_phase * 1.4f + 0.8f);
        *rpm_out = 1.4f + s * 9.8f;
        *speed_out = 18.0f + s2 * 116.0f;
        int g = 1 + (int)(*speed_out / 24.0f);
        if (g > 5) g = 5;
        static const char *gears[6] = {"N", "1", "2", "3", "4", "5"};
        *gear_out = gears[g];
    } else {
        *speed_out = 0.0f;
        *rpm_out = 1.3f;
        *gear_out = "N";
    }
}

/* 0. HOME: BMW iDrive 8.5 Curved Live Cockpit + Widgets */
static void render_home(int bat_pct, int volt_mv, int curr_ma, float temp_c,
                        unsigned long free_mb, unsigned long total_mb) {
    float speed = 0.0f, rpm = 0.0f;
    const char *gear = "N";
    get_cluster_values(&speed, &rpm, &gear);

    /* Left Hero Card: Live Cockpit Cluster */
    draw_glass_card(106, 74, 456, 510, 22, COL_CARD_TOP, COL_CARD_BOT, COL_CARD_BORDER);
    draw_text_sz(130, 96, "BMW LIVE COCKPIT", COL_SILVER, 16.0f);

    /* Demo Sweep Toggle Pill */
    draw_glass_card(426, 90, 114, 28, 10, 0xFF1A2338, 0xFF101624, demo_sweep ? COL_BMW_SKY : COL_CARD_BORDER);
    draw_text_centered(483, 97, demo_sweep ? "LIVE DEMO" : "IDLE", demo_sweep ? COL_BMW_SKY : COL_MUTED, 13.0f);
    if (hit_box(426, 90, 114, 28)) demo_sweep = !demo_sweep;

    /* Main Radial Tachometer Arc */
    int cx = 334, cy = 304, r = 166;
    draw_aa_arc(cx, cy, r, 22, 135.0f, 405.0f, 0xFF1B2338, 0xFF1B2338, 255);
    float rpm_frac = rpm / 12.0f;
    if (rpm_frac > 1.0f) rpm_frac = 1.0f;
    float sweep_end = 135.0f + rpm_frac * 270.0f;
    uint32_t arc_end_col = rpm > 9.0f ? COL_M_RED : (rpm > 6.5f ? COL_AMBER : COL_BMW_SKY);
    draw_aa_arc(cx, cy, r, 22, 135.0f, sweep_end, COL_BMW_BLUE, arc_end_col, 255);

    /* Inner subtle ring */
    draw_aa_arc(cx, cy, r - 30, 2, 135.0f, 405.0f, 0xFF24304A, 0xFF24304A, 180);

    /* Center Speed Readout */
    char sp_str[16];
    snprintf(sp_str, sizeof(sp_str), "%d", (int)(speed + 0.5f));
    draw_text_centered(cx, cy - 48, sp_str, COL_WHITE, 76.0f);
    draw_text_centered(cx, cy + 36, "KM/H", COL_SILVER, 16.0f);

    /* Gear + RPM badge inside bottom of gauge */
    draw_glass_card(cx - 72, cy + 72, 144, 42, 12, 0xFF1A2338, 0xFF101624, mode_colors[ride_mode]);
    char gr_str[32];
    snprintf(gr_str, sizeof(gr_str), "GEAR %s  |  %.1fk", gear, rpm);
    draw_text_centered(cx, cy + 85, gr_str, COL_WHITE, 16.0f);

    /* Bottom Cluster Stats Strip */
    fill_rect(130, 502, 408, 1, COL_CARD_BORDER);
    draw_text_sz(134, 520, "ODO  12,480 KM", COL_SILVER, 16.0f);
    draw_text_sz(348, 520, "RANGE  245 KM", COL_GREEN, 16.0f);
    draw_text_sz(134, 548, "ABS: ON   TC: DYNAMIC", COL_MUTED, 13.0f);

    /* Top-Right Card: Navigation Preview */
    draw_glass_card(580, 74, 428, 222, 22, COL_CARD_TOP, COL_CARD_BOT, COL_CARD_BORDER);
    draw_text_sz(604, 96, "NAVIGATION  |  ROUTE PREVIEW", COL_BMW_SKY, 16.0f);

    /* Vector turn arrow graphic */
    draw_glass_card(604, 132, 92, 92, 16, 0xFF10203E, 0xFF0A1428, COL_BMW_BLUE);
    fill_rect(646, 160, 8, 44, COL_WHITE);
    fill_rect(646, 160, 26, 8, COL_WHITE);
    draw_line_aa(664, 150, 676, 164, 4, COL_BMW_SKY);
    draw_line_aa(664, 178, 676, 164, 4, COL_BMW_SKY);

    draw_text_sz(714, 138, "350 m", COL_WHITE, 38.0f);
    draw_text_sz(714, 184, "Turn Right onto Coastal Hwy", COL_SILVER, 16.0f);
    draw_text_sz(714, 208, "ETA 11:24  |  18.4 KM", COL_GREEN, 16.0f);

    /* GPS link status pill */
    fill_rounded_pill(604, 244, 380, 34, 10, COL_BMW_BLUE, 45);
    draw_text_sz(620, 254, "GPS / PHONE LINK READY  (172.16.42.1)", COL_CYAN, 13.0f);

    /* Bottom-Right Left Card: Media Mini-Widget */
    draw_glass_card(580, 314, 206, 270, 22, COL_CARD_TOP, COL_CARD_BOT, COL_CARD_BORDER);
    draw_text_sz(600, 336, "MEDIA", COL_SILVER, 16.0f);

    /* Animated Equalizer Bars */
    for (int b = 0; b < 5; b++) {
        int bh = media_playing ? (10 + (int)(18.0f * fabsf(sinf(anim_phase * 3.0f + b * 1.1f)))) : 6;
        fill_rect(726 + b * 8, 354 - bh, 5, bh, COL_BMW_SKY);
    }

    draw_text_sz(600, 376, tracks[media_track], COL_WHITE, 16.0f);
    draw_text_sz(600, 404, artists[media_track], COL_MUTED, 13.0f);

    /* Progress bar */
    fill_rect(600, 444, 166, 6, 0xFF1E273E);
    fill_rect(600, 444, (int)(166 * media_progress), 6, COL_BMW_SKY);

    /* Play/Pause & Next buttons */
    draw_glass_card(600, 474, 76, 46, 12, 0xFF1A243B, 0xFF101728, COL_BMW_SKY);
    draw_text_centered(638, 490, media_playing ? "PAUSE" : "PLAY", COL_WHITE, 13.0f);
    if (hit_box(600, 474, 76, 46)) media_playing = !media_playing;

    draw_glass_card(690, 474, 76, 46, 12, 0xFF1A243B, 0xFF101728, COL_CARD_BORDER);
    draw_text_centered(728, 490, "NEXT", COL_SILVER, 13.0f);
    if (hit_box(690, 474, 76, 46)) { media_track = (media_track + 1) % 4; media_progress = 0.05f; }

    /* Bottom-Right Right Card: Power & Bike Telemetry */
    draw_glass_card(802, 314, 206, 270, 22, COL_CARD_TOP, COL_CARD_BOT, COL_CARD_BORDER);
    draw_text_sz(822, 336, "POWER & OS", COL_M_RED, 16.0f);

    char l1[40], l2[40], l3[40], l4[40];
    snprintf(l1, sizeof(l1), "BAT  %d%%", bat_pct);
    snprintf(l2, sizeof(l2), "%d mV", volt_mv);
    snprintf(l3, sizeof(l3), "%d mA  |  %.1fC", curr_ma, temp_c);
    unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
    snprintf(l4, sizeof(l4), "RAM %lu/%luM", used_mb, total_mb);

    draw_text_sz(822, 374, l1, COL_GREEN, 26.0f);
    draw_text_sz(822, 412, l2, COL_WHITE, 16.0f);
    draw_text_sz(822, 440, l3, COL_SILVER, 13.0f);
    draw_text_sz(822, 480, l4, COL_CYAN, 16.0f);

    /* RAM Usage Bar */
    fill_rect(822, 512, 166, 8, 0xFF1E273E);
    int rfill = total_mb > 0 ? (int)((used_mb * 166) / total_mb) : 8;
    if (rfill < 6) rfill = 6;
    fill_rect(822, 512, rfill, 8, COL_CYAN);
    draw_text_sz(822, 534, "ALPINE 3.20  ARMv7", COL_MUTED, 13.0f);
}

/* 1. SPORT: M-Sport Dual-Pod Cluster + Lap Timer */
static void render_sport(float temp_c) {
    float speed = 0.0f, rpm = 0.0f;
    const char *gear = "N";
    get_cluster_values(&speed, &rpm, &gear);

    draw_glass_card(106, 74, 902, 510, 24, COL_CARD_TOP, COL_CARD_BOT, COL_CARD_BORDER);
    draw_text_sz(134, 96, "M-SPORT DUAL TELEMETRY CLUSTER", COL_M_RED, 20.0f);

    /* Left Pod: Speedometer */
    int lx = 310, ly = 286;
    draw_aa_arc(lx, ly, 148, 20, 135.0f, 405.0f, 0xFF1B2338, 0xFF1B2338, 255);
    float sp_end = 135.0f + (speed / 160.0f) * 270.0f;
    if (sp_end > 405.0f) sp_end = 405.0f;
    draw_aa_arc(lx, ly, 148, 20, 135.0f, sp_end, COL_BMW_SKY, COL_CYAN, 255);
    char sbuf[16];
    snprintf(sbuf, sizeof(sbuf), "%d", (int)(speed + 0.5f));
    draw_text_centered(lx, ly - 44, sbuf, COL_WHITE, 76.0f);
    draw_text_centered(lx, ly + 36, "KM / H", COL_SILVER, 16.0f);

    /* Right Pod: Tachometer */
    int rx = 794, ry = 286;
    draw_aa_arc(rx, ry, 148, 20, 135.0f, 405.0f, 0xFF1B2338, 0xFF1B2338, 255);
    float rp_end = 135.0f + (rpm / 12.0f) * 270.0f;
    if (rp_end > 405.0f) rp_end = 405.0f;
    draw_aa_arc(rx, ry, 148, 20, 135.0f, rp_end, COL_BMW_BLUE, rpm > 9.0f ? COL_M_RED : COL_AMBER, 255);
    char rbuf[16];
    snprintf(rbuf, sizeof(rbuf), "%.1f", rpm);
    draw_text_centered(rx, ry - 44, rbuf, COL_WHITE, 76.0f);
    draw_text_centered(rx, ry + 36, "x1000 RPM", COL_SILVER, 16.0f);

    /* Center Gear & Lean Card */
    draw_glass_card(490, 164, 124, 152, 18, 0xFF182238, 0xFF0E1422, mode_colors[ride_mode]);
    draw_text_centered(552, 178, "GEAR", COL_SILVER, 16.0f);
    draw_text_centered(552, 204, gear, COL_WHITE, 76.0f);
    char lean_s[32];
    int lean_deg = demo_sweep ? (int)(26.0f * sinf(anim_phase * 0.7f)) : 0;
    snprintf(lean_s, sizeof(lean_s), "LEAN %+d DEG", lean_deg);
    draw_text_centered(552, 286, lean_s, COL_CYAN, 13.0f);

    /* Bottom Lap Timer & Engine Temp Bar */
    draw_glass_card(134, 466, 846, 94, 16, 0xFF121828, 0xFF0A0E19, COL_CARD_BORDER);
    int secs = lap_ms / 1000;
    int mins = secs / 60;
    char lstr[32];
    snprintf(lstr, sizeof(lstr), "LAP  %02d:%02d.%02d", mins, secs % 60, (lap_ms % 1000) / 10);
    draw_text_sz(160, 496, lstr, COL_WHITE, 26.0f);

    char tstr[32];
    snprintf(tstr, sizeof(tstr), "TEMP %.1f C", temp_c);
    draw_text_sz(454, 502, tstr, COL_GREEN, 20.0f);

    draw_glass_card(650, 484, 140, 56, 14, 0xFF19243D, 0xFF101829, lap_running ? COL_M_RED : COL_GREEN);
    draw_text_centered(720, 504, lap_running ? "STOP LAP" : "START LAP", COL_WHITE, 16.0f);
    if (hit_box(650, 484, 140, 56)) lap_running = !lap_running;

    draw_glass_card(810, 484, 140, 56, 14, 0xFF19243D, 0xFF101829, COL_CARD_BORDER);
    draw_text_centered(880, 504, "RESET", COL_SILVER, 16.0f);
    if (hit_box(810, 484, 140, 56)) { lap_running = 0; lap_ms = 0; }
}

/* 2. MEDIA: Full BMW Audio Interface */
static void render_media(void) {
    draw_glass_card(106, 74, 902, 510, 24, COL_CARD_TOP, COL_CARD_BOT, COL_CARD_BORDER);
    draw_text_sz(138, 98, "BMW CONNECTED MEDIA", COL_BMW_SKY, 20.0f);

    /* Album Art Vinyl Visual */
    draw_glass_card(144, 152, 260, 260, 24, 0xFF132446, 0xFF0A1120, COL_BMW_BLUE);
    draw_aa_arc(274, 282, 92, 12, 0.0f, 359.0f, COL_BMW_BLUE, COL_BMW_SKY, 220);
    draw_aa_arc(274, 282, 52, 8, 0.0f, 359.0f, COL_M_RED, COL_BMW_SKY, 200);
    draw_text_centered(274, 272, "M", COL_WHITE, 26.0f);

    /* Track Metadata & Spectrum */
    draw_text_sz(440, 166, tracks[media_track], COL_WHITE, 26.0f);
    draw_text_sz(440, 206, artists[media_track], COL_SILVER, 16.0f);

    for (int b = 0; b < 24; b++) {
        int bh = media_playing ? (14 + (int)(64.0f * fabsf(sinf(anim_phase * 3.4f + b * 0.55f)))) : 10;
        uint32_t bc = lerp_col(COL_BMW_BLUE, COL_BMW_SKY, (float)b / 24.0f);
        if (b > 18) bc = COL_M_RED;
        fill_rect(440 + b * 22, 336 - bh, 14, bh, bc);
    }

    /* Progress Bar */
    fill_rect(440, 368, 520, 10, 0xFF1D2740);
    fill_rect(440, 368, (int)(520 * media_progress), 10, COL_BMW_SKY);

    /* Controls */
    draw_glass_card(440, 412, 150, 68, 16, 0xFF19243D, 0xFF101728, COL_CARD_BORDER);
    draw_text_centered(515, 437, "PREV", COL_WHITE, 20.0f);
    if (hit_box(440, 412, 150, 68)) { media_track = (media_track + 3) % 4; media_progress = 0.0f; }

    draw_glass_card(614, 412, 170, 68, 16, 0xFF0E387A, 0xFF08214A, COL_BMW_SKY);
    draw_text_centered(699, 437, media_playing ? "PAUSE" : "PLAY", COL_WHITE, 20.0f);
    if (hit_box(614, 412, 170, 68)) media_playing = !media_playing;

    draw_glass_card(808, 412, 152, 68, 16, 0xFF19243D, 0xFF101728, COL_CARD_BORDER);
    draw_text_centered(884, 437, "NEXT", COL_WHITE, 20.0f);
    if (hit_box(808, 412, 152, 68)) { media_track = (media_track + 1) % 4; media_progress = 0.0f; }
}

/* 3. VEHICLE: Live Hardware & Kernel Diagnostics */
static void render_vehicle(int bat_pct, int volt_mv, int curr_ma, float temp_c,
                           long uptime_s, unsigned long free_mb, unsigned long total_mb) {
    draw_glass_card(106, 74, 442, 246, 22, COL_CARD_TOP, COL_CARD_BOT, COL_CARD_BORDER);
    draw_text_sz(130, 96, "POWER & CHARGING (BQ2560X)", COL_M_RED, 16.0f);
    char buf[128];
    snprintf(buf, sizeof(buf), "CHARGE:    %d %%", bat_pct);
    draw_text_sz(130, 140, buf, COL_GREEN, 26.0f);
    snprintf(buf, sizeof(buf), "VOLTAGE:   %d mV", volt_mv);
    draw_text_sz(130, 186, buf, COL_WHITE, 20.0f);
    snprintf(buf, sizeof(buf), "CURRENT:   %d mA", curr_ma);
    draw_text_sz(130, 224, buf, COL_SILVER, 20.0f);
    snprintf(buf, sizeof(buf), "BATTERY T: %.1f C", temp_c);
    draw_text_sz(130, 262, buf, COL_CYAN, 20.0f);

    draw_glass_card(566, 74, 442, 246, 22, COL_CARD_TOP, COL_CARD_BOT, COL_CARD_BORDER);
    draw_text_sz(590, 96, "LINUX KERNEL & MEMORY", COL_BMW_SKY, 16.0f);
    unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
    snprintf(buf, sizeof(buf), "RAM USED:  %lu / %lu MB", used_mb, total_mb);
    draw_text_sz(590, 140, buf, COL_WHITE, 26.0f);
    snprintf(buf, sizeof(buf), "KERNEL:    4.4.146+ armv7l");
    draw_text_sz(590, 186, buf, COL_SILVER, 20.0f);
    snprintf(buf, sizeof(buf), "ROOTFS:    Alpine Linux 3.20.3");
    draw_text_sz(590, 224, buf, COL_SILVER, 20.0f);
    snprintf(buf, sizeof(buf), "UPTIME:    %ld sec", uptime_s);
    draw_text_sz(590, 262, buf, COL_GREEN, 20.0f);

    draw_glass_card(106, 338, 902, 246, 22, COL_CARD_TOP, COL_CARD_BOT, COL_CARD_BORDER);
    draw_text_sz(130, 362, "HARDWARE INTERFACES & EVDEV", COL_BMW_SKY, 16.0f);
    snprintf(buf, sizeof(buf), "DISPLAY:   1024x600 Landscape (mtkfb 32bpp, 0%% Android)");
    draw_text_sz(130, 404, buf, COL_WHITE, 20.0f);
    snprintf(buf, sizeof(buf), "TOUCH:     %s   |   KEYPAD: %s",
             touch_fd >= 0 ? "gt9xx Active" : "Missing",
             kpd_fd >= 0 ? "mtk-kpd Active" : "Missing");
    draw_text_sz(130, 444, buf, COL_SILVER, 20.0f);
    snprintf(buf, sizeof(buf), "USB LINK:  CDC-ACM Serial (/dev/ttyGS0) + RNDIS (172.16.42.1)");
    draw_text_sz(130, 484, buf, COL_CYAN, 20.0f);
    snprintf(buf, sizeof(buf), "LAST TAP:  X=%d  Y=%d", touch_x, touch_y);
    draw_text_sz(130, 524, buf, COL_AMBER, 20.0f);
}

/* 4. SYSTEM: Brightness Slider, Ride Modes, Power Controls */
static void render_system(void) {
    draw_glass_card(106, 74, 902, 510, 24, COL_CARD_TOP, COL_CARD_BOT, COL_CARD_BORDER);
    draw_text_sz(138, 98, "iDRIVE SYSTEM & DISPLAY CONTROLS", COL_BMW_SKY, 20.0f);

    /* Touch-Draggable Brightness Slider */
    char bbuf[64];
    snprintf(bbuf, sizeof(bbuf), "DISPLAY BRIGHTNESS:  %d%%", (brightness_level * 100) / 255);
    draw_text_sz(138, 148, bbuf, COL_WHITE, 20.0f);

    int sx = 138, sy = 188, sw = 838, sh = 46;
    draw_glass_card(sx, sy, sw, sh, 14, 0xFF0E1422, 0xFF090D17, COL_CARD_BORDER);
    int fill = ((brightness_level - 20) * (sw - 8)) / (255 - 20);
    if (fill < 16) fill = 16;
    fill_rounded_pill(sx + 4, sy + 4, fill, sh - 8, 10, COL_BMW_SKY, 220);
    if (drag_box(sx, sy - 10, sw, sh + 20)) {
        int val = 20 + ((touch_x - sx) * (255 - 20)) / sw;
        write_brightness(val);
    }

    /* Ride Mode Buttons */
    draw_text_sz(138, 262, "RIDE MODE PROFILE", COL_SILVER, 16.0f);
    for (int m = 0; m < 4; m++) {
        int mx = 138 + m * 214;
        int my = 294;
        int active = (ride_mode == m);
        draw_glass_card(mx, my, 198, 72, 16,
                        active ? 0xFF162747 : 0xFF131928,
                        active ? 0xFF0C162B : 0xFF0B0F1A,
                        active ? mode_colors[m] : COL_CARD_BORDER);
        draw_text_centered(mx + 99, my + 26, mode_names[m],
                           active ? mode_colors[m] : COL_SILVER, 20.0f);
        if (hit_box(mx, my, 198, 72)) ride_mode = m;
    }

    /* Power Controls */
    draw_glass_card(138, 434, 260, 84, 18, 0xFF10316B, 0xFF0A1D42, COL_BMW_SKY);
    draw_text_centered(268, 466, "REBOOT SYSTEM", COL_WHITE, 20.0f);
    if (hit_box(138, 434, 260, 84)) {
        sync();
        reboot(RB_AUTOBOOT);
    }

    draw_glass_card(422, 434, 260, 84, 18, COL_M_RED_DARK, 0xFF33060A, COL_M_RED);
    draw_text_centered(552, 466, "POWER OFF", COL_WHITE, 20.0f);
    if (hit_box(422, 434, 260, 84)) {
        sync();
        reboot(RB_POWER_OFF);
    }
}

int main(void) {
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

    if (init_fb() < 0) return 1;
    init_inputs();
    init_font();
    build_bg_cache();
    write_brightness(210);

    while (running) {
        poll_inputs();
        anim_phase += 0.033f;
        if (media_playing) {
            media_progress += 0.0015f;
            if (media_progress > 1.0f) {
                media_progress = 0.0f;
                media_track = (media_track + 1) % 4;
            }
        }
        if (lap_running) lap_ms += 33;

        int bat_pct = read_sysfs_int("/sys/class/power_supply/battery/capacity", 0);
        int volt_uv = read_sysfs_int("/sys/class/power_supply/battery/voltage_now", 0);
        int curr_ua = read_sysfs_int("/sys/class/power_supply/battery/current_now", 0);
        int temp_d = read_sysfs_int("/sys/class/power_supply/battery/temp", 300);
        char bat_status[32] = "IDLE";
        read_sysfs_str("/sys/class/power_supply/battery/status", bat_status, sizeof(bat_status));

        struct sysinfo si;
        sysinfo(&si);
        unsigned long total_mb = (si.totalram * si.mem_unit) / (1024 * 1024);
        unsigned long free_mb = ((si.freeram + si.bufferram) * si.mem_unit) / (1024 * 1024);

        memcpy(backbuf, bg_cache, sizeof(backbuf));
        draw_header(bat_pct, bat_status, temp_d / 10.0f);
        draw_idrive_dock();

        if (current_tab == TAB_HOME) {
            render_home(bat_pct, volt_uv / 1000, curr_ua / 1000, temp_d / 10.0f, free_mb, total_mb);
        } else if (current_tab == TAB_SPORT) {
            render_sport(temp_d / 10.0f);
        } else if (current_tab == TAB_MEDIA) {
            render_media();
        } else if (current_tab == TAB_VEHICLE) {
            render_vehicle(bat_pct, volt_uv / 1000, curr_ua / 1000, temp_d / 10.0f, si.uptime, free_mb, total_mb);
        } else {
            render_system();
        }

        present_fb();
        usleep(33000);
    }

    if (fb_mem && fb_mem != MAP_FAILED) munmap(fb_mem, fb_size);
    if (fb_fd >= 0) close(fb_fd);
    return 0;
}

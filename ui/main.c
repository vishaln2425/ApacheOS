/*
 * ApacheOS - Dedicated Motorcycle Infotainment UI
 * Target: Lenovo Tab M7 LTE (TB-7305X) - 600x1024 portrait fb0 -> 1024x600 landscape
 * Pure Linux Framebuffer (/dev/fb0) + Evdev (/dev/input/event3)
 * Zero external dependencies, static ARMv7 binary.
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

/* Landscape virtual resolution */
#define W 1024
#define H 600

/* TVS Racing DNA Color Palette (ARGB32) */
#define COL_BG          0xFF07070A
#define COL_CARD        0xFF13131A
#define COL_CARD_BORDER 0xFF282836
#define COL_TVS_RED     0xFFE50914
#define COL_TVS_RED_DK  0xFF7A040A
#define COL_TVS_BLUE    0xFF0055AA
#define COL_WHITE       0xFFFFFFFF
#define COL_SILVER      0xFFB0B4C0
#define COL_MUTED       0xFF666A78
#define COL_GREEN       0xFF00E676
#define COL_AMBER       0xFFFFB300
#define COL_CYAN        0xFF00E5FF

static volatile int running = 1;
static uint32_t backbuf[W * H];

static int fb_fd = -1;
static uint8_t *fb_mem = NULL;
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
static size_t fb_size = 0;

/* Touch state (landscape coordinates) */
static int touch_fd = -1;
static int kpd_fd = -1;
static int touch_raw_x = 0, touch_raw_y = 0;
static int touch_down = 0;
static int touch_just_pressed = 0;
static int touch_x = 0, touch_y = 0;

/* Navigation tabs */
enum { TAB_COCKPIT = 0, TAB_TELEMETRY = 1, TAB_SYSTEM = 2 };
static int current_tab = TAB_COCKPIT;
static int brightness_level = 200;

/* Compact 8x8 bitmap font (ASCII 32..126) */
#include "font8x8.h"

static void sig_handler(int s) {
    (void)s;
    running = 0;
}

static inline void put_px(int x, int y, uint32_t col) {
    if ((unsigned)x < W && (unsigned)y < H) {
        backbuf[y * W + x] = col;
    }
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

static void draw_rect_border(int x, int y, int w, int h, int t, uint32_t col) {
    fill_rect(x, y, w, t, col);
    fill_rect(x, y + h - t, w, t, col);
    fill_rect(x, y, t, h, col);
    fill_rect(x + w - t, y, t, h, col);
}

static void draw_circle_arc(int cx, int cy, int r, int thickness, float start_deg, float end_deg, uint32_t col) {
    float step = 0.4f;
    for (float a = start_deg; a <= end_deg; a += step) {
        float rad = a * 3.14159265f / 180.0f;
        float ca = cosf(rad);
        float sa = sinf(rad);
        for (int dr = 0; dr < thickness; dr++) {
            int px = cx + (int)((r - dr) * ca);
            int py = cy + (int)((r - dr) * sa);
            put_px(px, py, col);
        }
    }
}

static void draw_char_scaled(int x, int y, char c, uint32_t col, int scale) {
    if (c < 32 || c > 126) c = '?';
    const uint8_t *glyph = font8x8_basic[(int)c - 32];
    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        for (int col_i = 0; col_i < 8; col_i++) {
            if (bits & (1 << col_i)) {
                if (scale == 1) {
                    put_px(x + col_i, y + row, col);
                } else {
                    fill_rect(x + col_i * scale, y + row * scale, scale, scale, col);
                }
            }
        }
    }
}

static void draw_text(int x, int y, const char *s, uint32_t col, int scale) {
    while (*s) {
        draw_char_scaled(x, y, *s, col, scale);
        x += 8 * scale;
        s++;
    }
}

static int read_sysfs_str(const char *path, char *buf, size_t len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, len - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) {
        buf[--n] = '\0';
    }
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
    if (fb_fd < 0) {
        perror("open fb0");
        return -1;
    }
    if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(fb_fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        perror("fb ioctl");
        return -1;
    }
    fb_size = finfo.line_length * vinfo.yres_virtual;
    if (fb_size == 0) fb_size = vinfo.xres * vinfo.yres * (vinfo.bits_per_pixel / 8);
    fb_mem = mmap(NULL, fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb_mem == MAP_FAILED) {
        perror("mmap fb");
        return -1;
    }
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
                if (ev.code == ABS_MT_POSITION_X || ev.code == ABS_X) {
                    touch_raw_x = ev.value;
                } else if (ev.code == ABS_MT_POSITION_Y || ev.code == ABS_Y) {
                    touch_raw_y = ev.value;
                } else if (ev.code == ABS_MT_TRACKING_ID) {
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
                /* Portrait 600x1024 rotated 90 deg CW -> Landscape 1024x600 */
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

static void present_fb(void) {
    if (!fb_mem) return;
    int portrait_hw = (vinfo.xres == 600 && vinfo.yres == 1024);

    if (vinfo.bits_per_pixel == 32) {
        uint32_t stride32 = finfo.line_length / 4;
        uint32_t *dst = (uint32_t *)fb_mem;
        if (portrait_hw) {
            for (int ly = 0; ly < H; ly++) {
                int px = 599 - ly;
                for (int lx = 0; lx < W; lx++) {
                    dst[lx * stride32 + px] = backbuf[ly * W + lx];
                }
            }
        } else {
            for (int ly = 0; ly < H && ly < (int)vinfo.yres; ly++) {
                memcpy(&dst[ly * stride32], &backbuf[ly * W], W * 4);
            }
        }
    } else if (vinfo.bits_per_pixel == 16) {
        uint32_t stride16 = finfo.line_length / 2;
        uint16_t *dst = (uint16_t *)fb_mem;
        if (portrait_hw) {
            for (int ly = 0; ly < H; ly++) {
                int px = 599 - ly;
                for (int lx = 0; lx < W; lx++) {
                    uint32_t c = backbuf[ly * W + lx];
                    uint16_t rgb565 = (uint16_t)((((c >> 16) & 0xF8) << 8) |
                                                 (((c >> 8) & 0xFC) << 3) |
                                                 ((c & 0xF8) >> 3));
                    dst[lx * stride16 + px] = rgb565;
                }
            }
        } else {
            for (int ly = 0; ly < H && ly < (int)vinfo.yres; ly++) {
                for (int lx = 0; lx < W; lx++) {
                    uint32_t c = backbuf[ly * W + lx];
                    dst[ly * stride16 + lx] = (uint16_t)((((c >> 16) & 0xF8) << 8) |
                                                          (((c >> 8) & 0xFC) << 3) |
                                                          ((c & 0xF8) >> 3));
                }
            }
        }
    }
    vinfo.yoffset = 0;
    vinfo.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
    if (ioctl(fb_fd, FBIOPAN_DISPLAY, &vinfo) < 0) {
        ioctl(fb_fd, FBIOPUT_VSCREENINFO, &vinfo);
    }
}

static void draw_header(int bat_pct, const char *bat_status, float temp_c) {
    /* TVS Racing Tricolour Accent Bar */
    fill_rect(0, 0, 341, 5, COL_TVS_RED);
    fill_rect(341, 0, 342, 5, COL_WHITE);
    fill_rect(683, 0, 341, 5, COL_TVS_BLUE);

    fill_rect(0, 5, W, 62, 0xFF0E0E14);
    fill_rect(0, 66, W, 1, COL_CARD_BORDER);

    draw_text(24, 22, "APACHE", COL_TVS_RED, 3);
    draw_text(172, 22, "OS", COL_WHITE, 3);
    draw_text(234, 28, "| TVS RTR 160 4V COCKPIT", COL_SILVER, 2);

    /* Clock + Battery Pill */
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char clk[64];
    snprintf(clk, sizeof(clk), "%02d:%02d  BAT %d%% (%s)  %.1fC",
             tm ? tm->tm_hour : 0, tm ? tm->tm_min : 0,
             bat_pct, bat_status, temp_c);
    draw_text(570, 28, clk, bat_pct < 15 ? COL_AMBER : COL_GREEN, 2);
}

static void draw_nav_bar(void) {
    int y = H - 72;
    fill_rect(0, y, W, 72, 0xFF0C0C12);
    fill_rect(0, y, W, 1, COL_CARD_BORDER);

    const char *labels[3] = {"COCKPIT", "TELEMETRY", "SYSTEM"};
    int bw = 280, bh = 48;
    int start_x = 62;
    for (int i = 0; i < 3; i++) {
        int bx = start_x + i * 310;
        int by = y + 12;
        int active = (current_tab == i);
        fill_rect(bx, by, bw, bh, active ? COL_TVS_RED : COL_CARD);
        draw_rect_border(bx, by, bw, bh, 2, active ? COL_WHITE : COL_CARD_BORDER);
        draw_text(bx + 68, by + 16, labels[i], COL_WHITE, 2);
        if (hit_box(bx, by, bw, bh)) {
            current_tab = i;
        }
    }
}

static void render_cockpit(int bat_pct, int volt_mv, int curr_ma, float temp_c, unsigned long free_mb, unsigned long total_mb) {
    /* Left Card: Digital Tachometer / Speed Cluster */
    fill_rect(24, 86, 480, 420, COL_CARD);
    draw_rect_border(24, 86, 480, 420, 2, COL_CARD_BORDER);

    draw_text(44, 104, "RACING CLUSTER", COL_SILVER, 2);
    draw_circle_arc(264, 306, 155, 18, 135.0f, 405.0f, 0xFF22222E);
    draw_circle_arc(264, 306, 155, 18, 135.0f, 290.0f, COL_TVS_RED);
    draw_circle_arc(264, 306, 155, 18, 290.0f, 345.0f, COL_AMBER);

    draw_text(215, 256, "000", COL_WHITE, 5);
    draw_text(230, 316, "KM/H", COL_SILVER, 2);
    draw_text(182, 366, "SPORT MODE", COL_TVS_RED, 2);
    draw_text(168, 466, "GPS: READY FOR LINK", COL_CYAN, 2);

    /* Right Top Card: Power & Bike Mount */
    fill_rect(524, 86, 476, 200, COL_CARD);
    draw_rect_border(524, 86, 476, 200, 2, COL_CARD_BORDER);
    draw_text(544, 106, "POWER & MOUNT STATUS", COL_TVS_RED, 2);

    char line1[64], line2[64], line3[64];
    snprintf(line1, sizeof(line1), "BATTERY:  %d%%  (%d mV)", bat_pct, volt_mv);
    snprintf(line2, sizeof(line2), "CURRENT:  %d mA", curr_ma);
    snprintf(line3, sizeof(line3), "TEMP:     %.1f C", temp_c);
    draw_text(544, 146, line1, COL_WHITE, 2);
    draw_text(544, 182, line2, COL_GREEN, 2);
    draw_text(544, 218, line3, COL_SILVER, 2);

    /* Right Bottom Card: Linux OS Runtime */
    fill_rect(524, 306, 476, 200, COL_CARD);
    draw_rect_border(524, 306, 476, 200, 2, COL_CARD_BORDER);
    draw_text(544, 326, "APACHEOS LINUX KERNEL", COL_CYAN, 2);
    snprintf(line1, sizeof(line1), "RAM FREE: %lu / %lu MB", free_mb, total_mb);
    snprintf(line2, sizeof(line2), "USB SSH:  172.16.42.1");
    snprintf(line3, sizeof(line3), "BRIGHT:   %d / 255", brightness_level);
    draw_text(544, 366, line1, COL_WHITE, 2);
    draw_text(544, 402, line2, COL_GREEN, 2);
    draw_text(544, 438, line3, COL_SILVER, 2);
}

static void render_telemetry(int bat_pct, int volt_mv, int curr_ma, float temp_c, long uptime_s) {
    fill_rect(24, 86, 976, 420, COL_CARD);
    draw_rect_border(24, 86, 976, 420, 2, COL_CARD_BORDER);
    draw_text(48, 110, "LIVE HARDWARE & KERNEL TELEMETRY", COL_TVS_RED, 2);

    char buf[128];
    snprintf(buf, sizeof(buf), "DEVICE:   LENOVO TAB M7 (TB-7305X / MT8765WB)");
    draw_text(48, 160, buf, COL_WHITE, 2);
    snprintf(buf, sizeof(buf), "DISPLAY:  1024x600 LANDSCAPE (RAW FB0, 0%% ANDROID)");
    draw_text(48, 198, buf, COL_SILVER, 2);
    snprintf(buf, sizeof(buf), "UPTIME:   %ld SECONDS", uptime_s);
    draw_text(48, 236, buf, COL_CYAN, 2);
    snprintf(buf, sizeof(buf), "BATTERY:  %d%% | %d mV | %d mA | %.1f C", bat_pct, volt_mv, curr_ma, temp_c);
    draw_text(48, 274, buf, COL_GREEN, 2);
    snprintf(buf, sizeof(buf), "TOUCH:    %s  |  KEYPAD: %s",
             touch_fd >= 0 ? "ACTIVE (EVDEV)" : "MISSING",
             kpd_fd >= 0 ? "ACTIVE (EVDEV)" : "MISSING");
    draw_text(48, 312, buf, COL_SILVER, 2);
    snprintf(buf, sizeof(buf), "LAST TAP: X=%d Y=%d", touch_x, touch_y);
    draw_text(48, 350, buf, COL_AMBER, 2);
}

static void render_system(void) {
    fill_rect(24, 86, 976, 420, COL_CARD);
    draw_rect_border(24, 86, 976, 420, 2, COL_CARD_BORDER);
    draw_text(48, 110, "SYSTEM & POWER CONTROLS", COL_TVS_RED, 2);

    /* Brightness buttons */
    fill_rect(48, 164, 210, 64, 0xFF1D1D28);
    draw_rect_border(48, 164, 210, 64, 2, COL_CARD_BORDER);
    draw_text(74, 188, "BRIGHT -", COL_WHITE, 2);
    if (hit_box(48, 164, 210, 64)) write_brightness(brightness_level - 40);

    fill_rect(280, 164, 210, 64, 0xFF1D1D28);
    draw_rect_border(280, 164, 210, 64, 2, COL_CARD_BORDER);
    draw_text(306, 188, "BRIGHT +", COL_WHITE, 2);
    if (hit_box(280, 164, 210, 64)) write_brightness(brightness_level + 40);

    /* Reboot & Power Off */
    fill_rect(48, 268, 280, 72, COL_TVS_BLUE);
    draw_rect_border(48, 268, 280, 72, 2, COL_WHITE);
    draw_text(88, 296, "REBOOT DEVICE", COL_WHITE, 2);
    if (hit_box(48, 268, 280, 72)) {
        sync();
        reboot(RB_AUTOBOOT);
    }

    fill_rect(356, 268, 280, 72, COL_TVS_RED_DK);
    draw_rect_border(356, 268, 280, 72, 2, COL_TVS_RED);
    draw_text(406, 296, "POWER OFF", COL_WHITE, 2);
    if (hit_box(356, 268, 280, 72)) {
        sync();
        reboot(RB_POWER_OFF);
    }
}

int main(void) {
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

    if (init_fb() < 0) return 1;
    init_inputs();
    write_brightness(200);

    while (running) {
        poll_inputs();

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

        fill_rect(0, 0, W, H, COL_BG);
        draw_header(bat_pct, bat_status, temp_d / 10.0f);

        if (current_tab == TAB_COCKPIT) {
            render_cockpit(bat_pct, volt_uv / 1000, curr_ua / 1000, temp_d / 10.0f, free_mb, total_mb);
        } else if (current_tab == TAB_TELEMETRY) {
            render_telemetry(bat_pct, volt_uv / 1000, curr_ua / 1000, temp_d / 10.0f, si.uptime);
        } else {
            render_system();
        }

        draw_nav_bar();
        present_fb();
        usleep(33000); /* ~30 FPS */
    }

    if (fb_mem && fb_mem != MAP_FAILED) munmap(fb_mem, fb_size);
    if (fb_fd >= 0) close(fb_fd);
    return 0;
}

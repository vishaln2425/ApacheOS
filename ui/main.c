/*
 * ApacheOS - Panoramic iDrive X style infotainment UI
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
#include <netinet/in.h>
#ifndef __APPLE__
#include <linux/fb.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <sys/sysinfo.h>
#endif
#include "../tools/aa_shm.h"
#include "../tools/link_shm.h"
#include "../tools/mirror_shm.h"
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#include "stb_image.h"
#include "font_ui.h"
#include "assets.h"
#include "car3d.h"
#include "icons_svg.h"
#include "logo_bmw.h"

#define W 1024
#define H 600
/* Layout is in 1024x600 logical px; the Mac preview renders at 2x for Retina */
#ifdef __APPLE__
#define SS 2
#else
#define SS 1
#endif
#define PW (W * SS)
#define PH (H * SS)

/* Panoramic iDrive X night palette */
#define COL_BG_NAVY      0xFF161C36
#define COL_BG_NAVY_BOT  0xFF11162B
#define COL_CARD_TOP     0xFF113478 /* slab face, top (iDrive X royal blue) */
#define COL_CARD_BOT     0xFF2F63BA /* slab face, bottom-right */
#define COL_CARD_EDGE    0xFF1890F4 /* lit left bevel */
#define COL_CARD_EDGE_LO 0xFF2479E6 /* lit bottom bevel */
#define COL_CARD_RIM     0xFF6A93DC /* glass rim along top and right */
#define COL_CARD_SEAM    0xFF0A2560 /* dark seam between bevel and face */
#define COL_TILE_TOP     0xFF4B7CCC /* shortcut tile inside a slab */
#define COL_TILE_BOT     0xFF3F70C6
#define CARD_SKEW        0.12f      /* iDrive X parallelogram lean: rows shift right going down */
#define COL_DOCK_TOP     0xFF161B33
#define COL_DOCK_BOT     0xFF0F1326
#define COL_MAP_WATER    0xFF3F6595
#define COL_MAP_WATER_D  0xFF375A88
#define COL_MAP_SHORE    0xFF587CAD
#define COL_MAP_LAND     0xFF252A3C
#define COL_MAP_LAND_2   0xFF2B3044
#define COL_MAP_PARK     0xFF29383F
#define COL_MAP_STREET   0xFF59617A
#define COL_MAP_STREET_M 0xFF737B93
#define COL_MAP_ART      0xFF9AA1B5
#define COL_MAP_FWY      0xFFD3D7E2
#define COL_MAP_CASING   0xFF161B2A
#define COL_BMW_SKY      0xFF1C69D4
#define COL_BMW_GLOW     0xFF3B82F6
#define COL_BMW_BLUE     0xFF1D4ED8
#define COL_M_RED        0xFFE11D48
#define COL_CLIM_BLUE    0xFF2F6BFF
#define COL_CLIM_RED     0xFFE5322D
#define COL_WHITE        0xFFF8FAFC
#define COL_TEXT_2       0xFFC9CEDD
#define COL_TEXT_3       0xFF9AA3BC
#define COL_SILVER       0xFF94A3B8
#define COL_MUTED        0xFF64748B
#define COL_GREEN        0xFF1DB954
#define COL_POI_GREEN    0xFF35A56A
#define COL_POI_PINK     0xFFE4698A
#define COL_POI_ORANGE   0xFFF0A03A
#define COL_AMBER        0xFFF59E0B
#define COL_CYAN         0xFF0EA5E9
#define COL_CARD_BORDER  0xFF263244
#define COL_SEL          COL_TXT_ACTIVE /* selected menu text / icon (BMW blue) */
#define COL_MISSED       0xFFF0525F
/* BMW glass palette */
#define COL_BMW_ICE      0xFF81C4FF /* M light blue */
#define COL_BMW_DEEP     0xFF0653B6 /* BMW dark blue */
#define COL_BMW_M_DARK   0xFF16588E
#define COL_BMW_M_RED    0xFFE7222E
#define COL_GLASS_ICE    0xFFBFD9FF
#define COL_GLASS_TOP    0xFF123F8F /* slab glass tint, top-left */
#define COL_GLASS_BOT    0xFF0A2A66 /* slab glass tint, bottom-right */

/* Home card theme: BMW iDrive X matte graphite slab, shared by every Home deck card.
 * Sampled from the BMW press photo, then lifted ~1.45x for its dark, blue-cast exposure. */
#define CARD_FILL_TOP        0xFF252E3B /* top-left of the diagonal fill */
#define CARD_FILL_BOTTOM     0xFF141A24 /* bottom-right */
#define CARD_ALPHA           236        /* ~92% opaque */
#define CARD_PRESS_LIFT      18         /* pressed: mix toward white, /256 (~7%) */
#define CARD_LIQUID_ALPHA    150        /* charging-screen liquid flowing inside the slab, /255; 0 turns it off */
#define CARD_LIQUID_SCALE    0.6f       /* liquid pattern size relative to the charging screen */
#define CARD_EDGE_HIGHLIGHT  0xFFFFFFFF /* 1px bevel catch-light, top and slanted left edges only */
#define CARD_EDGE_HL_ALPHA   32         /* ~12.5% */
#define CARD_ACCENT          0xFF1B5F9C /* matte BMW-blue bevel down the left edge (in the photo); 0 width disables */
#define CARD_ACCENT_W        5.0f
#define CARD_ACCENT_ALPHA    235
#define CARD_RADIUS          3
#define CARD_SHADOW_ALPHA    130        /* black ~51% */
#define CARD_SHADOW_DX       4.0f
#define CARD_SHADOW_DY       8.0f
#define CARD_SHADOW_BLUR     24.0f
#define CARD_THICK_COL       0xFF0B0D11 /* slab thickness strip along the bottom */
#define CARD_THICK_H         2.0f
#define CARD_LABEL_COLOR     0xFF8A919C
#define CARD_LABEL_PX        14.0f
#define CARD_TITLE_COLOR     0xFFF2F4F7
#define CARD_TITLE_PX        24.0f
#define CARD_SUBTITLE_COLOR  0xFF9AA1AC
#define CARD_SUBTITLE_PX     15.0f
#define CARD_ICON_COLOR      0xFFC9CED6
#define CARD_ICON_STROKE     1.5f
#define CARD_ART_COLOR       0xFF181B21
#define CARD_TILE_TOP        0xFF323945 /* key / pill inside a card */
#define CARD_TILE_BOTTOM     0xFF262B34

static volatile int running = 1;
static int launch_openauto = 0;
static int openauto_available = 0;
static uint32_t backbuf[PW * PH];
static uint32_t blurtmp[PW * PH];

/* Active draw target (screen backbuf, or the offscreen world map while it is baked) */
static uint32_t *cv = backbuf;
static int cv_w = PW, cv_h = PH;
/* Vertical clip in canvas pixels (the Home widget stack scrolls inside it) */
static int clip_y0 = 0, clip_y1 = PH;
/* Set while widget cards are baked offscreen: no backdrop blur (it reads the live screen) */
static int wg_baking = 0;

static void set_canvas(uint32_t *buf, int w, int h) { cv = buf; cv_w = w; cv_h = h; }

static int fb_fd = -1;
static uint8_t *fb_mem = NULL;
#ifndef __APPLE__
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
#else
extern int mac_init_window(int w, int h, int pw, int ph, const char *title);
extern void mac_poll_inputs(int *tx, int *ty, int *tdown, int *running_flag);
extern void mac_present_fb(const uint32_t *buf, int w, int h);
extern int mac_power_key; /* 'L' in the preview stands in for the power key */
#endif
static size_t fb_size = 0;
static int fb_page = 0;

/* Touch & keypad state */
static int touch_fd = -1;
static int kpd_fd = -1;
static int touch_raw_x = 0, touch_raw_y = 0;
static int touch_down = 0;
static int touch_just_pressed = 0;
static int touch_up_event = 0;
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

/* Phone companion link: state from apacheos-link (shm), commands via its control socket */
static link_shm_t *link_shm = NULL;
static int link_sock = -1;
static struct sockaddr_un link_addr;

static uint64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void init_link_ipc(void) {
    if (!link_shm) {
        int fd = open(LINK_SHM_PATH, O_RDONLY);
        struct stat st;
        if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(link_shm_t)) {
            void *p = mmap(NULL, sizeof(link_shm_t), PROT_READ, MAP_SHARED, fd, 0);
            if (p != MAP_FAILED) link_shm = (link_shm_t *)p;
        }
        if (fd >= 0) close(fd);
    }
    if (link_sock < 0) {
        link_sock = socket(AF_UNIX, SOCK_DGRAM, 0);
        memset(&link_addr, 0, sizeof(link_addr));
        link_addr.sun_family = AF_UNIX;
        snprintf(link_addr.sun_path, sizeof(link_addr.sun_path), "%s", LINK_CTRL_SOCK);
    }
}

static int link_up(void) { return link_shm && link_shm->magic == LINK_SHM_MAGIC && link_shm->connected; }

/* Phone screen mirror (live Google Maps etc.), decoded by aa_receiver --mirror */
static mirror_shm_t *mir_shm = NULL;
static uint32_t mir_last_seq = 0;
static uint64_t mir_last_ms = 0;
static float mirror_pan = 0.5f;
static int map_full = 0; /* map fills the whole screen */

static void init_mirror_ipc(void) {
    if (mir_shm) return;
    int fd = open(MIRROR_SHM_PATH, O_RDONLY);
    struct stat st;
    if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(mirror_shm_t)) {
        void *p = mmap(NULL, sizeof(mirror_shm_t), PROT_READ, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) mir_shm = (mirror_shm_t *)p;
    }
    if (fd >= 0) close(fd);
}

static void link_cmd(const char *fmt, ...) {
    if (link_sock < 0) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) sendto(link_sock, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1), 0,
                      (struct sockaddr *)&link_addr, sizeof(link_addr));
}

/* UTF-8 -> renderable ASCII (the UI font cache holds printable ASCII only) */
static void link_text(const char *src, size_t srcsz, char *out, size_t outsz) {
    static const char latin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
    size_t i = 0, o = 0;
    int last_space = 1;
    while (i < srcsz && src[i] && o + 4 < outsz) {
        unsigned char c = (unsigned char)src[i];
        unsigned cp;
        int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
        else { i++; continue; }
        if (i + (size_t)n > srcsz) break;
        for (int k = 1; k < n; k++) {
            unsigned char cc = (unsigned char)src[i + k];
            if ((cc & 0xC0) != 0x80) { n = k; cp = 0; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        i += (size_t)n;
        char one[2] = {0, 0};
        const char *rep = NULL;
        if (cp >= 32 && cp < 127) { one[0] = (char)cp; rep = one; }
        else if (cp == '\t' || cp == '\n' || cp == 0xA0) rep = " ";
        else if (cp == 0x20B9) rep = "Rs ";
        else if (cp == 0x2018 || cp == 0x2019 || cp == 0x201B) rep = "'";
        else if (cp == 0x201C || cp == 0x201D) rep = "\"";
        else if (cp == 0x2013 || cp == 0x2014 || cp == 0x2022 || cp == 0xB7) rep = "-";
        else if (cp == 0x2026) rep = "...";
        else if (cp >= 0xC0 && cp <= 0xFF) { one[0] = latin1[cp - 0xC0]; rep = one; }
        if (!rep) continue;
        for (const char *r = rep; *r && o + 1 < outsz; r++) {
            if (*r == ' ' && last_space) continue;
            out[o++] = *r;
            last_space = (*r == ' ');
        }
    }
    while (o && out[o - 1] == ' ') o--;
    out[o] = 0;
}
#define LINK_TEXT(field, buf) link_text((field), sizeof(field), (buf), sizeof(buf))

/* Tap-on-release (lets scrolling lists tell a drag from a tap) */
static int press_x0 = 0, press_y0 = 0, press_moved = 0, touch_released = 0;

static void update_gestures(void) {
    if (touch_just_pressed) { press_x0 = touch_x; press_y0 = touch_y; press_moved = 0; }
    if (touch_down && (abs(touch_x - press_x0) > 12 || abs(touch_y - press_y0) > 12)) press_moved = 1;
    touch_released = (touch_up_event && !touch_down && !press_moved);
}

static int tap_box(int x, int y, int w, int h) {
    return touch_released && press_x0 >= x && press_x0 <= x + w && press_y0 >= y && press_y0 <= y + h;
}

/* Views */
enum {
    VIEW_HOME = 0,
    VIEW_SPORT = 1,
    VIEW_MEDIA = 2,
    VIEW_APPS = 3,
    VIEW_VEHICLE = 4,
    VIEW_SYSTEM = 5,
    VIEW_PHONE = 6,
    VIEW_NOTIFS = 7,
    VIEW_CHARGING = 8
};
static int current_view = VIEW_HOME;
static int brightness_level = 225;
static int power_pressed = 0;
static int screen_off = 0;
static float climate_left = 24.0f;
static float climate_right = 21.0f;

enum { MODE_RAIN = 0, MODE_ROAD = 1, MODE_DYNAMIC = 2, MODE_RACE = 3 };
static int ride_mode = MODE_DYNAMIC;
static const char *mode_names[4] = {"RAIN", "COMFORT", "xDRIVE", "SPORT+"};
static const uint32_t mode_colors[4] = {COL_CYAN, COL_BMW_SKY, COL_BMW_SKY, COL_M_RED};

/* Map camera (world-space offset of the screen's top-left corner) */
#define MW 1600
#define MH 1100
#define MAP_CAM_X0 300.0f
#define MAP_CAM_Y0 250.0f
#define WMW (MW * SS)
#define WMH (MH * SS)
static uint32_t world_map[WMW * WMH];
static uint8_t land_mask[WMW * WMH];
static float map_cam_x = MAP_CAM_X0;
static float map_cam_y = MAP_CAM_Y0;
static int map_recentering = 0;
static int map_cruise = 1;
static float anim_phase = 0.0f;

/* Media state, mirrored from the phone (position extrapolated between updates) */
static int media_playing = 0;
static char media_title[96] = "";
static char media_artist[96] = "";
static char media_app[40] = "";
static uint32_t media_pos_base = 0, media_dur = 0;
static uint64_t media_pos_t0 = 0;

/* Phone/notification UI state */
static uint64_t frame_ms = 0;
static int sel_contact = -1;
static int notif_scroll = 0;
static uint64_t notif_seen_ms = 0;
static int notif_seen_init = 0;
static uint64_t toast_until = 0, toast_start = 0;
static char toast_app[40], toast_title[96], toast_text[160];
static int last_call_state = LINK_CALL_IDLE;
static uint64_t call_t0 = 0;
static int frame_aa_live = 0;

static int lap_running = 0;
static int lap_ms = 0;

/* ---- Typography ----
 * One table drives every text draw call. Sizes are em px in the 1024x600 logical space (the Mac
 * preview rasterises at SS=2), tuned against the iDrive X reference: Light / Regular everywhere,
 * Medium only for rare emphasis, never bold. Colours are the defaults; text_draw_c() overrides. */
enum { FACE_LIGHT, FACE_REGULAR, FACE_MEDIUM, FACE_COUNT };
#define COL_TXT_PRIMARY   0xFFF2F4F7
#define COL_TXT_SECONDARY 0xFF8E95A0
#define COL_TXT_ACTIVE    0xFF4FA3FF /* selected item text + icon (BMW blue) */
/* Left-rail signature, drawn rotated 90 deg CCW (reads bottom to top) */
#define SIG_TEXT_PREFIX   "Inspired by"
#define SIG_TEXT_BRAND    "BMW"
#define SIG_PREFIX_PX     14.0f
#define SIG_BRAND_PX      17.0f
#define SIG_BRAND_TRACK   1.5f   /* extra letter spacing in the wordmark, logical px */
#define SIG_GAP           7      /* either side of the roundel, logical px */
#define SIG_COLOR_PREFIX  COL_TXT_SECONDARY /* #8E95A0 */
#define SIG_COLOR_BRAND   COL_TXT_PRIMARY   /* #F2F4F7 */
#define SIG_ALPHA_PREFIX  255
#define SIG_ALPHA_BRAND   217    /* ~85% */
#define SIG_LOGO_D        20     /* roundel diameter, logical px; sits between "Inspired by" and "BMW" */
#define SIG_LOGO_ALPHA    230
#define SIG_X             40     /* centre of the rail column */
#define SIG_CENTER_Y      278    /* midway between the status bar (44) and the bottom bar (512) */
typedef struct {
    uint8_t face;
    uint8_t tabular; /* digits from the font's tnum set, unkerned, so clocks and set-points don't jitter */
    float px;
    uint32_t col;
} TextStyle;
enum {
    FONT_STATUS, FONT_STATUS_UNIT, FONT_BODY, FONT_SECONDARY, FONT_LABEL, FONT_TEMP, FONT_TEMP_UNIT,
    FONT_TINY, FONT_CAPTION, FONT_BUTTON, FONT_TITLE, FONT_TITLE_L, FONT_HEADLINE, FONT_HEADLINE_L,
    FONT_DISPLAY, FONT_DISPLAY_L, FONT_GAUGE, FONT_HERO, FONT_MAP_CITY, FONT_MAP_TOWN,
    FONT_SIG_PREFIX, FONT_SIG_BRAND, FONT_SPLASH_PREFIX, FONT_SPLASH_BRAND, FONT_SPLASH_CREDIT,
    FONT_COUNT
};
static const TextStyle text_styles[FONT_COUNT] = {
    [FONT_STATUS]      = {FACE_REGULAR, 1,  14.5f, COL_TXT_PRIMARY},   /* status bar: app title, outside temp, clock */
    [FONT_STATUS_UNIT] = {FACE_REGULAR, 0,   9.0f, COL_TXT_PRIMARY},   /* raised "°c" after the outside temp */
    [FONT_BODY]        = {FACE_REGULAR, 0,  18.0f, COL_TXT_PRIMARY},   /* list / menu items: "Calls", "Smith John" */
    [FONT_SECONDARY]   = {FACE_REGULAR, 0,  14.0f, COL_TXT_SECONDARY}, /* second lines: "Private", hints */
    [FONT_LABEL]       = {FACE_REGULAR, 0,  12.0f, COL_TXT_PRIMARY},   /* small labels, tabs "All / Missed" */
    [FONT_TEMP]        = {FACE_REGULAR, 1,  16.0f, COL_TXT_PRIMARY},   /* bottom-bar set-points "21.0" */
    [FONT_TEMP_UNIT]   = {FACE_REGULAR, 0,   9.0f, COL_TXT_PRIMARY},   /* raised "°" after a set-point */
    [FONT_TINY]        = {FACE_REGULAR, 0,   9.5f, COL_TXT_SECONDARY}, /* gauge ticks, map streets */
    [FONT_CAPTION]     = {FACE_REGULAR, 0,  10.5f, COL_TXT_SECONDARY}, /* badges, notification meta */
    [FONT_BUTTON]      = {FACE_REGULAR, 0,  13.0f, COL_TXT_PRIMARY},   /* buttons, tiles, section heads */
    [FONT_TITLE]       = {FACE_REGULAR, 0,  14.0f, COL_TXT_PRIMARY},   /* card / row titles, "My Phone" */
    [FONT_TITLE_L]     = {FACE_REGULAR, 0,  15.5f, COL_TXT_PRIMARY},   /* settings rows, app names */
    [FONT_HEADLINE]    = {FACE_LIGHT,   0,  20.0f, COL_TXT_PRIMARY},   /* card titles, search field, empty states */
    [FONT_HEADLINE_L]  = {FACE_LIGHT,   0,  22.0f, COL_TXT_PRIMARY},   /* caller name, keypad, next-turn distance */
    [FONT_DISPLAY]     = {FACE_LIGHT,   1,  29.0f, COL_TXT_PRIMARY},   /* dialled number, gear, nav distance */
    [FONT_DISPLAY_L]   = {FACE_LIGHT,   0,  34.0f, COL_TXT_PRIMARY},   /* now-playing title */
    [FONT_GAUGE]       = {FACE_LIGHT,   1,  51.0f, COL_TXT_PRIMARY},   /* speed / rpm readouts */
    [FONT_HERO]        = {FACE_LIGHT,   1, 113.0f, COL_TXT_PRIMARY},   /* charging percentage */
    [FONT_MAP_CITY]    = {FACE_MEDIUM,  0,  13.0f, COL_TXT_PRIMARY},   /* map: city name (the one Medium) */
    [FONT_MAP_TOWN]    = {FACE_REGULAR, 0,  11.0f, 0xFFE2E6F0},        /* map: town name */
    [FONT_SIG_PREFIX]  = {FACE_LIGHT,   0, SIG_PREFIX_PX, SIG_COLOR_PREFIX}, /* left-rail "Inspired by" */
    [FONT_SIG_BRAND]   = {FACE_MEDIUM,  0, SIG_BRAND_PX,  SIG_COLOR_BRAND},  /* left-rail "BMW" wordmark */
    [FONT_SPLASH_PREFIX] = {FACE_LIGHT,  0, 32.0f, COL_TXT_SECONDARY}, /* boot splash "Inspired by" */
    [FONT_SPLASH_BRAND]  = {FACE_MEDIUM, 0, 38.0f, COL_TXT_PRIMARY},   /* boot splash "BMW" */
    [FONT_SPLASH_CREDIT] = {FACE_LIGHT,  0, 19.0f, COL_TXT_SECONDARY}, /* boot splash credit line */
};
/* Top of a line box to its baseline, in em (keeps the layouts that were set with Roboto in place) */
#define TEXT_ASCENT_EM 0.9375f

static stbtt_fontinfo font_face[FACE_COUNT];
static int font_ready = 0;
static uint8_t gamma_lut[256];
static float style_scale[FONT_COUNT], style_cap[FONT_COUNT];
typedef struct {
    uint8_t *bmp;
    int w, h, xoff, yoff;
    float advance;
} CachedGlyph;
#define GLYPH_PHASES 4
/* Glyph slots: printable ASCII, Latin-1, a few punctuation marks, and the ten tabular digits */
static const uint16_t glyph_extra[] = {0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x2212};
#define GLYPH_EXTRA ((int)(sizeof(glyph_extra) / sizeof(glyph_extra[0])))
#define GLYPH_SLOTS (95 + 96 + GLYPH_EXTRA + 10)
static CachedGlyph glyph_cache[FONT_COUNT][GLYPH_SLOTS][GLYPH_PHASES];

/* Horizontal text clip with soft fade-out (used for truncated media titles) */
static int text_clip_x1 = 1 << 30;
static int text_fade_w = 0;

static const int8_t bayer4[4][4] = {
    {-4,  0, -3,  1},
    { 2, -2,  3, -1},
    {-3,  1, -4,  0},
    { 3, -1,  2, -2}
};

static inline uint32_t dither_px(int x, int y, uint32_t col) {
    int d = bayer4[y & 3][x & 3] / 3;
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

static inline uint32_t mix_px(uint32_t dst, uint32_t col, uint32_t a) {
    uint32_t inv = 255 - a;
    uint32_t r = ((((col >> 16) & 0xFF) * a) + (((dst >> 16) & 0xFF) * inv)) >> 8;
    uint32_t g = ((((col >> 8) & 0xFF) * a) + (((dst >> 8) & 0xFF) * inv)) >> 8;
    uint32_t b = (((col & 0xFF) * a) + ((dst & 0xFF) * inv)) >> 8;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static float ease_out_quart(float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    float u = 1.0f - t;
    return 1.0f - u * u * u * u;
}

/* Split a loop over [0, n) across the four Cortex-A53 cores (the caller runs the last slice). */
typedef void (*par_fn)(int i0, int i1, void *ctx);
typedef struct { par_fn fn; int i0, i1; void *ctx; } par_job;
static void *par_entry(void *p) { par_job *j = (par_job *)p; j->fn(j->i0, j->i1, j->ctx); return NULL; }
static void par_for(int n, par_fn fn, void *ctx) {
    enum { NT = 4 };
    pthread_t th[NT - 1];
    par_job jobs[NT];
    int started[NT - 1];
    for (int k = 0; k < NT; k++) { jobs[k].fn = fn; jobs[k].ctx = ctx; jobs[k].i0 = n * k / NT; jobs[k].i1 = n * (k + 1) / NT; }
    for (int k = 0; k < NT - 1; k++) started[k] = pthread_create(&th[k], NULL, par_entry, &jobs[k]) == 0;
    fn(jobs[NT - 1].i0, jobs[NT - 1].i1, ctx);
    for (int k = 0; k < NT - 1; k++) {
        if (started[k]) pthread_join(th[k], NULL);
        else fn(jobs[k].i0, jobs[k].i1, ctx);
    }
}

static inline void blend_px(int x, int y, uint32_t col, uint8_t a) {
    if ((unsigned)x >= (unsigned)cv_w || (unsigned)y >= (unsigned)cv_h || y < clip_y0 || y >= clip_y1 || a == 0) return;
    uint32_t *p = &cv[y * cv_w + x];
    *p = (a == 255) ? col : mix_px(*p, col, a);
}

static void fill_rect(int x, int y, int w, int h, uint32_t col) {
    x *= SS; y *= SS; w *= SS; h *= SS;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > cv_w ? cv_w : (x + w), y1 = (y + h) > cv_h ? cv_h : (y + h);
    if (y0 < clip_y0) y0 = clip_y0;
    if (y1 > clip_y1) y1 = clip_y1;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = &cv[yy * cv_w];
        for (int xx = x0; xx < x1; xx++) row[xx] = col;
    }
}

static void fill_rect_alpha(int x, int y, int w, int h, uint32_t col, uint8_t a) {
    x *= SS; y *= SS; w *= SS; h *= SS;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > cv_w ? cv_w : (x + w), y1 = (y + h) > cv_h ? cv_h : (y + h);
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) blend_px(xx, yy, col, a);
    }
}

static void draw_circle_aa(int cx, int cy, float r, uint32_t col, uint8_t alpha) {
    cx *= SS; cy *= SS; r *= SS;
    int x0 = (int)(cx - r - 2), y0 = (int)(cy - r - 2);
    int x1 = (int)(cx + r + 2), y1 = (int)(cy + r + 2);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= cv_w) x1 = cv_w - 1;
    if (y1 >= cv_h) y1 = cv_h - 1;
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

/* Float-centred AA circle (sub-pixel positioning for small glyph details) */
static void draw_circle_f(float cx, float cy, float r, uint32_t col, uint8_t alpha) {
    cx *= SS; cy *= SS; r *= SS;
    int x0 = (int)floorf(cx - r - 1.5f), y0 = (int)floorf(cy - r - 1.5f);
    int x1 = (int)ceilf(cx + r + 1.5f), y1 = (int)ceilf(cy + r + 1.5f);
    for (int yy = y0; yy <= y1; yy++) {
        float dy = (float)yy + 0.5f - cy;
        for (int xx = x0; xx <= x1; xx++) {
            float dx = (float)xx + 0.5f - cx;
            float d = sqrtf(dx * dx + dy * dy);
            float cov = r + 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blend_px(xx, yy, col, (uint8_t)(cov * alpha));
        }
    }
}

/* Smooth capsule SDF line (float endpoints) */
static void draw_line_f(float fx0, float fy0, float fx1, float fy1, float thickness, uint32_t col, uint8_t alpha) {
    fx0 *= SS; fy0 *= SS; fx1 *= SS; fy1 *= SS; thickness *= SS;
    float vx = fx1 - fx0, vy = fy1 - fy0;
    float len2 = vx * vx + vy * vy;
    float r = thickness * 0.5f;
    int minx = (int)floorf(fminf(fx0, fx1) - r - 2), maxx = (int)ceilf(fmaxf(fx0, fx1) + r + 2);
    int miny = (int)floorf(fminf(fy0, fy1) - r - 2), maxy = (int)ceilf(fmaxf(fy0, fy1) + r + 2);
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx >= cv_w) maxx = cv_w - 1;
    if (maxy >= cv_h) maxy = cv_h - 1;
    for (int yy = miny; yy <= maxy; yy++) {
        for (int xx = minx; xx <= maxx; xx++) {
            float px = (float)xx + 0.5f - fx0, py = (float)yy + 0.5f - fy0;
            float t = len2 > 0.001f ? (px * vx + py * vy) / len2 : 0.0f;
            if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
            float dx = px - t * vx, dy = py - t * vy;
            float d = sqrtf(dx * dx + dy * dy);
            float cov = r + 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blend_px(xx, yy, col, (uint8_t)(cov * alpha));
        }
    }
}

static void draw_line_aa(int x0, int y0, int x1, int y1, float thickness, uint32_t col, uint8_t alpha) {
    draw_line_f((float)x0, (float)y0, (float)x1, (float)y1, thickness, col, alpha);
}

/* Anti-aliased triangle rasterizer */
static inline float edge_fn(float ax, float ay, float bx, float by, float px, float py) {
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

static void fill_tri_aa(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t col, uint8_t alpha) {
    x0 *= SS; y0 *= SS; x1 *= SS; y1 *= SS; x2 *= SS; y2 *= SS;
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
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx >= cv_w) maxx = cv_w - 1;
    if (maxy >= cv_h) maxy = cv_h - 1;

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


/* Signed distance to a rounded rect (negative inside) */
static inline float rrect_sdf(float px, float py, float cx, float cy, float hw, float hh, float r) {
    float qx = fabsf(px - cx) - (hw - r);
    float qy = fabsf(py - cy) - (hh - r);
    float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
    return sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.0f) - r;
}

static void fill_rounded_pill(int x, int y, int w, int h, int r, uint32_t col, uint8_t alpha) {
    x *= SS; y *= SS; w *= SS; h *= SS; r *= SS;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > cv_w ? cv_w : (x + w), y1 = (y + h) > cv_h ? cv_h : (y + h);
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    float rr = (float)r;
    if (rr > w * 0.5f) rr = w * 0.5f;
    if (rr > h * 0.5f) rr = h * 0.5f;
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            float d = rrect_sdf((float)xx + 0.5f, (float)yy + 0.5f, cx, cy, w * 0.5f, h * 0.5f, rr);
            float cov = 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blend_px(xx, yy, col, (uint8_t)(cov * alpha));
        }
    }
}

/* Vertical-gradient rounded rect */
static void fill_rounded_grad(int x, int y, int w, int h, int r, uint32_t c_top, uint32_t c_bot, uint8_t alpha) {
    x *= SS; y *= SS; w *= SS; h *= SS; r *= SS;
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    for (int yy = y; yy < y + h; yy++) {
        uint32_t col = lerp_col(c_top, c_bot, (float)(yy - y) / (float)(h > 1 ? h - 1 : 1));
        for (int xx = x; xx < x + w; xx++) {
            float d = rrect_sdf((float)xx + 0.5f, (float)yy + 0.5f, cx, cy, w * 0.5f, h * 0.5f, (float)r);
            float cov = 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blend_px(xx, yy, col, (uint8_t)(cov * alpha));
        }
    }
}

/* 1px-ish rounded rect outline */
static void stroke_rounded(float x, float y, float w, float h, float r, float t, uint32_t col, uint8_t alpha) {
    x *= SS; y *= SS; w *= SS; h *= SS; r *= SS; t *= SS;
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    int x0 = (int)floorf(x - 2), y0 = (int)floorf(y - 2), x1 = (int)ceilf(x + w + 2), y1 = (int)ceilf(y + h + 2);
    for (int yy = y0; yy <= y1; yy++) {
        for (int xx = x0; xx <= x1; xx++) {
            float d = fabsf(rrect_sdf((float)xx + 0.5f, (float)yy + 0.5f, cx, cy, w * 0.5f, h * 0.5f, r));
            float cov = t * 0.5f + 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blend_px(xx, yy, col, (uint8_t)(cov * alpha));
        }
    }
}

/* 2-pass separable backdrop blur clipped strictly inside rounded-rect SDF */
static void blur_pass_buf(uint32_t *img, int x0, int y0, int x1, int y1, int rad) {
    /* Separable box blur with running sums and clamped edges: O(1) per pixel */
    int div = rad * 2 + 1;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *src = &img[yy * PW];
        uint32_t *dst = &blurtmp[yy * PW];
        uint32_t sr = 0, sg = 0, sb = 0;
        for (int k = -rad; k <= rad; k++) {
            int sx = x0 + k;
            if (sx < x0) sx = x0; else if (sx >= x1) sx = x1 - 1;
            uint32_t p = src[sx];
            sr += (p >> 16) & 0xFF; sg += (p >> 8) & 0xFF; sb += p & 0xFF;
        }
        for (int xx = x0; xx < x1; xx++) {
            dst[xx] = 0xFF000000u | ((sr / div) << 16) | ((sg / div) << 8) | (sb / div);
            int out = xx - rad, in = xx + rad + 1;
            if (out < x0) out = x0;
            if (in >= x1) in = x1 - 1;
            uint32_t po = src[out], pi = src[in];
            sr += ((pi >> 16) & 0xFF) - ((po >> 16) & 0xFF);
            sg += ((pi >> 8) & 0xFF) - ((po >> 8) & 0xFF);
            sb += (pi & 0xFF) - (po & 0xFF);
        }
    }
    for (int xx = x0; xx < x1; xx++) {
        uint32_t sr = 0, sg = 0, sb = 0;
        for (int k = -rad; k <= rad; k++) {
            int sy = y0 + k;
            if (sy < y0) sy = y0; else if (sy >= y1) sy = y1 - 1;
            uint32_t p = blurtmp[sy * PW + xx];
            sr += (p >> 16) & 0xFF; sg += (p >> 8) & 0xFF; sb += p & 0xFF;
        }
        for (int yy = y0; yy < y1; yy++) {
            img[yy * PW + xx] = 0xFF000000u | ((sr / div) << 16) | ((sg / div) << 8) | (sb / div);
            int out = yy - rad, in = yy + rad + 1;
            if (out < y0) out = y0;
            if (in >= y1) in = y1 - 1;
            uint32_t po = blurtmp[out * PW + xx], pi = blurtmp[in * PW + xx];
            sr += ((pi >> 16) & 0xFF) - ((po >> 16) & 0xFF);
            sg += ((pi >> 8) & 0xFF) - ((po >> 8) & 0xFF);
            sb += (pi & 0xFF) - (po & 0xFF);
        }
    }
}
static void blur_pass(int x0, int y0, int x1, int y1, int rad) { blur_pass_buf(backbuf, x0, y0, x1, y1, rad); }

/* Frozen-glass backdrop: copy a region of backbuf into dst, blur it heavily and lift it toward
 * icy white so the glass reads as frosted, not just darkened. */
static void frost_region(uint32_t *dst, int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > PW) x1 = PW;
    if (y1 > PH) y1 = PH;
    if (x1 <= x0 || y1 <= y0) return;
    for (int y = y0; y < y1; y++) memcpy(&dst[y * PW + x0], &backbuf[y * PW + x0], (size_t)(x1 - x0) * 4);
    for (int k = 0; k < 3; k++) blur_pass_buf(dst, x0, y0, x1, y1, 9 * SS);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) dst[y * PW + x] = mix_px(dst[y * PW + x], COL_GLASS_ICE, 28);
}

static void blur_backdrop_rounded_px(int x, int y, int w, int h, int r) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > PW ? PW : (x + w), y1 = (y + h) > PH ? PH : (y + h);
    if (y0 < clip_y0) y0 = clip_y0;
    if (y1 > clip_y1) y1 = clip_y1;
    if (x1 <= x0 || y1 <= y0) return;

    /* Save unblurred pixels in corner regions so blur never leaks outside rounded corners */
    float fr = (float)r;
    float cx = (float)x + w * 0.5f, cy = (float)y + h * 0.5f;
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            blurtmp[yy * PW + xx] = backbuf[yy * PW + xx];
        }
    }
    static uint32_t orig_save[PW * PH];
    for (int yy = y0; yy < y1; yy++) {
        memcpy(&orig_save[yy * PW + x0], &backbuf[yy * PW + x0], (size_t)(x1 - x0) * 4);
    }
    /* Three box passes approximate a Gaussian (sigma ~ 8px) */
    blur_pass(x0, y0, x1, y1, 7 * SS);
    blur_pass(x0, y0, x1, y1, 7 * SS);
    blur_pass(x0, y0, x1, y1, 7 * SS);
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            float qx = fabsf((float)xx + 0.5f - cx) - (w * 0.5f - fr);
            float qy = fabsf((float)yy + 0.5f - cy) - (h * 0.5f - fr);
            float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
            float sdf = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f)) - fr;
            if (sdf > 0.5f) {
                backbuf[yy * PW + xx] = orig_save[yy * PW + xx];
            }
        }
    }
}

static void blur_backdrop_rounded(int x, int y, int w, int h, int r) {
    blur_backdrop_rounded_px(x * SS, y * SS, w * SS, h * SS, r * SS);
}

/*
 * BMW iDrive 8.5 / Panoramic iDrive X Obsidian Glass Card:
 * Deep dark translucent glass with 2-pass rounded-clipped frosted blur,
 * 1px subtle border, and crisp 1px top-edge specular highlight.
 */
static void draw_idrive_3d_card(int x, int y, int w, int h, int r,
                                uint32_t tint_top, uint32_t tint_bot,
                                uint8_t bg_alpha, uint32_t accent_col, int has_accent) {
    x *= SS; y *= SS; w *= SS; h *= SS; r *= SS;
    int x0 = x - 6 * SS < 0 ? 0 : x - 6 * SS, y0 = y - 4 * SS < 0 ? 0 : y - 4 * SS;
    int x1 = (x + w + 6 * SS) > PW ? PW : (x + w + 6 * SS), y1 = (y + h + 10 * SS) > PH ? PH : (y + h + 10 * SS);
    float fr = (float)r;
    float cx = (float)x + w * 0.5f, cy = (float)y + h * 0.5f;

    /* Soft ambient drop shadow */
    for (int yy = y0; yy < y1; yy++) {
        for (int xx = x0; xx < x1; xx++) {
            float qx = fabsf((float)xx + 0.5f - cx) - (w * 0.5f - fr);
            float qy = fabsf((float)yy + 0.5f - (cy + 4.0f * SS)) - (h * 0.5f - fr);
            float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
            float sdf = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f)) - fr;
            if (sdf > 0.0f && sdf < 8.0f * SS) {
                float sa = (1.0f - sdf / (8.0f * SS));
                blend_px(xx, yy, 0xFF020408, (uint8_t)(sa * sa * 105.0f));
            }
        }
    }

    blur_backdrop_rounded_px(x, y, w, h, r);

    x0 = x - 1 < 0 ? 0 : x - 1; y0 = y - 1 < 0 ? 0 : y - 1;
    x1 = (x + w + 1) > PW ? PW : (x + w + 1); y1 = (y + h + 1) > PH ? PH : (y + h + 1);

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
            if (sdf > -1.25f * SS) {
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

static void draw_aa_arc(int cx, int cy, int r_outer, int thickness,
                        float start_deg, float end_deg,
                        uint32_t c_start, uint32_t c_end, uint8_t alpha) {
    cx *= SS; cy *= SS; r_outer *= SS; thickness *= SS;
    if (end_deg <= start_deg) return;
    int r_inner = r_outer - thickness;
    int pad = r_outer + 2;
    int x0 = cx - pad < 0 ? 0 : cx - pad, y0 = cy - pad < 0 ? 0 : cy - pad;
    int x1 = cx + pad >= cv_w ? cv_w - 1 : cx + pad, y1 = cy + pad >= cv_h ? cv_h - 1 : cy + pad;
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

/* Font: FONT_UI_FAMILY Light / Regular / Medium, 2x oversampled, gamma-corrected, kerned, sub-pixel positioned */
static void init_font(void) {
    static const unsigned char *const blobs[FACE_COUNT] = {font_ui_light, font_ui_regular, font_ui_medium};
    font_ready = 1;
    for (int f = 0; f < FACE_COUNT; f++)
        font_ready &= stbtt_InitFont(&font_face[f], blobs[f], stbtt_GetFontOffsetForIndex(blobs[f], 0));
    memset(glyph_cache, 0, sizeof(glyph_cache));
    for (int i = 0; i < 256; i++) {
        float t = (float)i / 255.0f;
        gamma_lut[i] = (uint8_t)(powf(t, 1.0f / 1.35f) * 255.0f + 0.5f);
    }
    if (!font_ready) return;
    for (int s = 0; s < FONT_COUNT; s++) {
        stbtt_fontinfo *fi = &font_face[text_styles[s].face];
        int x0, y0, x1, y1;
        style_scale[s] = stbtt_ScaleForMappingEmToPixels(fi, text_styles[s].px * SS);
        stbtt_GetCodepointBox(fi, 'H', &x0, &y0, &x1, &y1);
        style_cap[s] = (float)y1 * style_scale[s] / SS;
    }
}

static int utf8_next(const char **ps) {
    const unsigned char *s = (const unsigned char *)*ps;
    int c = s[0], n;
    if (c < 0x80) n = 0;
    else if ((c & 0xE0) == 0xC0) { c &= 0x1F; n = 1; }
    else if ((c & 0xF0) == 0xE0) { c &= 0x0F; n = 2; }
    else if ((c & 0xF8) == 0xF0) { c &= 0x07; n = 3; }
    else { *ps += 1; return '?'; }
    for (int i = 1; i <= n; i++) {
        if ((s[i] & 0xC0) != 0x80) { *ps += i; return '?'; }
        c = (c << 6) | (s[i] & 0x3F);
    }
    *ps += n + 1;
    return c;
}

static int glyph_slot(int cp) {
    if (cp >= 32 && cp <= 126) return cp - 32;
    if (cp >= 0xA0 && cp <= 0xFF) return 95 + cp - 0xA0;
    for (int i = 0; i < GLYPH_EXTRA; i++) if (glyph_extra[i] == cp) return 191 + i;
    if (cp >= FONT_UI_TNUM_BASE && cp < FONT_UI_TNUM_BASE + 10) return 191 + GLYPH_EXTRA + cp - FONT_UI_TNUM_BASE;
    return '?' - 32;
}

static int slot_cp(int slot) {
    if (slot < 95) return slot + 32;
    if (slot < 191) return 0xA0 + slot - 95;
    if (slot < 191 + GLYPH_EXTRA) return glyph_extra[slot - 191];
    return FONT_UI_TNUM_BASE + slot - 191 - GLYPH_EXTRA;
}

/* Code point as the style renders it: tabular styles swap 0-9 for the font's tnum glyphs */
static int style_cp(int st, int cp) {
    return (text_styles[st].tabular && cp >= '0' && cp <= '9') ? FONT_UI_TNUM_BASE + cp - '0' : cp;
}

static CachedGlyph *get_glyph(int st, int cp, int phase) {
    int slot = glyph_slot(cp);
    CachedGlyph *g = &glyph_cache[st][slot][phase];
    if (!g->bmp && font_ready) {
        stbtt_fontinfo *fi = &font_face[text_styles[st].face];
        float scale = style_scale[st];
        int c = slot_cp(slot), adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(fi, c, &adv, &lsb);
        g->advance = (float)adv * scale;

        int w2 = 0, h2 = 0, xo2 = 0, yo2 = 0;
        /* Rasterise at 2x with a quarter-pixel horizontal shift (sub-pixel positioning) */
        uint8_t *hi = stbtt_GetCodepointBitmapSubpixel(fi, scale * 2.0f, scale * 2.0f, phase * (2.0f / GLYPH_PHASES), 0.0f, c, &w2, &h2, &xo2, &yo2);
        if (hi && w2 > 0 && h2 > 0) {
            /* Align the 2x bitmap origin to even pixels so the 2x2 box filter stays on-grid */
            int padx = xo2 & 1, pady = yo2 & 1;
            int dw = (w2 + padx + 1) / 2, dh = (h2 + pady + 1) / 2;
            g->bmp = (uint8_t *)calloc((size_t)(dw * dh), 1);
            for (int y = 0; y < dh; y++) {
                for (int x = 0; x < dw; x++) {
                    int sum = 0;
                    for (int sy = 0; sy < 2; sy++) {
                        int ry = y * 2 + sy - pady;
                        if (ry < 0 || ry >= h2) continue;
                        for (int sx = 0; sx < 2; sx++) {
                            int rx = x * 2 + sx - padx;
                            if (rx >= 0 && rx < w2) sum += hi[ry * w2 + rx];
                        }
                    }
                    g->bmp[y * dw + x] = (uint8_t)(sum >> 2);
                }
            }
            g->w = dw; g->h = dh;
            g->xoff = (xo2 - padx) / 2; g->yoff = (yo2 - pady) / 2;
            stbtt_FreeBitmap(hi, NULL);
        } else {
            if (hi) stbtt_FreeBitmap(hi, NULL);
            g->bmp = (uint8_t *)calloc(1, 1); g->w = 0; g->h = 0;
        }
    }
    return g;
}

static float text_kern(int st, int prev, int cp) {
    if (!prev) return 0.0f;
    if (text_styles[st].tabular && ((prev >= '0' && prev <= '9') || (cp >= '0' && cp <= '9'))) return 0.0f;
    return (float)stbtt_GetCodepointKernAdvance(&font_face[text_styles[st].face], prev, cp) * style_scale[st];
}

static void text_draw_ca(int st, int x, int y, const char *s, uint32_t col, uint8_t alpha) {
    if (!font_ready || !s) return;
    int baseline = (int)lroundf(((float)y + text_styles[st].px * TEXT_ASCENT_EM) * SS);
    float cx = (float)(x * SS);
    int clip_x1 = text_clip_x1 >= (1 << 29) ? (1 << 30) : text_clip_x1 * SS;
    int fade_w = text_fade_w * SS;
    int prev = 0;
    int fade_x0 = clip_x1 - fade_w;
    while (*s) {
        int cp = utf8_next(&s);
        cx += text_kern(st, prev, cp);
        int ix = (int)floorf(cx);
        int phase = (int)((cx - (float)ix) * GLYPH_PHASES);
        if (phase >= GLYPH_PHASES) phase = GLYPH_PHASES - 1;
        CachedGlyph *g = get_glyph(st, style_cp(st, cp), phase);
        if (ix + g->xoff >= clip_x1) break;
        if (g->w > 0 && g->h > 0) {
            for (int row = 0; row < g->h; row++) {
                int py = baseline + g->yoff + row;
                if ((unsigned)py >= (unsigned)cv_h) continue;
                for (int col_i = 0; col_i < g->w; col_i++) {
                    int px = ix + g->xoff + col_i;
                    if ((unsigned)px >= (unsigned)cv_w || px >= clip_x1) continue;
                    uint32_t ga = gamma_lut[g->bmp[row * g->w + col_i]];
                    if (ga <= 2) continue;
                    uint32_t a = (ga * alpha) >> 8;
                    if (fade_w > 0 && px > fade_x0) a = (a * (uint32_t)(clip_x1 - px)) / (uint32_t)fade_w;
                    blend_px(px, py, col, (uint8_t)a);
                }
            }
        }
        cx += g->advance;
        prev = cp;
    }
}

static void text_draw_c(int st, int x, int y, const char *s, uint32_t col) { text_draw_ca(st, x, y, s, col, 255); }
static void text_draw(int st, int x, int y, const char *s) { text_draw_ca(st, x, y, s, text_styles[st].col, 255); }

static float text_wf(int st, const char *s) {
    if (!font_ready || !s) return 0.0f;
    float w = 0.0f;
    int prev = 0;
    while (*s) {
        int cp = utf8_next(&s);
        w += text_kern(st, prev, cp) + get_glyph(st, style_cp(st, cp), 0)->advance;
        prev = cp;
    }
    return w / SS;
}

static int text_w(int st, const char *s) { return (int)(text_wf(st, s) + 0.5f); }

static void text_center_c(int st, int cx, int y, const char *s, uint32_t col) { text_draw_c(st, cx - text_w(st, s) / 2, y, s, col); }
static void text_center(int st, int cx, int y, const char *s) { text_center_c(st, cx, y, s, text_styles[st].col); }

/* Rasterise a horizontal run into an 8-bit coverage buffer (canvas px), max-combining glyphs */
static float sig_run(uint8_t *buf, int bw, int bh, int st, float x, int baseline, const char *s, float track) {
    int prev = 0;
    while (*s) {
        int cp = utf8_next(&s);
        x += text_kern(st, prev, cp);
        int ix = (int)floorf(x);
        int phase = (int)((x - (float)ix) * GLYPH_PHASES);
        if (phase >= GLYPH_PHASES) phase = GLYPH_PHASES - 1;
        CachedGlyph *g = get_glyph(st, style_cp(st, cp), phase);
        for (int r = 0; r < g->h; r++) {
            int py = baseline + g->yoff + r;
            if ((unsigned)py >= (unsigned)bh) continue;
            for (int c = 0; c < g->w; c++) {
                int px = ix + g->xoff + c;
                if ((unsigned)px >= (unsigned)bw) continue;
                uint8_t a = gamma_lut[g->bmp[r * g->w + c]];
                if (a > buf[py * bw + px]) buf[py * bw + px] = a;
            }
        }
        x += g->advance + (*s ? track : 0.0f);
        prev = cp;
    }
    return x;
}

static uint8_t *sig_rot;          /* rotated coverage, sig_w x sig_h canvas px */
static int sig_w, sig_h, sig_split, sig_ox, sig_oy, sig_scale, sig_logo_cy;

static void sig_build(void) {
    free(sig_rot); sig_rot = NULL;
    const int pad = 2 * SS;
    float pw = text_wf(FONT_SIG_PREFIX, SIG_TEXT_PREFIX) * SS;
    float gap = (float)(SIG_LOGO_D + 2 * SIG_GAP) * SS, track = SIG_BRAND_TRACK * SS;
    float bwid = text_wf(FONT_SIG_BRAND, SIG_TEXT_BRAND) * SS + track * (float)(strlen(SIG_TEXT_BRAND) - 1);
    int hw = (int)ceilf(pw + gap + bwid) + 2 * pad;
    int asc = (int)ceilf(SIG_BRAND_PX * TEXT_ASCENT_EM * SS), desc = (int)ceilf(SIG_PREFIX_PX * 0.35f * SS);
    int hh = asc + desc + 2 * pad, baseline = pad + asc;
    uint8_t *hb = calloc((size_t)hw * hh, 1);
    if (!hb) return;
    float x = sig_run(hb, hw, hh, FONT_SIG_PREFIX, (float)pad, baseline, SIG_TEXT_PREFIX, 0.0f);
    int split = (int)(x + gap * 0.5f);
    float logo_mid = x + gap * 0.5f;
    sig_run(hb, hw, hh, FONT_SIG_BRAND, x + gap, baseline, SIG_TEXT_BRAND, track);
    /* 90 deg CCW: dst(x, y) = src(w-1-y, x); start of the string ends up at the bottom, baseline on the right */
    sig_w = hh; sig_h = hw;
    sig_rot = malloc((size_t)sig_w * sig_h);
    if (!sig_rot) { free(hb); return; }
    for (int y = 0; y < sig_h; y++)
        for (int xx = 0; xx < sig_w; xx++) sig_rot[y * sig_w + xx] = hb[xx * hw + (hw - 1 - y)];
    free(hb);
    sig_split = hw - 1 - split; /* rotated rows above this are the wordmark */
    /* Centre the cap band (baseline..cap height) on SIG_X, the advance length on SIG_CENTER_Y */
    float cap_mid = (float)baseline - style_cap[FONT_SIG_BRAND] * SS * 0.5f;
    sig_ox = (int)lroundf((float)(SIG_X * SS) - cap_mid);
    float run_mid = (float)pad + (pw + gap + bwid) * 0.5f;
    sig_oy = (int)lroundf((float)(SIG_CENTER_Y * SS) - ((float)(hw - 1) - run_mid));
    sig_logo_cy = sig_oy + (int)lroundf((float)(hw - 1) - logo_mid);
    sig_scale = SS;
}

/* BMW roundel from tools/logo (Wikimedia SVG), rotated 90 deg CCW with the text: dst(x, y) = src(n-1-y, x) */
static void draw_sig_logo(int cx, int cy) {
#if SS == 2
    const uint8_t *src = logo_bmw_40; const int n = LOGO_BMW_40_PX;
#else
    const uint8_t *src = logo_bmw_20; const int n = LOGO_BMW_20_PX;
#endif
    int x0 = cx - n / 2, y0 = cy - n / 2;
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            const uint8_t *p = &src[(x * n + (n - 1 - y)) * 4];
            if (p[3] <= 2) continue;
            uint32_t col = 0xFF000000u | ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
            blend_px(x0 + x, y0 + y, col, (uint8_t)((p[3] * SIG_LOGO_ALPHA) >> 8));
        }
    }
}

static void draw_signature(void) {
    if (!font_ready) return;
    if (!sig_rot || sig_scale != SS) sig_build();
    if (!sig_rot) return;
    for (int y = 0; y < sig_h; y++) {
        int brand = y < sig_split;
        uint32_t col = brand ? SIG_COLOR_BRAND : SIG_COLOR_PREFIX;
        uint32_t ga = brand ? SIG_ALPHA_BRAND : SIG_ALPHA_PREFIX;
        for (int x = 0; x < sig_w; x++) {
            uint32_t a = sig_rot[y * sig_w + x];
            if (a > 2) blend_px(sig_ox + x, sig_oy + y, col, (uint8_t)((a * ga) >> 8));
        }
    }
    draw_sig_logo(SIG_X * SS, sig_logo_cy);
}

/* Top-y that vertically centres the style's cap height on cy */
static int text_top(int st, int cy) {
    return cy - (int)lroundf(text_styles[st].px * TEXT_ASCENT_EM - style_cap[st] * 0.5f);
}

/* Value + small raised unit ("21.0" + "°", "31" + "°c"): the unit's cap top meets the value's cap top.
 * Returns the total width. */
static int text_value_unit(int st, int ust, int x, int cy, const char *v, const char *u, uint32_t col, uint8_t a, int draw) {
    float vw = text_wf(st, v), gap = text_styles[st].px * 0.06f;
    if (draw) {
        int vy = text_top(st, cy);
        float cap_top = (float)vy + text_styles[st].px * TEXT_ASCENT_EM - style_cap[st];
        int uy = (int)lroundf(cap_top - (text_styles[ust].px * TEXT_ASCENT_EM - style_cap[ust]));
        text_draw_ca(st, x, vy, v, col, a);
        text_draw_ca(ust, (int)lroundf((float)x + vw + gap), uy, u, col, a);
    }
    return (int)lroundf(vw + gap + text_wf(ust, u));
}

/* Map label: text with a soft dark halo */
static void text_halo(int st, int x, int y, const char *s, uint32_t col) {
    static const int8_t off[8][2] = {{-1,0},{1,0},{0,-1},{0,1},{-1,-1},{1,1},{-1,1},{1,-1}};
    for (int i = 0; i < 8; i++) text_draw_ca(st, x + off[i][0], y + off[i][1], s, 0xFF0E1220, i < 4 ? 150 : 90);
    text_draw_ca(st, x, y, s, col, 255);
}

/* Pre-baked ARGB sprite blitter */
/* ARGB sprite blitter, nearest-neighbour upscaled by n (and by the render scale) */
static void draw_argb_sprite_n(int x, int y, int w, int h, int n, const uint32_t *argb) {
    int k = n * SS;
    for (int row = 0; row < h * k; row++) {
        int py = y * SS + row;
        if ((unsigned)py >= (unsigned)cv_h) continue;
        for (int col_i = 0; col_i < w * k; col_i++) {
            int px = x * SS + col_i;
            if ((unsigned)px >= (unsigned)cv_w) continue;
            uint32_t c = argb[(row / k) * w + col_i / k];
            uint8_t a = (uint8_t)(c >> 24);
            if (a > 2) blend_px(px, py, c | 0xFF000000u, a);
        }
    }
}

static void draw_argb_sprite(int x, int y, int w, int h, const uint32_t *argb) {
    draw_argb_sprite_n(x, y, w, h, 1, argb);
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
static int init_fb(void) { return mac_init_window(W, H, PW, PH, "ApacheOS - BMW Panoramic iDrive X (macOS Preview)"); }
static void init_inputs(void) { touch_fd = 1; kpd_fd = 1; }
static void poll_inputs(void) {
    touch_just_pressed = 0;
    prev_touch_down = touch_down;
    prev_touch_x = touch_x;
    prev_touch_y = touch_y;
    int r = 1;
    mac_poll_inputs(&touch_x, &touch_y, &touch_down, &r);
    if (!r) running = 0;
    if (mac_power_key) { mac_power_key = 0; power_pressed = 1; }
    if (touch_down && !prev_touch_down) touch_just_pressed = 1;
    touch_up_event = (!touch_down && prev_touch_down);
}
static void present_fb(void) { mac_present_fb(backbuf, PW, PH); }
static void present_fb_region(int x0, int y0, int x1, int y1) { (void)x0; (void)y0; (void)x1; (void)y1; present_fb(); }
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

static int pwr_fd = -1; /* PMIC power key, when it is not on mtk-kpd */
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
        } else if (pwr_fd < 0 && (strstr(name, "pmic") || strstr(name, "pwrkey") || strstr(name, "power"))) {
            pwr_fd = fd;
        } else {
            close(fd);
        }
    }
}

static void poll_inputs(void) {
    touch_just_pressed = 0;
    touch_up_event = 0;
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
                        if (touch_down) touch_up_event = 1;
                        touch_down = 0;
                    }
                }
            } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
                if (ev.value && !touch_down) touch_just_pressed = 1;
                if (!ev.value && touch_down) touch_up_event = 1;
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
    if (pwr_fd >= 0) {
        while (read(pwr_fd, &ev, sizeof(ev)) == sizeof(ev))
            if (ev.type == EV_KEY && ev.value == 1 && ev.code == KEY_POWER) power_pressed = 1;
    }
    if (kpd_fd >= 0) {
        while (read(kpd_fd, &ev, sizeof(ev)) == sizeof(ev)) {
            if (ev.type == EV_KEY && ev.value == 1) {
                if (ev.code == KEY_VOLUMEUP) write_brightness(brightness_level + 35);
                if (ev.code == KEY_VOLUMEDOWN) write_brightness(brightness_level - 35);
                if (ev.code == KEY_POWER) power_pressed = 1;
            }
        }
    }
}

/* Copies backbuf[x0..x1) x [y0..y1) to the framebuffer. With page flipping, a partial copy is only
 * valid once both pages hold the same full frame, so the first present after a full one is widened. */
static int fb_other_page_stale = 0;

/* Rotate in tiles so each framebuffer row is written front to back: the panel memory is
 * write-combined, and a column-at-a-time loop scatters every write 2.4 KB apart. */
typedef struct { uint32_t *dst; uint32_t stride32; int x0, y0, y1, swap_rb; } rot_job;
static void rotate_cols(int i0, int i1, void *ctx) {
    const rot_job *r = (const rot_job *)ctx;
    for (int ty = r->y0; ty < r->y1; ty += 64) {
        int ty1 = ty + 64 < r->y1 ? ty + 64 : r->y1;
        for (int lx = r->x0 + i0; lx < r->x0 + i1; lx++) {
            uint32_t *drow = &r->dst[lx * r->stride32];
            const uint32_t *src = &backbuf[lx];
            if (r->swap_rb) {
                for (int ly = ty1 - 1; ly >= ty; ly--) {
                    uint32_t c = src[ly * W];
                    drow[599 - ly] = (c & 0xFF00FF00u) | ((c & 0xFFu) << 16) | ((c >> 16) & 0xFFu);
                }
            } else {
                for (int ly = ty1 - 1; ly >= ty; ly--) drow[599 - ly] = src[ly * W];
            }
        }
    }
}

static void present_fb_region(int x0, int y0, int x1, int y1) {
    if (!fb_mem) return;
    int portrait_hw = (vinfo.xres == 600 && vinfo.yres == 1024);
    int swap_rb = (vinfo.red.offset == 0 && vinfo.blue.offset == 16);
    int flipping = vinfo.yres_virtual >= vinfo.yres * 2;
    /* With page flipping the page being written last saw the frame before the previous one, so it
     * also needs whatever the previous present changed: write this region united with the last. */
    static int lx0 = 0, ly0 = 0, lx1 = W, ly1 = H;
    int rx0 = x0, ry0 = y0, rx1 = x1, ry1 = y1;
    if (flipping) {
        if (fb_other_page_stale) { x0 = 0; y0 = 0; x1 = W; y1 = H; fb_other_page_stale = 0; }
        if (lx0 < x0) x0 = lx0;
        if (ly0 < y0) y0 = ly0;
        if (lx1 > x1) x1 = lx1;
        if (ly1 > y1) y1 = ly1;
    }
    lx0 = rx0; ly0 = ry0; lx1 = rx1; ly1 = ry1;
    uint32_t y_off = 0;
    if (flipping) {
        fb_page = 1 - fb_page;
        y_off = fb_page * vinfo.yres;
    }
    if (vinfo.bits_per_pixel == 32) {
        uint32_t stride32 = finfo.line_length / 4;
        uint32_t *dst = (uint32_t *)fb_mem + y_off * stride32;
        if (portrait_hw) {
            rot_job rj = {dst, stride32, x0, y0, y1, swap_rb};
            if ((x1 - x0) * (y1 - y0) > 40000) par_for(x1 - x0, rotate_cols, &rj);
            else rotate_cols(0, x1 - x0, &rj);
        } else {
            for (int ly = y0; ly < y1 && ly < (int)vinfo.yres; ly++) {
                memcpy(&dst[ly * stride32 + x0], &backbuf[ly * W + x0], (size_t)(x1 - x0) * 4);
            }
        }
    }
    vinfo.yoffset = y_off;
    vinfo.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
    if (ioctl(fb_fd, FBIOPAN_DISPLAY, &vinfo) < 0) {
        ioctl(fb_fd, FBIOPUT_VSCREENINFO, &vinfo);
    }
}

static void present_fb(void) { present_fb_region(0, 0, W, H); }
#endif

/* =========================================================================
 * VECTOR GLYPHS
 * ========================================================================= */

/* Ring arc with float centre; angles in degrees, screen space (0 = +x, 90 = down) */
static void draw_ring_arc(float cx, float cy, float r, float t, float a0, float span, uint32_t col, uint8_t alpha) {
    cx *= SS; cy *= SS; r *= SS; t *= SS;
    float ro = r + t * 0.5f, ri = r - t * 0.5f;
    int x0 = (int)floorf(cx - ro - 1), x1 = (int)ceilf(cx + ro + 1);
    int y0 = (int)floorf(cy - ro - 1), y1 = (int)ceilf(cy + ro + 1);
    for (int yy = y0; yy <= y1; yy++) {
        for (int xx = x0; xx <= x1; xx++) {
            float dx = (float)xx + 0.5f - cx, dy = (float)yy + 0.5f - cy;
            float d = sqrtf(dx * dx + dy * dy);
            float cov = fminf(ro + 0.5f - d, d - ri + 0.5f);
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            if (span < 360.0f) {
                float deg = atan2f(dy, dx) * 57.2957795f;
                float rel = fmodf(deg - a0 + 720.0f, 360.0f);
                if (rel > span) continue;
            }
            blend_px(xx, yy, col, (uint8_t)(cov * alpha));
        }
    }
}

/* Navigation chevron pointing along `ang` (radians, 0 = up, clockwise) */
static void ico_nav_arrow(float cx, float cy, float s, float ang, uint32_t col, uint8_t a) {
    const float px[4] = {0.0f, 0.78f, 0.0f, -0.78f};
    const float py[4] = {-1.0f, 0.9f, 0.42f, 0.9f};
    float rx[4], ry[4], c = cosf(ang), sn = sinf(ang);
    for (int i = 0; i < 4; i++) {
        rx[i] = cx + (px[i] * c - py[i] * sn) * s;
        ry[i] = cy + (px[i] * sn + py[i] * c) * s;
    }
    fill_tri_aa(rx[0], ry[0], rx[1], ry[1], rx[2], ry[2], col, a);
    fill_tri_aa(rx[0], ry[0], rx[2], ry[2], rx[3], ry[3], col, a);
}

/* Unified icon family: 24px box, 2px strokes, round caps */
#define ICO_STROKE 2.0f

static void ico_polyline(float cx, float cy, const float (*p)[2], int n, float t, uint32_t col, uint8_t a) {
    for (int i = 1; i < n; i++) draw_line_f(cx + p[i - 1][0], cy + p[i - 1][1], cx + p[i][0], cy + p[i][1], t, col, a);
    for (int i = 1; i < n - 1; i++) draw_circle_f(cx + p[i][0], cy + p[i][1], t * 0.5f, col, a);
}

static void ico_car_front(float cx, float cy, uint32_t col, uint8_t a) {
    static const float roof[][2] = {{-7, -1}, {-5, -6.5f}, {5, -6.5f}, {7, -1}};
    ico_polyline(cx, cy, roof, 4, ICO_STROKE, col, a);
    stroke_rounded(cx - 10, cy - 1.5f, 20, 8, 2.5f, ICO_STROKE, col, a);
    draw_circle_f(cx - 6, cy + 2.5f, 1.5f, col, a);
    draw_circle_f(cx + 6, cy + 2.5f, 1.5f, col, a);
    fill_rounded_pill((int)(cx - 9), (int)(cy + 7), 4, 3, 1, col, a);
    fill_rounded_pill((int)(cx + 5), (int)(cy + 7), 4, 3, 1, col, a);
}

static void ico_car_top(float cx, float cy, uint32_t col, uint8_t a) {
    stroke_rounded(cx - 6.5f, cy - 11, 13, 22, 4.5f, ICO_STROKE, col, a);
    draw_line_f(cx - 4, cy - 4, cx + 4, cy - 4, ICO_STROKE, col, a);
    draw_line_f(cx - 4, cy + 6, cx + 4, cy + 6, ICO_STROKE, col, a);
}

static void ico_phone(float cx, float cy, uint32_t col, uint8_t a) {
    /* Classic handset, earpiece top-left, mouthpiece bottom-right */
    const float c = 0.7071f;
    float ux = c, uy = c;           /* handset axis (top-left -> bottom-right) */
    float nx = -c, ny = c;          /* outward normal (towards bottom-left) */
    float ex = cx - ux * 6.5f, ey = cy - uy * 6.5f;
    float mx = cx + ux * 6.5f, my = cy + uy * 6.5f;
    float bx = cx + nx * 3.2f, by = cy + ny * 3.2f;
    draw_line_f(ex + nx * 1.2f, ey + ny * 1.2f, bx, by, 3.4f, col, a);
    draw_line_f(bx, by, mx + nx * 1.2f, my + ny * 1.2f, 3.4f, col, a);
    draw_line_f(ex + nx * 1.5f, ey + ny * 1.5f, ex - nx * 2.8f, ey - ny * 2.8f, 4.6f, col, a);
    draw_line_f(mx + nx * 1.5f, my + ny * 1.5f, mx - nx * 2.8f, my - ny * 2.8f, 4.6f, col, a);
}

static void ico_apps(float cx, float cy, uint32_t col, uint8_t a) {
    for (int gy = 0; gy < 2; gy++)
        for (int gx = 0; gx < 2; gx++)
            fill_rounded_pill((int)(cx - 9 + gx * 10.5f), (int)(cy - 9 + gy * 10.5f), 8, 8, 2, col, a);
}


static void ico_bt(float cx, float cy, uint32_t col, uint8_t a) {
    static const float p1[][2] = {{-3.5f, -3.5f}, {3.5f, 3.5f}, {0, 7}, {0, -7}, {3.5f, -3.5f}, {-3.5f, 3.5f}};
    ico_polyline(cx, cy, p1, 6, 1.5f, col, a);
}



static void ico_battery_h(int x, int y, int pct, uint32_t col, uint8_t a) {
    stroke_rounded((float)x, (float)y, 21, 11, 3.0f, 1.3f, col, a);
    fill_rounded_pill(x + 22, y + 3, 2, 5, 1, col, a);
    int fw = (15 * (pct < 0 ? 0 : (pct > 100 ? 100 : pct))) / 100;
    if (fw > 0) fill_rounded_pill(x + 3, y + 3, fw, 5, 1, col, a);
}


static void ico_spotify(float cx, float cy) {
    draw_circle_f(cx, cy, 8.0f, COL_GREEN, 255);
    draw_ring_arc(cx, cy + 7.5f, 9.6f, 1.9f, 228, 84, 0xFF141A2E, 255);
    draw_ring_arc(cx, cy + 7.5f, 6.9f, 1.7f, 230, 80, 0xFF141A2E, 255);
    draw_ring_arc(cx, cy + 7.5f, 4.3f, 1.5f, 235, 70, 0xFF141A2E, 255);
}

static void ico_suggest(float cx, float cy, uint32_t col, uint8_t a) {
    fill_tri_aa(cx - 7, cy, cx - 1, cy - 5.5f, cx - 1, cy + 5.5f, col, a);
    fill_rounded_pill((int)(cx - 2), (int)(cy - 2.5f), 9, 5, 1, col, a);
}


/* =========================================================================
 * FLAT NIGHT-MODE CITY MAP (baked once into an offscreen world buffer)
 * ========================================================================= */
static float coast_w_at(float y) {
    float c = 858.0f + 14.0f * sinf(y * 0.013f) + 7.0f * sinf(y * 0.041f + 1.3f);
    if (y > 700.0f) c -= (y - 700.0f) * 0.06f;
    return c;
}

static float coast_e_at(float y) {
    float e = 1188.0f + 26.0f * sinf((y - 380.0f) * 0.012f) + 7.0f * sinf(y * 0.053f);
    if (y > 620.0f) e -= (y - 620.0f) * 0.24f;
    return e;
}

/* Coastline lookup tables so the bake loop stays cheap on Cortex-A53 */
static float tab_coast_w[MH], tab_coast_e[MH], tab_east_bay[MH];
static float tab_north[MW], tab_marin[MW];

static void init_coast_tables(void) {
    for (int y = 0; y < MH; y++) {
        tab_coast_w[y] = coast_w_at((float)y);
        tab_coast_e[y] = coast_e_at((float)y);
        tab_east_bay[y] = 1440.0f + 30.0f * sinf(y * 0.012f) + 20.0f * sinf(y * 0.031f);
    }
    for (int x = 0; x < MW; x++) {
        tab_north[x] = 372.0f + 14.0f * sinf(x * 0.021f) + 8.0f * sinf(x * 0.057f + 0.7f);
        tab_marin[x] = 300.0f + 7.0f * sinf(x * 0.009f) - fmaxf(0.0f, x - 700.0f) * 0.55f;
    }
}

static int in_ellipse(float x, float y, float cx, float cy, float rx, float ry) {
    float dx = (x - cx) / rx, dy = (y - cy) / ry;
    return dx * dx + dy * dy <= 1.0f;
}

/* 0 = water, 1 = city, 2 = other land, 3 = park */
static uint8_t classify_land(float x, float y) {
    int ix = (int)x, iy = (int)y;
    if (ix >= MW) ix = MW - 1;
    if (iy >= MH) iy = MH - 1;
    if (in_ellipse(x, y, 905, 840, 20, 30)) return 0;
    if (y > tab_north[ix] && x > tab_coast_w[iy] && x < tab_coast_e[iy]) {
        if (y > 588 && y < 604 && x < tab_coast_w[iy] + 240) return 3;
        if (in_ellipse(x, y, 935, 402, 58, 22)) return 3;
        if (in_ellipse(x, y, 1085, 845, 30, 22)) return 3;
        return 1;
    }
    if (y < tab_marin[ix]) return 2;
    if (x > tab_east_bay[iy]) return 2;
    if (in_ellipse(x, y, 1010, 236, 26, 18)) return 2;
    if (in_ellipse(x, y, 1072, 305, 6, 4)) return 2;
    if (in_ellipse(x, y, 1300, 394, 14, 10)) return 2;
    if (in_ellipse(x, y, 1284, 420, 10, 8)) return 2;
    return 0;
}

static float grid_cov(float u, float s, int *major) {
    float f = u / s;
    float k = floorf(f + 0.5f);
    float dist = fabsf(f - k) * s;
    *major = (((int)k) % 6) == 0;
    float hw = *major ? 0.75f : 0.45f;
    float cov = (hw - dist) * SS + 0.5f;
    return cov < 0.0f ? 0.0f : (cov > 1.0f ? 1.0f : cov);
}

static inline uint32_t hash2(int a, int b) {
    uint32_t h = (uint32_t)a * 374761393u + (uint32_t)b * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

/* City blocks with subtle per-block variation, quiet residential streets, brighter arterials */
static uint32_t street_shade(float x, float y, uint32_t base) {
    float ang, su, sv;
    if (y < 575.0f && x > 1030.0f) { ang = 0.0f; su = 11.0f; sv = 11.0f; }
    else if (x > 1045.0f && y < 790.0f) { ang = 0.785f; su = 13.0f; sv = 13.0f; }
    else if (y >= 790.0f) { ang = 0.30f; su = 15.0f; sv = 12.0f; }
    else { ang = 0.0f; su = 14.0f; sv = 10.0f; }
    float c = 1.0f, s = 0.0f;
    if (ang == 0.785f) { c = 0.70738827f; s = 0.70682518f; }
    else if (ang == 0.30f) { c = 0.95533649f; s = 0.29552021f; }
    float u = x * c + y * s + 3.0f, v = -x * s + y * c + 5.0f;

    uint32_t h = hash2((int)floorf(u / su), (int)floorf(v / sv));
    uint32_t block;
    if (h % 29u == 0u) block = COL_MAP_PARK;
    else if (h % 13u == 0u) block = lerp_col(base, 0xFF39415A, 0.55f);
    else block = lerp_col(base, 0xFF2F354B, 0.15f + (float)(h % 7u) * 0.05f);

    int mu = 0, mv = 0;
    float cu = grid_cov(u, su, &mu), cvv = grid_cov(v, sv, &mv);
    uint32_t out = block;
    if (cu > 0.0f) out = lerp_col(out, mu ? COL_MAP_STREET_M : COL_MAP_STREET, cu * (mu ? 0.9f : 0.6f));
    if (cvv > 0.0f) out = lerp_col(out, mv ? COL_MAP_STREET_M : COL_MAP_STREET, cvv * (mv ? 0.9f : 0.6f));
    return out;
}

static void draw_polyline(const float (*p)[2], int n, float casing, float width, uint32_t col, uint8_t a) {
    for (int i = 1; i < n; i++) draw_line_f(p[i - 1][0], p[i - 1][1], p[i][0], p[i][1], casing, COL_MAP_CASING, 170);
    for (int i = 1; i < n; i++) draw_line_f(p[i - 1][0], p[i - 1][1], p[i][0], p[i][1], width, col, a);
}

static void draw_poi(float x, float y, int kind) {
    if (kind == 0) {
        draw_circle_f(x, y, 8.0f, 0xFF0E1220, 110);
        draw_circle_f(x, y, 7.0f, COL_POI_GREEN, 255);
        draw_ring_arc(x, y, 7.0f, 1.2f, 0, 360, 0xFFE8F5EC, 210);
        draw_circle_f(x, y - 1.0f, 2.4f, COL_WHITE, 240);
        draw_line_f(x, y, x, y + 3.5f, 1.2f, COL_WHITE, 240);
    } else if (kind == 1) {
        draw_circle_f(x, y, 6.5f, 0xFF0E1220, 110);
        draw_circle_f(x, y, 5.5f, COL_POI_PINK, 255);
        draw_ring_arc(x, y, 5.5f, 1.1f, 0, 360, 0xFFFFE9EF, 210);
    } else {
        fill_rounded_pill((int)x - 6, (int)y - 6, 12, 12, 3, COL_POI_ORANGE, 255);
        draw_circle_f(x, y, 2.0f, COL_WHITE, 230);
    }
}

/* Optional picture map (tools/make_map_image.py writes map.jpg). It is cover-scaled (bilinear) into
 * the world buffer and replaces the vector map when present. */
static int load_map_image(void) {
    const char *paths[] = { getenv("APACHEOS_MAP"), "/usr/share/apacheos/map.jpg",
                            "rootfs/usr/share/apacheos/map.jpg", "../rootfs/usr/share/apacheos/map.jpg" };
    uint8_t *px = NULL;
    int w = 0, h = 0, n = 0;
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]) && !px; i++)
        if (paths[i]) px = stbi_load(paths[i], &w, &h, &n, 3);
    if (!px) return 0;
    if (w < 2 || h < 2) { stbi_image_free(px); return 0; }
    uint32_t iw = (uint32_t)w, ih = (uint32_t)h;
    float sc = fmaxf((float)WMW / iw, (float)WMH / ih);
    float ox = ((float)iw - WMW / sc) * 0.5f, oy = ((float)ih - WMH / sc) * 0.5f;
    for (int y = 0; y < WMH; y++) {
        float fy = oy + (y + 0.5f) / sc - 0.5f;
        if (fy < 0.0f) fy = 0.0f;
        if (fy > ih - 1.001f) fy = ih - 1.001f;
        int y0 = (int)fy;
        float ty = fy - y0;
        const uint8_t *r0 = px + (size_t)y0 * iw * 3, *r1 = r0 + (size_t)iw * 3;
        for (int x = 0; x < WMW; x++) {
            float fx = ox + (x + 0.5f) / sc - 0.5f;
            if (fx < 0.0f) fx = 0.0f;
            if (fx > iw - 1.001f) fx = iw - 1.001f;
            int x0 = (int)fx;
            float tx = fx - x0;
            const uint8_t *a = r0 + x0 * 3, *b = r1 + x0 * 3;
            uint32_t c = 0xFF000000u;
            for (int k = 0; k < 3; k++) {
                float top = a[k] + (a[k + 3] - a[k]) * tx, bot = b[k] + (b[k + 3] - b[k]) * tx;
                c |= (uint32_t)(top + (bot - top) * ty + 0.5f) << (16 - 8 * k);
            }
            world_map[y * WMW + x] = c;
        }
    }
    stbi_image_free(px);
    return 1;
}

static void bake_world_map(void) {
    if (load_map_image()) return;
    init_coast_tables();
    const float inv = 1.0f / SS;
    for (int y = 0; y < WMH; y++) {
        for (int x = 0; x < WMW; x++) land_mask[y * WMW + x] = classify_land((x + 0.5f) * inv, (y + 0.5f) * inv);
    }
    for (int y = 0; y < WMH; y++) {
        uint32_t water = lerp_col(COL_MAP_WATER, COL_MAP_WATER_D, (float)y / WMH);
        float ly = (y + 0.5f) * inv;
        for (int x = 0; x < WMW; x++) {
            float lx = (x + 0.5f) * inv;
            uint8_t k = land_mask[y * WMW + x];
            uint32_t c;
            if (k == 0) {
                int shore = (x > 0 && land_mask[y * WMW + x - 1]) || (x < WMW - 1 && land_mask[y * WMW + x + 1]) ||
                            (y > 0 && land_mask[(y - 1) * WMW + x]) || (y < WMH - 1 && land_mask[(y + 1) * WMW + x]);
                c = shore ? COL_MAP_SHORE : water;
            } else if (k == 1) {
                c = street_shade(lx, ly, COL_MAP_LAND);
            } else if (k == 3) {
                c = COL_MAP_PARK;
            } else {
                c = (lx > 1400.0f) ? street_shade(lx * 0.8f, ly * 0.8f, COL_MAP_LAND_2) : COL_MAP_LAND_2;
            }
            world_map[y * WMW + x] = dither_px(x, y, c);
        }
    }

    set_canvas(world_map, WMW, WMH);

    /* Arterials */
    static const float geary[][2] = {{880, 520}, {1000, 505}, {1100, 490}, {1180, 470}};
    static const float market[][2] = {{1195, 440}, {1130, 520}, {1060, 600}, {1010, 660}};
    static const float ave19[][2] = {{925, 560}, {930, 700}, {935, 830}, {950, 960}, {960, 1100}};
    static const float mission[][2] = {{1100, 600}, {1110, 760}, {1090, 900}, {1060, 1100}};
    static const float lincoln[][2] = {{880, 610}, {1000, 612}, {1110, 606}};
    static const float marin[][2] = {{760, 120}, {640, 70}, {560, 60}};
    draw_polyline(geary, 4, 3.4f, 1.6f, COL_MAP_ART, 225);
    draw_polyline(market, 4, 3.4f, 1.6f, COL_MAP_ART, 225);
    draw_polyline(ave19, 5, 3.4f, 1.6f, COL_MAP_ART, 225);
    draw_polyline(mission, 4, 3.4f, 1.6f, COL_MAP_ART, 225);
    draw_polyline(lincoln, 3, 3.4f, 1.6f, COL_MAP_ART, 225);
    draw_polyline(marin, 3, 3.4f, 1.6f, COL_MAP_ART, 225);
    float coastal[24][2], embar[16][2];
    for (int i = 0; i < 24; i++) { float y = 600.0f + i * 22.0f; coastal[i][0] = coast_w_at(y) + 6.0f; coastal[i][1] = y; }
    for (int i = 0; i < 16; i++) { float y = 395.0f + i * 15.0f; embar[i][0] = coast_e_at(y) - 5.0f; embar[i][1] = y; }
    draw_polyline((const float (*)[2])coastal, 24, 3.4f, 1.6f, COL_MAP_ART, 225);
    draw_polyline((const float (*)[2])embar, 16, 3.4f, 1.6f, COL_MAP_ART, 225);

    /* Freeways + bridges */
    static const float fwy101[][2] = {{1120, 1100}, {1128, 960}, {1150, 820}, {1160, 720}, {1130, 650}, {1075, 600},
                                      {1000, 560}, {950, 520}, {925, 460}, {905, 405}, {885, 372}, {872, 300},
                                      {862, 250}, {830, 190}, {760, 120}, {700, 60}, {660, 0}};
    static const float i280[][2] = {{900, 1100}, {930, 960}, {990, 860}, {1060, 790}, {1120, 730}, {1165, 680}, {1190, 630}};
    static const float i80[][2] = {{1190, 630}, {1205, 560}, {1215, 500}, {1240, 455}, {1290, 405}, {1340, 380}, {1440, 368}, {1600, 356}};
    static const float i880[][2] = {{1500, 240}, {1480, 500}, {1470, 800}, {1480, 1100}};
    draw_polyline(fwy101, 17, 4.8f, 2.6f, COL_MAP_FWY, 245);
    draw_polyline(i280, 7, 4.8f, 2.6f, COL_MAP_FWY, 245);
    draw_polyline(i80, 8, 4.8f, 2.6f, COL_MAP_FWY, 245);
    draw_polyline(i880, 4, 4.8f, 2.6f, COL_MAP_FWY, 245);

    /* POIs */
    static const float green[][2] = {{940, 425}, {1015, 470}, {1165, 415}, {900, 700}, {1120, 860}, {975, 545}};
    static const float pink[][2] = {{866, 470}, {868, 490}, {1210, 700}, {1185, 590}};
    static const float orange[][2] = {{1415, 330}, {1330, 210}};
    for (int i = 0; i < 6; i++) draw_poi(green[i][0], green[i][1], 0);
    for (int i = 0; i < 4; i++) draw_poi(pink[i][0], pink[i][1], 1);
    for (int i = 0; i < 2; i++) draw_poi(orange[i][0], orange[i][1], 2);

    text_halo(FONT_MAP_CITY, 1032, 392, "San Francisco", COL_WHITE);
    text_halo(FONT_MAP_TOWN, 874, 612, "Daly City", 0xFFE2E6F0);

    /* Neighbourhoods (letter-spaced caps) and street names */
    static const struct { int x, y; const char *t; } hoods[] = {
        {905, 532, "RICHMOND"}, {878, 736, "SUNSET"}, {1080, 712, "MISSION"}, {1120, 452, "NOB HILL"}, {1150, 560, "SOMA"}};
    for (int i = 0; i < 5; i++) {
        int hx = hoods[i].x;
        for (const char *p = hoods[i].t; *p; p++) {
            char ch[2] = {*p, 0};
            text_halo(FONT_TINY, hx, hoods[i].y, ch, 0xFF98A1B8);
            hx += text_w(FONT_TINY, ch) + 2;
        }
    }
    text_halo(FONT_TINY, 1004, 486, "Geary Blvd", 0xFFB4BBCD);
    text_halo(FONT_TINY, 936, 610, "Lincoln Way", 0xFFB4BBCD);
    text_halo(FONT_TINY, 1205, 372, "Bay Bridge", 0xFFB4BBCD);

    set_canvas(backbuf, PW, PH);
}

/* Left navy panel fade + top status shade, precomputed per column / row */
static uint8_t vig_a[PW];
static uint32_t vig_col[PH];
#define VIG_X1 620

/* Screen-edge vignette (BMW iDrive X bezel falloff). Darkens the background only: it runs after the
 * map / wallpaper and before any overlay. Sizes are fractions of the screen, strengths 0..1 of the
 * vignette colour at the very edge. Set VIGNETTE_ENABLE 0 (or APACHEOS_VIGNETTE=0) to compare. */
#ifndef VIGNETTE_ENABLE
#define VIGNETTE_ENABLE          1
#endif
#define VIGNETTE_BOTTOM_SIZE     0.18f
#define VIGNETTE_BOTTOM_STRENGTH 0.95f
#define VIGNETTE_LEFT_SIZE       0.10f
#define VIGNETTE_LEFT_STRENGTH   0.85f
#define VIGNETTE_TOP_SIZE        0.12f
#define VIGNETTE_TOP_STRENGTH    0.75f
#define VIGNETTE_RIGHT_SIZE      0.06f
#define VIGNETTE_RIGHT_STRENGTH  0.55f
#ifndef VIGNETTE_COLOR
#define VIGNETTE_COLOR           0xFF000000u
#endif

/* The edge combine 1 - (1-aL)(1-aR)(1-aT)(1-aB) is a product of a column term and a row term, so the
 * keep-factor is separable: m(x, y) = col[x] * row[y], each in 0..256. */
static uint16_t evig_col[PW], evig_row[PH];
static int evig_on = VIGNETTE_ENABLE;
static int evig_x0, evig_x1, evig_y0, evig_y1; /* untouched centre: [x0, x1) x [y0, y1) */

static float evig_ramp(float d, float size, float strength) {
    if (d >= size) return 0.0f;
    float t = 1.0f - d / size;
    return strength * t * t * (3.0f - 2.0f * t);
}

static void init_edge_vignette(void) {
    const char *env = getenv("APACHEOS_VIGNETTE");
    if (env) evig_on = atoi(env) != 0;
    float ls = VIGNETTE_LEFT_SIZE * PW, rs = VIGNETTE_RIGHT_SIZE * PW;
    float ts = VIGNETTE_TOP_SIZE * PH, bs = VIGNETTE_BOTTOM_SIZE * PH;
    evig_x0 = 0; evig_x1 = PW; evig_y0 = 0; evig_y1 = PH;
    for (int x = 0; x < PW; x++) {
        float c = (float)x + 0.5f;
        float k = (1.0f - evig_ramp(c, ls, VIGNETTE_LEFT_STRENGTH)) * (1.0f - evig_ramp(PW - c, rs, VIGNETTE_RIGHT_STRENGTH));
        evig_col[x] = (uint16_t)lroundf(k * 256.0f);
    }
    for (int y = 0; y < PH; y++) {
        float c = (float)y + 0.5f;
        float k = (1.0f - evig_ramp(c, ts, VIGNETTE_TOP_STRENGTH)) * (1.0f - evig_ramp(PH - c, bs, VIGNETTE_BOTTOM_STRENGTH));
        evig_row[y] = (uint16_t)lroundf(k * 256.0f);
    }
    while (evig_x0 < PW && evig_col[evig_x0] < 256) evig_x0++;
    while (evig_x1 > evig_x0 && evig_col[evig_x1 - 1] < 256) evig_x1--;
    while (evig_y0 < PH && evig_row[evig_y0] < 256) evig_y0++;
    while (evig_y1 > evig_y0 && evig_row[evig_y1 - 1] < 256) evig_y1--;
}

/* 4x4 ordered-dither rounding bias (0..255) so the dark ramp shows no 8-bit steps. */
static const uint8_t evig_dither[4][4] = {
    {  8, 136,  40, 168 }, { 200,  72, 232, 104 },
    { 56, 184,  24, 152 }, { 248, 120, 216,  88 }};

/* out = (c*m + COLOR*(256-m) + bias) >> 8 per channel, R and B in one multiply. m is 0..256. */
static void evig_span(uint32_t *row, int y, int x0, int x1) {
    const uint32_t vrb = VIGNETTE_COLOR & 0xFF00FFu, vg = VIGNETTE_COLOR & 0x00FF00u;
    uint32_t rm = evig_row[y];
    const uint8_t *dr = evig_dither[y & 3];
    for (int x = x0; x < x1; x++) {
        uint32_t m = (evig_col[x] * rm + 128) >> 8; /* m == 256 reproduces c exactly: no branch */
        uint32_t c = row[x], im = 256 - m, d = dr[x & 3];
        uint32_t rb = (((c & 0xFF00FFu) * m + vrb * im + d * 0x010001u) >> 8) & 0xFF00FFu;
        uint32_t g = (((c & 0x00FF00u) * m + vg * im + (d << 8)) >> 8) & 0x00FF00u;
        row[x] = 0xFF000000u | rb | g;
    }
}

typedef struct { int x0, x1, y0, y1; } evig_job;

/* Rows are dealt round-robin to the cores (slice k takes y0+k, y0+k+4, ...) so the full-width
 * top/bottom band rows are shared evenly. Only the edge bands are visited; the centre is skipped. */
static void evig_rows(int k0, int k1, void *ctx) {
    const evig_job *j = (const evig_job *)ctx;
    for (int k = k0; k < k1; k++) {
        for (int y = j->y0 + k; y < j->y1; y += 4) {
            uint32_t *row = &backbuf[y * PW];
            if (y < evig_y0 || y >= evig_y1) { evig_span(row, y, j->x0, j->x1); continue; }
            int a1 = j->x1 < evig_x0 ? j->x1 : evig_x0, b0 = j->x0 > evig_x1 ? j->x0 : evig_x1;
            if (j->x0 < a1) evig_span(row, y, j->x0, a1);
            if (b0 < j->x1) evig_span(row, y, b0, j->x1);
        }
    }
}

/* Pixel-space clip [x0, x1) x [y0, y1). */
static void apply_edge_vignette_px(int x0, int x1, int y0, int y1) {
    if (!evig_on || x1 <= x0 || y1 <= y0) return;
    evig_job j = {x0, x1, y0, y1};
    if ((x1 - x0) * (y1 - y0) >= 65536) par_for(4, evig_rows, &j);
    else evig_rows(0, 4, &j);
}

static void init_vignette(void) {
    init_edge_vignette();
    for (int x = 0; x < PW; x++) {
        float t = (((float)x + 0.5f) / SS - 440.0f) / 180.0f;
        if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
        t = t * t * (3.0f - 2.0f * t);
        vig_a[x] = (uint8_t)(210.0f * (1.0f - t));
    }
    for (int y = 0; y < PH; y++) vig_col[y] = lerp_col(COL_BG_NAVY, COL_BG_NAVY_BOT, (float)y / PH);
}

static int mirror_live(void) {
    if (!mir_shm || mir_shm->magic != MIRROR_MAGIC || !mir_shm->active) return 0;
    /* active is set on the first decoded frame and cleared on disconnect. The sender repeats the
     * last frame every ~66 ms even on a static map, so a frozen seq means a dead receiver: fall
     * back to the "not connected" map rather than show a stale picture forever. */
    if (mir_shm->seq != mir_last_seq) { mir_last_seq = mir_shm->seq; mir_last_ms = frame_ms; }
    return frame_ms - mir_last_ms < 8000;
}

static inline uint32_t yuv_px(int y, int u, int v) {
    int c = 298 * (y - 16), d = u - 128, e = v - 128;
    int r = (c + 409 * e + 128) >> 8;
    int g = (c - 100 * d - 208 * e + 128) >> 8;
    int b = (c + 516 * d + 128) >> 8;
    r = r < 0 ? 0 : (r > 255 ? 255 : r);
    g = g < 0 ? 0 : (g > 255 ? 255 : g);
    b = b < 0 ? 0 : (b > 255 ? 255 : b);
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* Live phone map as the full-bleed background: landscape streams fill the screen, portrait streams
 * are cover-cropped into the visible map area right of the cards (crop centre set by mirror_pan). */
static void render_mirror_clip(int cx0, int cy0, int cx1, int cy1) {
    uint32_t b = mir_shm->cur & 1;
    int sw = (int)mir_shm->w[b], sh = (int)mir_shm->h[b];
    for (int y = cy0 * SS; y < cy1 * SS; y++) {
        uint32_t c = vig_col[y];
        uint32_t *row = &backbuf[y * PW];
        for (int x = cx0 * SS; x < cx1 * SS; x++) row[x] = c;
    }
    if (sw < 16 || sh < 16 || sw > MIRROR_MAX_DIM || sh > MIRROR_MAX_DIM) return;
    const uint8_t *Yp = mir_shm->buf[b], *Up = Yp + sw * sh, *Vp = Up + (sw / 2) * (sh / 2);
    int tx0 = (sw > sh || map_full) ? 0 : 400, ty1 = map_full ? H : 512;
    float tw = (float)(W - tx0), th = (float)ty1;
    float sc = fmaxf(tw / sw, th / sh) * SS;
    float cx_src = (sw - tw * SS / sc) * 0.5f;
    /* A landscape map is rendered by the phone for this screen: keep it top-aligned so the
     * 600-row frame shows 1:1, its bottom rows sitting behind the dock on Home. */
    float cy_src = (sw > sh) ? 0.0f : (sh - th * SS / sc) * mirror_pan;
    uint32_t step = (uint32_t)(65536.0f / sc);
    int px0 = (cx0 > tx0 ? cx0 : tx0) * SS, px1 = cx1 * SS;
    int py0 = cy0 * SS, py1 = (cy1 < ty1 ? cy1 : ty1) * SS;
    uint32_t fx0 = (uint32_t)(cx_src * 65536.0f) + step / 2 + (uint32_t)(px0 - tx0 * SS) * step;
    for (int py = py0; py < py1; py++) {
        int sy = (int)(cy_src + (py + 0.5f) / sc);
        if (sy < 0) sy = 0; else if (sy >= sh) sy = sh - 1;
        const uint8_t *yr = Yp + sy * sw, *ur = Up + (sy >> 1) * (sw / 2), *vr = Vp + (sy >> 1) * (sw / 2);
        uint32_t *row = &backbuf[py * PW];
        uint32_t fx = fx0;
        for (int px = px0; px < px1; px++, fx += step) {
            int sx = (int)(fx >> 16);
            if (sx >= sw) sx = sw - 1;
            row[px] = yuv_px(yr[sx], ur[sx >> 1], vr[sx >> 1]);
        }
        /* Ramp out of the solid navy so the cropped map edge disappears under the vignette */
        if (tx0 > 0) {
            const int ramp = 60 * SS;
            for (int px = tx0 * SS; px < tx0 * SS + ramp; px++) {
                if (px < px0 || px >= px1) continue;
                row[px] = mix_px(row[px], vig_col[py], (uint32_t)(255 - 255 * (px - tx0 * SS) / ramp));
            }
        }
    }
}

static void render_mirror(void) { render_mirror_clip(0, 0, W, H); }

static void render_map(int aa_live) {
    if (!aa_live && mirror_live()) { render_mirror(); return; }
    if (aa_live) {
        if (SS == 1) {
            memcpy(backbuf, aa_shm->pixels, (size_t)W * H * sizeof(uint32_t));
        } else {
            for (int y = 0; y < PH; y++)
                for (int x = 0; x < PW; x++) backbuf[y * PW + x] = aa_shm->pixels[(y / SS) * W + x / SS];
        }
        return;
    }
    if (map_cam_x < 0) map_cam_x = 0;
    if (map_cam_x > MW - W) map_cam_x = MW - W;
    if (map_cam_y < 0) map_cam_y = 0;
    if (map_cam_y > MH - H) map_cam_y = MH - H;
    int ox = (int)map_cam_x * SS, oy = (int)map_cam_y * SS;
    for (int y = 0; y < PH; y++) memcpy(&backbuf[y * PW], &world_map[(y + oy) * WMW + ox], PW * sizeof(uint32_t));
}

static void apply_vignette_clip(int x0, int x1, int y0, int y1) {
    int px1 = x1 > VIG_X1 ? VIG_X1 : x1;
    for (int y = y0 * SS; y < y1 * SS; y++) {
        uint32_t *row = &backbuf[y * PW];
        uint32_t c = vig_col[y];
        for (int x = x0 * SS; x < px1 * SS; x++) row[x] = mix_px(row[x], c, vig_a[x]);
    }
    apply_edge_vignette_px(x0 * SS, x1 * SS, y0 * SS, y1 * SS);
}

static void apply_vignette(void) {
    for (int y = 0; y < PH; y++) {
        uint32_t *row = &backbuf[y * PW];
        uint32_t c = vig_col[y];
        for (int x = 0; x < VIG_X1 * SS; x++) row[x] = mix_px(row[x], c, vig_a[x]);
    }
    apply_edge_vignette_px(0, PW, 0, PH);
}

/* =========================================================================
 * PANORAMIC iDRIVE X CHROME
 * ========================================================================= */

/* Coverage of the iDrive X parallelogram slab at canvas pixel (px, py); geometry in canvas px. */
static inline float slab_cov(int px, int py, int x, int y, int w, int h, int r) {
    const float s = CARD_SKEW;
    float wb = w - s * h, hw = wb * 0.5f, hh = h * 0.5f;
    float off = s * ((float)py + 0.5f - y);
    float d = rrect_sdf((float)px + 0.5f - off, (float)py + 0.5f, x + hw, y + hh, hw, hh, (float)r);
    float cov = 0.5f - d;
    return cov <= 0.0f ? 0.0f : (cov > 1.0f ? 1.0f : cov);
}

/* iDrive X slab in matte graphite: parallelogram (rows lean right going down), a near-opaque dark
 * diagonal fill, a matte BMW-blue bevel down the left, a 1px catch-light along the top and left
 * edges, a thin thickness strip along the bottom and a soft offset drop shadow (CARD_* theme).
 * x..x+w is the full column. */
static void draw_slab_card(int x, int y, int w, int h, int r) {
    x *= SS; y *= SS; w *= SS; h *= SS;
    const float s = CARD_SKEW, R = (float)(r * SS);
    float wb = w - s * h, hw = wb * 0.5f, hh = h * 0.5f, cx = x + hw, cy = y + hh;
    const float sdx = CARD_SHADOW_DX * SS, sdy = CARD_SHADOW_DY * SS, sb = CARD_SHADOW_BLUR * SS * 0.5f;
    for (int yy = (int)(y + sdy - sb) - 1; yy < (int)(y + h + sdy + sb) + 1; yy++) {
        float py = (float)yy + 0.5f, off = s * (py - y), soff = s * (py - y - sdy);
        for (int xx = (int)(x + off - sb) - 2; xx < (int)(x + off + wb + sdx + sb) + 2; xx++) {
            float ds = rrect_sdf((float)xx + 0.5f - soff - sdx, py, cx, cy + sdy, hw, hh, R);
            if (ds >= sb) continue;
            float k = 0.5f - ds / (2.0f * sb);
            if (k > 1.0f) k = 1.0f;
            k = k * k * (3.0f - 2.0f * k);
            float c = 0.5f - rrect_sdf((float)xx + 0.5f - off, py, cx, cy, hw, hh, R);
            c = c <= 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
            blend_px(xx, yy, 0xFF000000, (uint8_t)(k * (1.0f - c) * CARD_SHADOW_ALPHA));
        }
    }
    for (int yy = y; yy < y + h; yy++) {
        float off = s * ((float)yy + 0.5f - y);
        float ty = (float)(yy - y) / (float)(h - 1), fy = (float)(yy - y), by = (float)(y + h - 1 - yy);
        int xa = (int)(x + off) - 1, xb = (int)(x + off + wb) + 2;
        for (int xx = xa; xx < xb; xx++) {
            float xs = (float)xx + 0.5f - off;
            float cov = 0.5f - rrect_sdf(xs, (float)yy + 0.5f, cx, cy, hw, hh, R);
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            float lx = xs - x, t = 0.5f * ty + 0.5f * (lx / wb);
            uint32_t fc = lerp_col(CARD_FILL_TOP, CARD_FILL_BOTTOM, t > 1.0f ? 1.0f : t);
            if (by < CARD_THICK_H * SS) fc = lerp_col(fc, CARD_THICK_COL, 0.75f);
            if (lx < CARD_ACCENT_W * SS) fc = lerp_col(fc, CARD_ACCENT, CARD_ACCENT_ALPHA / 255.0f);
            blend_px(xx, yy, dither_px(xx, yy, fc), (uint8_t)(cov * CARD_ALPHA));
            if (fy < 1.0f * SS || lx < 1.0f * SS)
                blend_px(xx, yy, CARD_EDGE_HIGHLIGHT, (uint8_t)(cov * CARD_EDGE_HL_ALPHA));
        }
    }
}

/* Liquid glass body: optional frosted backdrop, tinted translucent fill, curved sheen over the top
 * half, a rim that is bright on top and fades down the sides, and a blue glow along the bottom. */
static void glass_body(int x, int y, int w, int h, int r, uint32_t c_top, uint32_t c_bot, uint8_t a,
                       uint32_t rim_col, int rim_top, int rim_bot, int frost) {
    if (frost) blur_backdrop_rounded(x, y, w, h, r);
    float X = (float)(x * SS), Y = (float)(y * SS), Wd = (float)(w * SS), Hd = (float)(h * SS), R = (float)(r * SS);
    float cx = X + Wd * 0.5f, cy = Y + Hd * 0.5f;
    if (R > Wd * 0.5f) R = Wd * 0.5f;
    if (R > Hd * 0.5f) R = Hd * 0.5f;
    int y0 = (int)Y - 1, y1 = (int)(Y + Hd) + 1, x0 = (int)X - 1, x1 = (int)(X + Wd) + 1;
    for (int yy = y0; yy < y1; yy++) {
        float ty = ((float)yy + 0.5f - Y) / Hd;
        if (ty < 0.0f) ty = 0.0f; else if (ty > 1.0f) ty = 1.0f;
        uint32_t tint = lerp_col(c_top, c_bot, ty);
        float sheen = ty < 0.5f ? (1.0f - ty * 2.0f) * (1.0f - ty * 2.0f) * 34.0f : 0.0f;
        float glow = ty > 0.72f ? (ty - 0.72f) / 0.28f * 46.0f : 0.0f;
        uint8_t ra = (uint8_t)(rim_top + (rim_bot - rim_top) * ty);
        uint32_t rc = lerp_col(COL_WHITE, rim_col, ty);
        for (int xx = x0; xx < x1; xx++) {
            float d = rrect_sdf((float)xx + 0.5f, (float)yy + 0.5f, cx, cy, Wd * 0.5f, Hd * 0.5f, R);
            float cov = 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blend_px(xx, yy, dither_px(xx, yy, tint), (uint8_t)(cov * a));
            if (sheen > 0.0f && d < -1.0f * SS) blend_px(xx, yy, COL_WHITE, (uint8_t)(cov * sheen));
            if (glow > 0.0f) blend_px(xx, yy, COL_BMW_SKY, (uint8_t)(cov * glow));
            if (d > -1.1f * SS) blend_px(xx, yy, rc, (uint8_t)(cov * ra));
        }
    }
}

/* Translucent liquid-glass key (map overlay buttons) */
static void glass_button(int x, int y, int w, int h, int r) {
    glass_body(x, y, w, h, r, 0xFF1E4C9C, 0xFF0A1F4D, 128, COL_BMW_ICE, 190, 50, 1);
}

static void open_charging(void);

/* ---- Status bar (iDrive X): one thin row straight on the background, no pills; the edge vignette
 * keeps it readable. Left: low-beam indicator, then the open app's name over its content column.
 * Right, edge-to-edge evenly spaced on one centre line: outside temp, [bell], speaker, Bluetooth,
 * vehicle (battery), phone link, profile, clock. A pull-down handle sits centred at the very top. ---- */
#define STATUS_CY        18    /* shared centre line of every item */
#define STATUS_MARGIN    18    /* screen edge to the headlight glyph = clock to the screen edge */
#define STATUS_GAP       16    /* edge-to-edge spacing between right-hand items */
#define STATUS_ICON_A    230   /* ~90% white */
#define STATUS_STROKE    1.5f
#define STATUS_AVATAR_R  9.0f
#define STATUS_LAMP_COL  0xFF3DDC84
#define HANDLE_W         36
#define HANDLE_H         3
#define HANDLE_Y         3
#define HANDLE_ALPHA     64    /* white at 25% */

/* ISO low-beam tell-tale: a "D" lamp with four beams slanting down to the left; x0 is its left edge */
static void st_lowbeam(float x0, float cy, uint32_t col) {
    const float t = 1.3f, lx = x0 + 9.0f, r = 5.5f;
    draw_line_f(lx, cy - r, lx, cy + r, t, col, 255);
    draw_line_f(lx, cy - r, lx + 3.0f, cy - r, t, col, 255);
    draw_line_f(lx, cy + r, lx + 3.0f, cy + r, t, col, 255);
    draw_ring_arc(lx + 3.0f, cy, r, t, 270.0f, 180.0f, col, 255);
    for (int i = 0; i < 4; i++) {
        float y = cy - 4.5f + 3.0f * (float)i;
        draw_line_f(x0 + 6.5f, y, x0 + 0.5f, y + 2.2f, t, col, 255);
    }
}

static void st_speaker(float cx, float cy, uint32_t col, uint8_t a) {
    static const float p[][2] = {{-5.0f, -2.6f}, {-1.8f, -2.6f}, {2.6f, -6.5f}, {2.6f, 6.5f}, {-1.8f, 2.6f}, {-5.0f, 2.6f}, {-5.0f, -2.6f}};
    ico_polyline(cx, cy, p, 7, STATUS_STROKE, col, a);
}

static void st_phone(float cx, float cy, uint32_t col, uint8_t a) {
    stroke_rounded(cx - 4.0f, cy - 7.0f, 8.0f, 14.0f, 2.0f, STATUS_STROKE, col, a);
    draw_line_f(cx - 1.2f, cy + 4.6f, cx + 1.2f, cy + 4.6f, 1.2f, col, a);
}

static void st_bell(float cx, float cy, uint32_t col, uint8_t a) {
    draw_ring_arc(cx, cy - 1.5f, 4.2f, STATUS_STROKE, 180.0f, 180.0f, col, a);
    draw_line_f(cx - 4.2f, cy - 1.5f, cx - 4.6f, cy + 3.6f, STATUS_STROKE, col, a);
    draw_line_f(cx + 4.2f, cy - 1.5f, cx + 4.6f, cy + 3.6f, STATUS_STROKE, col, a);
    draw_line_f(cx - 6.0f, cy + 3.8f, cx + 6.0f, cy + 3.8f, STATUS_STROKE, col, a);
    draw_ring_arc(cx, cy + 4.6f, 1.8f, STATUS_STROKE, 0.0f, 180.0f, col, a);
}

/* Round profile picture: neutral grey head-and-shoulders silhouette (no user photo yet) */
static void st_avatar(float cx, float cy, float r) {
    const uint32_t bg = 0xFF4A515C, fg = 0xFFB4BAC4;
    float X = cx * SS, Y = cy * SS, R = r * SS;
    for (int yy = (int)(Y - R) - 1; yy <= (int)(Y + R) + 1; yy++) {
        for (int xx = (int)(X - R) - 1; xx <= (int)(X + R) + 1; xx++) {
            int in = 0, fig = 0;
            for (int sy = 0; sy < 4; sy++) {
                for (int sx = 0; sx < 4; sx++) {
                    float px = ((float)xx + (sx + 0.5f) / 4.0f - X) / R, py = ((float)yy + (sy + 0.5f) / 4.0f - Y) / R;
                    if (px * px + py * py > 1.0f) continue;
                    in++;
                    float hy = py + 0.22f, sh = py - 0.92f;
                    if (px * px + hy * hy < 0.36f * 0.36f || (px * px) / 0.5f + sh * sh < 0.5f) fig++;
                }
            }
            if (!in) continue;
            blend_px(xx, yy, mix_px(bg, fg, (uint32_t)(fig * 255 / in)), (uint8_t)(in * 255 / 16));
        }
    }
}

static const char *app_title(int view, int *x) {
    switch (view) {
    case VIEW_PHONE:   *x = 124; return "Telephone";
    case VIEW_MEDIA:   *x = 124; return (link_up() && media_app[0]) ? media_app : "Media";
    case VIEW_SYSTEM:  *x = 68;  return "Settings";
    case VIEW_VEHICLE: *x = 68;  return "Vehicle";
    case VIEW_NOTIFS:  *x = 68;  return "Notifications";
    case VIEW_APPS:    *x = 100; return "Apps";
    case VIEW_SPORT:   *x = 64;  return "Sport";
    default:           return NULL;
    }
}

static void draw_status_bar(int bat_pct, float temp_c) {
    const int cy = STATUS_CY;
    char s[32];
    fill_rounded_pill(W / 2 - HANDLE_W / 2, HANDLE_Y, HANDLE_W, HANDLE_H, HANDLE_H / 2, COL_WHITE, HANDLE_ALPHA);
    st_lowbeam(STATUS_MARGIN, cy, STATUS_LAMP_COL);

    int tx = 0;
    const char *title = app_title(current_view, &tx);
    if (title) {
        text_draw(FONT_STATUS, tx, text_top(FONT_STATUS, cy), title);
        if (current_view == VIEW_MEDIA && link_up() && media_title[0])
            draw_circle_f(tx + text_wf(FONT_STATUS, title) + 10.0f, cy, 3.0f, media_playing ? STATUS_LAMP_COL : COL_MUTED, 255);
    }

    /* Right group, laid out from the clock leftwards */
    const uint32_t ic = COL_WHITE;
    int up = link_up();
    float x = (float)(W - STATUS_MARGIN);
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    snprintf(s, sizeof(s), "%02d:%02d", tm ? tm->tm_hour : 1, tm ? tm->tm_min : 41);
    x -= text_wf(FONT_STATUS, s);
    text_draw(FONT_STATUS, (int)lroundf(x), text_top(FONT_STATUS, cy), s);

    x -= STATUS_GAP + STATUS_AVATAR_R;
    st_avatar(x, cy, STATUS_AVATAR_R);
    x -= STATUS_AVATAR_R + STATUS_GAP + 4.0f;
    st_phone(x, cy, ic, up ? STATUS_ICON_A : 100);
    if (hit_box((int)x - 14, 0, 28, 38)) current_view = VIEW_PHONE;
    x -= 4.0f + STATUS_GAP + 24.0f;
    ico_battery_h((int)lroundf(x), cy - 5, bat_pct, ic, STATUS_ICON_A);
    if (hit_box((int)x - 8, 0, 40, 38)) open_charging();
    x -= STATUS_GAP + 3.5f;
    ico_bt(x, cy, ic, STATUS_ICON_A);
    x -= 3.5f + STATUS_GAP + 2.6f;
    st_speaker(x, cy, ic, STATUS_ICON_A);
    x -= 5.0f + STATUS_GAP;
    if (up && link_shm->notif_count) {
        x -= 6.0f;
        st_bell(x, cy, ic, STATUS_ICON_A);
        draw_circle_f(x + 4.5f, cy - 5.5f, 2.2f, COL_TXT_ACTIVE, 255);
        if (hit_box((int)x - 14, 0, 28, 38)) current_view = VIEW_NOTIFS;
        x -= 6.0f + STATUS_GAP;
    }
    snprintf(s, sizeof(s), "%.0f", temp_c);
    int vw = text_value_unit(FONT_STATUS, FONT_STATUS_UNIT, 0, cy, s, "°c", 0, 0, 0);
    text_value_unit(FONT_STATUS, FONT_STATUS_UNIT, (int)lroundf(x) - vw, cy, s, "°c", text_styles[FONT_STATUS].col, 255, 1);
}

/* ---- Icons rasterised from SVG (tools/icons) ---- */
static void draw_icon(int id, float cx, float cy, uint32_t col, uint8_t alpha) {
    if (id < 0 || id >= ICON_COUNT) return;
    int px = icon_tab[id].px;
    const uint8_t *m = icon_tab[id].a;
    int x0 = (int)lroundf((cx - px * 0.5f) * SS), y0 = (int)lroundf((cy - px * 0.5f) * SS);
    for (int y = 0; y < px * SS; y++) {
        const uint8_t *row = &m[(y / SS) * px];
        for (int x = 0; x < px * SS; x++) {
            uint32_t a = row[x / SS];
            if (a) blend_px(x0 + x, y0 + y, col, (uint8_t)((a * alpha + 127) / 255));
        }
    }
}

/* Liquid glass: frosted backdrop, BMW-blue tinted body, curved sheen, lit rim (active = BMW blue). */
static void liquid_glass(int x, int y, int w, int h, int r, int active) {
    if (active) glass_body(x, y, w, h, r, COL_BMW_SKY, COL_BMW_DEEP, 205, COL_BMW_ICE, 235, 130, 1);
    else glass_body(x, y, w, h, r, 0xFF1C3566, 0xFF081430, 160, COL_BMW_ICE, 150, 34, 1);
}

/* Full-screen backdrop for Media / Telephone: deep black-blue with a soft glow; on Media the glow
 * is tinted from the album art (4x4 colour grid, bilinear), like iDrive's blurred cover background. */
static uint32_t view_bg[PW * PH];
static uint32_t view_bg_key = 0;

static void build_view_bg(int media) {
    uint32_t key = media ? (0x80000000u | (link_up() ? link_shm->art_seq * 2u + 1u : 2u)) : 1u;
    if (key == view_bg_key) return;
    view_bg_key = key;
    float grid[4][4][3];
    int have = 0;
    if (media && link_up() && link_shm->art_w >= 16 && link_shm->art_h >= 16) {
        int aw = (int)link_shm->art_w, ah = (int)link_shm->art_h;
        for (int gy = 0; gy < 4; gy++) {
            for (int gx = 0; gx < 4; gx++) {
                float sr = 0, sg = 0, sb = 0;
                int n = 0;
                for (int y = gy * ah / 4; y < (gy + 1) * ah / 4; y += 2) {
                    for (int x = gx * aw / 4; x < (gx + 1) * aw / 4; x += 2) {
                        uint32_t c = link_shm->art[y * aw + x];
                        sr += (c >> 16) & 255; sg += (c >> 8) & 255; sb += c & 255; n++;
                    }
                }
                float r = sr / n, g = sg / n, b = sb / n, l = 0.3f * r + 0.59f * g + 0.11f * b;
                grid[gy][gx][0] = l + (r - l) * 1.35f;
                grid[gy][gx][1] = l + (g - l) * 1.35f;
                grid[gy][gx][2] = l + (b - l) * 1.35f;
            }
        }
        have = 1;
    }
    for (int y = 0; y < PH; y++) {
        float fy = (float)y / (float)(PH - 1);
        uint32_t base = lerp_col(0xFF04060B, 0xFF0A0F1D, fy);
        for (int x = 0; x < PW; x++) {
            float fx = (float)x / (float)(PW - 1);
            uint32_t c = base;
            if (have) {
                float gx = fx * 3.0f, gy = fy * 3.0f;
                int ix = (int)gx, iy = (int)gy;
                if (ix > 2) ix = 2;
                if (iy > 2) iy = 2;
                float tx = gx - ix, ty = gy - iy, rgb[3];
                for (int k = 0; k < 3; k++) {
                    float a = grid[iy][ix][k] + (grid[iy][ix + 1][k] - grid[iy][ix][k]) * tx;
                    float b = grid[iy + 1][ix][k] + (grid[iy + 1][ix + 1][k] - grid[iy + 1][ix][k]) * tx;
                    rgb[k] = (a + (b - a) * ty) * 0.42f;
                    if (rgb[k] < 0) rgb[k] = 0;
                    if (rgb[k] > 255) rgb[k] = 255;
                }
                uint32_t tint = 0xFF000000u | ((uint32_t)rgb[0] << 16) | ((uint32_t)rgb[1] << 8) | (uint32_t)rgb[2];
                c = mix_px(base, tint, (uint32_t)(255.0f * (0.30f + 0.55f * fx)));
            } else {
                float dx = (fx - 0.62f) * 1.7f, dy = fy - 0.42f, d = sqrtf(dx * dx + dy * dy);
                float g = 1.0f - d / 0.8f;
                if (g > 0) c = mix_px(c, 0xFF1B3570, (uint32_t)(g * g * 150.0f));
            }
            view_bg[y * PW + x] = dither_px(x, y, c);
        }
    }
}

/* ---- Bottom bar (iDrive X climate + dock). No band or pill: thin white glyphs sit straight on the
 * screen content over a soft bottom scrim. Geometry measured off the iDrive X reference, scaled to
 * 1024 px wide; tune here. ---- */
#define BAR_TOP              512   /* top of the dock layer; content above is untouched */
#define BAR_CY               560   /* shared centre line of icons and temperatures */
#define BAR_HIT_Y            (BAR_TOP + 4)
#define BAR_HIT_H            (H - BAR_HIT_Y)
#define ICON_SIZE            18.0f /* dock glyph box */
#define ICON_STROKE          1.6f
#define ICON_ALPHA           230   /* ≈ 90 % white */
#define DOCK_COUNT           7
#define DOCK_SPACING         57
#define DOCK_CX              (W / 2) /* Home (index 3) sits on the screen centre */
#define DOCK_HIT_W           54
#define TEMP_ALPHA           240
#define SIGN_LEN             10.0f /* "–" / "+" glyph length */
#define CLIM_L_X             147   /* driver group: x of its "–" */
#define CLIM_R_X             (W - 147 - CLIM_PLUS_DX) /* passenger group mirrors it */
#define CLIM_TEMP_DX         59    /* "21.0°" centre, from the "–" */
#define CLIM_SEAT_DX         110   /* seat glyph centre */
#define CLIM_PLUS_DX         143   /* "+" centre */
#define CLIM_HIT_W           48
#define SEAT_ICON_X          98    /* small seat / vehicle-settings glyph, far left */
#define UNDERLINE_DY         15    /* underline centre below BAR_CY */
#define UNDERLINE_THICKNESS  2.0f
#define UNDERLINE_GAP        2.0f
#define UNDERLINE_SPLIT_DX   72    /* blue/red split, from the "–" */

static void climate_hits(int x0, float *target) {
    if (hit_box(x0 - CLIM_HIT_W / 2, BAR_HIT_Y, CLIM_HIT_W, BAR_HIT_H)) { *target -= 0.5f; if (*target < 16.0f) *target = 16.0f; }
    if (hit_box(x0 + CLIM_PLUS_DX - CLIM_HIT_W / 2, BAR_HIT_Y, CLIM_HIT_W, BAR_HIT_H)) { *target += 0.5f; if (*target > 28.0f) *target = 28.0f; }
}

/* Thin seat in side profile, facing right: headrest, reclined back, cushion */
static void bar_seat(float cx, float cy, uint32_t col, uint8_t a) {
    static const float back[][2] = {{-2.6f, -3.0f}, {-4.4f, 5.2f}, {4.6f, 5.2f}};
    ico_polyline(cx, cy, back, 3, ICON_STROKE, col, a);
    draw_line_f(cx - 2.6f, cy - 7.4f, cx - 1.6f, cy - 5.6f, ICON_STROKE + 0.6f, col, a);
}

static void bar_wave(float x, float y0, float h, uint32_t col, uint8_t a) {
    float px = x, py = y0;
    for (int i = 1; i <= 8; i++) {
        float t = (float)i / 8.0f, nx = x + 1.2f * sinf(t * 6.2832f), ny = y0 + h * t;
        draw_line_f(px, py, nx, ny, 1.3f, col, a);
        px = nx; py = ny;
    }
}

static void bar_seat_heat(float cx, float cy, uint32_t col, uint8_t a) {
    bar_seat(cx - 3.0f, cy, col, a);
    bar_wave(cx + 4.5f, cy - 7.0f, 7.0f, col, a);
    bar_wave(cx + 8.0f, cy - 7.0f, 7.0f, col, a);
}

static void draw_climate_group(int x0, float temp, int right_side) {
    const float cy = (float)BAR_CY, sl = SIGN_LEN * 0.5f;
    draw_line_f(x0 - sl, cy, x0 + sl, cy, ICON_STROKE * 0.85f, COL_WHITE, ICON_ALPHA);
    char t[16];
    snprintf(t, sizeof(t), "%.1f", temp);
    /* "21.0" + small raised "°", centred as one unit on the set-point slot */
    int tw = text_value_unit(FONT_TEMP, FONT_TEMP_UNIT, 0, BAR_CY, t, "°", 0, 0, 0);
    text_value_unit(FONT_TEMP, FONT_TEMP_UNIT, x0 + CLIM_TEMP_DX - tw / 2, BAR_CY, t, "°", text_styles[FONT_TEMP].col, TEMP_ALPHA, 1);
    if (right_side) bar_seat((float)(x0 + CLIM_SEAT_DX), cy, COL_WHITE, ICON_ALPHA);
    else bar_seat_heat((float)(x0 + CLIM_SEAT_DX), cy, COL_WHITE, ICON_ALPHA);
    float px = (float)(x0 + CLIM_PLUS_DX);
    draw_line_f(px - sl, cy, px + sl, cy, ICON_STROKE * 0.85f, COL_WHITE, ICON_ALPHA);
    draw_line_f(px, cy - sl, px, cy + sl, ICON_STROKE * 0.85f, COL_WHITE, ICON_ALPHA);
    /* Blue (cool) under "–" and the set-point, red (warm) under the seat and "+", as on iDrive */
    float uy = cy + UNDERLINE_DY, ut = UNDERLINE_THICKNESS, ux0 = x0 - sl, ux1 = px + sl;
    float us = (float)(x0 + UNDERLINE_SPLIT_DX), g = UNDERLINE_GAP * 0.5f;
    draw_line_f(ux0 + ut * 0.5f, uy, us - g - ut * 0.5f, uy, ut, COL_CLIM_BLUE, 255);
    draw_line_f(us + g + ut * 0.5f, uy, ux1 - ut * 0.5f, uy, ut, COL_CLIM_RED, 255);
}

/* Dock glyphs: one ICON_SIZE box, ICON_STROKE weight, drawn as vectors so they stay crisp at 2x.
 * Coordinates are on an 18-unit grid scaled by k. */
#define BAR_K (ICON_SIZE / 18.0f)
static void bar_music(float cx, float cy, uint32_t col, uint8_t a) {
    const float k = BAR_K, l = cx - 3.4f * k, r = cx + 5.8f * k;
    draw_line_f(l, cy + 5.0f * k, l, cy - 5.6f * k, ICON_STROKE, col, a);
    draw_line_f(r, cy + 3.2f * k, r, cy - 7.6f * k, ICON_STROKE, col, a);
    draw_line_f(l, cy - 5.8f * k, r, cy - 7.8f * k, 2.8f * k, col, a);
    draw_circle_f(l - 2.5f * k, cy + 5.4f * k, 2.9f * k, col, a);
    draw_circle_f(r - 2.5f * k, cy + 3.6f * k, 2.9f * k, col, a);
}

static void bar_nav(float cx, float cy, uint32_t col, uint8_t a) {
    /* cursor arrow, tip up-left */
    const float k = BAR_K, tx = cx - 6.6f * k, ty = cy - 7.6f * k;
    fill_tri_aa(tx, ty, cx + 7.6f * k, cy - 1.2f * k, cx + 0.8f * k, cy + 0.8f * k, col, a);
    fill_tri_aa(tx, ty, cx + 0.8f * k, cy + 0.8f * k, cx - 1.4f * k, cy + 8.2f * k, col, a);
}

static void bar_phone(float cx, float cy, uint32_t col, uint8_t a) {
    /* handset: one arc, earpiece top-left, mouthpiece bottom-right */
    const float k = BAR_K, ox = cx + 5.4f * k, oy = cy - 5.4f * k, r = 10.6f * k;
    draw_ring_arc(ox, oy, r, ICON_STROKE + 0.3f, 92.0f, 86.0f, col, a);
    draw_line_f(ox - r + 0.2f * k, oy - 0.6f * k, ox - r + 3.4f * k, oy - 0.6f * k, 3.6f * k, col, a);
    draw_line_f(ox + 0.6f * k, oy + r - 0.2f * k, ox + 0.6f * k, oy + r - 3.4f * k, 3.6f * k, col, a);
}

static void bar_home(float cx, float cy, uint32_t col, uint8_t a) {
    const float k = BAR_K;
    fill_tri_aa(cx - 9.4f * k, cy - 0.4f * k, cx, cy - 8.8f * k, cx + 9.4f * k, cy - 0.4f * k, col, a);
    draw_line_f(cx - 4.8f * k, cy + 0.6f * k, cx + 4.8f * k, cy + 0.6f * k, 4.0f * k, col, a);
    draw_line_f(cx - 4.8f * k, cy + 0.6f * k, cx - 4.8f * k, cy + 6.6f * k, 4.0f * k, col, a);
    draw_line_f(cx + 4.8f * k, cy + 0.6f * k, cx + 4.8f * k, cy + 6.6f * k, 4.0f * k, col, a);
}

static void bar_fan(float cx, float cy, uint32_t col, uint8_t a) {
    const float k = BAR_K;
    for (int b = 0; b < 4; b++) {
        float t0 = (b * 90.0f - 40.0f) * 0.0174533f, t1 = t0 + 0.95f, tm = (t0 + t1) * 0.5f;
        fill_tri_aa(cx, cy, cx + 6.4f * k * cosf(t0), cy + 6.4f * k * sinf(t0), cx + 6.4f * k * cosf(t1), cy + 6.4f * k * sinf(t1), col, a);
        draw_circle_f(cx + 5.6f * k * cosf(tm), cy + 5.6f * k * sinf(tm), 3.1f * k, col, a);
    }
    draw_circle_f(cx, cy, 2.4f * k, col, a);
}

static void bar_car(float cx, float cy, uint32_t col, uint8_t a) {
    const float k = BAR_K;
    const float roof[][2] = {{-7.0f * k, -0.8f * k}, {-5.2f * k, -6.0f * k}, {5.2f * k, -6.0f * k}, {7.0f * k, -0.8f * k}};
    ico_polyline(cx, cy, roof, 4, ICON_STROKE, col, a);
    stroke_rounded(cx - 9.0f * k, cy - 1.0f * k, 18.0f * k, 7.0f * k, 2.2f * k, ICON_STROKE, col, a);
    draw_circle_f(cx - 5.2f * k, cy + 2.5f * k, 1.4f * k, col, a);
    draw_circle_f(cx + 5.2f * k, cy + 2.5f * k, 1.4f * k, col, a);
    draw_line_f(cx - 6.8f * k, cy + 6.4f * k, cx - 6.8f * k, cy + 7.8f * k, 2.6f * k, col, a);
    draw_line_f(cx + 6.8f * k, cy + 6.4f * k, cx + 6.8f * k, cy + 7.8f * k, 2.6f * k, col, a);
}

static void bar_more(float cx, float cy, uint32_t col, uint8_t a) {
    const float k = BAR_K;
    for (int b = -1; b <= 1; b++) draw_line_f(cx + (b * 8.6f - 1.6f) * k, cy, cx + (b * 8.6f + 1.6f) * k, cy, 3.8f * k, col, a);
}

static void request_projection(int aa_live) {
    if (openauto_available) {
        FILE *f = fopen("/tmp/launch_openauto", "w");
        if (f) { fputs("1\n", f); fclose(f); }
        launch_openauto = 1;
        running = 0;
    } else if (aa_live) {
        aa_fullscreen = 1;
    }
}

/* Dock: rendered into a cache only when its state changes (it used to cost 16 ms a frame); the
 * active-screen indicator is drawn on top and glides between icons. */
#define DOCK_H (H - BAR_TOP)
static uint32_t dock_cache[PW * DOCK_H * SS];
static uint32_t dock_key = 0;
static float dock_ind_x = -1.0f;
static uint64_t dock_ind_ms = 0;

static int dock_target(int i) {
    switch (i) {
        case 0: return VIEW_MEDIA;
        case 1: return VIEW_HOME;
        case 2: return VIEW_PHONE;
        case 3: return current_view == VIEW_HOME ? VIEW_APPS : VIEW_HOME;
        case 4: return VIEW_SYSTEM;
        case 5: return VIEW_VEHICLE;
        default: return VIEW_SPORT;
    }
}
static int dock_active(int i) { return current_view == dock_target(i) && i != 1 && i != 3; }
#define DOCK_ICON_X(i) (DOCK_CX + ((i) - DOCK_COUNT / 2) * DOCK_SPACING)

/* Dock layer, drawn onto whatever canvas is current (see dock_bake): the climate groups and dock
 * glyphs straight on the content; the screen-edge vignette darkens the background behind them. */
static void dock_render(void) {
    const float cy = (float)BAR_CY;
    bar_seat((float)SEAT_ICON_X, cy, COL_WHITE, ICON_ALPHA);
    draw_climate_group(CLIM_L_X, climate_left, 0);
    for (int i = 0; i < DOCK_COUNT; i++) {
        float cx = (float)DOCK_ICON_X(i);
        uint32_t col = dock_active(i) ? COL_BMW_ICE : COL_WHITE;
        uint8_t a = dock_active(i) ? 255 : ICON_ALPHA;
        switch (i) {
            case 0: bar_music(cx, cy, col, a); break;
            case 1: bar_nav(cx, cy, col, a); break;
            case 2: bar_phone(cx, cy, col, a); break;
            case 3: bar_home(cx, cy, col, a); break;
            case 4: bar_fan(cx, cy, col, a); break;
            case 5: bar_car(cx, cy, col, a); break;
            default: bar_more(cx, cy, col, a); break;
        }
    }
    draw_climate_group(CLIM_R_X, climate_right, 1);
}

/* Bake the dock layer as premultiplied ARGB (drawn on black and on white; alpha from the difference). */
static uint32_t dock_tb[PW * PH], dock_tw[PW * PH], dock_bd[PW * PH];
static void dock_bake(void) {
    uint32_t *save = cv;
    int sw = cv_w, sh = cv_h, c0 = clip_y0, c1 = clip_y1;
    for (int pass = 0; pass < 2; pass++) {
        uint32_t *buf = pass ? dock_tw : dock_tb, fill = pass ? 0xFFFFFFFFu : 0xFF000000u;
        for (int k = BAR_TOP * SS * PW; k < PW * PH; k++) buf[k] = fill;
        set_canvas(buf, PW, PH);
        clip_y0 = BAR_TOP * SS; clip_y1 = PH;
        dock_render();
    }
    set_canvas(save, sw, sh);
    clip_y0 = c0; clip_y1 = c1;
    for (int k = 0; k < PW * DOCK_H * SS; k++) {
        uint32_t b = dock_tb[BAR_TOP * SS * PW + k], w = dock_tw[BAR_TOP * SS * PW + k];
        int d = (int)(((w >> 16) & 255) - ((b >> 16) & 255)) + (int)(((w >> 8) & 255) - ((b >> 8) & 255)) + (int)((w & 255) - (b & 255));
        int a = 255 - d / 3;
        if (a < 0) a = 0; else if (a > 255) a = 255;
        dock_cache[k] = ((uint32_t)a << 24) | (b & 0xFFFFFFu);
    }
}

static inline uint32_t premul_over(uint32_t src, uint32_t dst);

/* Draws the dock over the content behind it and its sliding indicator. fresh: backbuf below the dock
 * line holds this frame's background (keep a copy); otherwise reuse the last copy (transitions). */
static void dock_paint_ex(int fresh) {
    uint32_t key = 2166136261u;
    int k[4] = {current_view, (int)(climate_left * 10.0f), (int)(climate_right * 10.0f), current_view == VIEW_HOME};
    for (int i = 0; i < 4; i++) key = (key ^ (uint32_t)k[i]) * 16777619u;
    if (key != dock_key) { dock_bake(); dock_key = key; }
    if (fresh) memcpy(&dock_bd[BAR_TOP * SS * PW], &backbuf[BAR_TOP * SS * PW], (size_t)PW * DOCK_H * SS * 4);
    for (int k2 = 0; k2 < PW * DOCK_H * SS; k2++) {
        int o = BAR_TOP * SS * PW + k2;
        backbuf[o] = premul_over(dock_cache[k2], dock_bd[o]) | 0xFF000000u;
    }
    float target = -1.0f;
    for (int i = 0; i < DOCK_COUNT; i++) if (dock_active(i)) target = (float)DOCK_ICON_X(i);
    float dt = dock_ind_ms ? (float)(frame_ms - dock_ind_ms) / 1000.0f : 0.016f;
    if (dt > 0.1f) dt = 0.1f;
    dock_ind_ms = frame_ms;
    if (target < 0.0f) { dock_ind_x = -1.0f; return; }
    if (dock_ind_x < 0.0f) dock_ind_x = target;
    dock_ind_x += (target - dock_ind_x) * (1.0f - expf(-dt * 16.0f));
    if (fabsf(target - dock_ind_x) < 0.3f) dock_ind_x = target;
    int ix = (int)lroundf(dock_ind_x);
    /* M tricolour indicator: a short hairline under the active glyph, on the underline's line */
    int iy = BAR_CY + UNDERLINE_DY - 1;
    for (int g = 2; g >= 1; g--) fill_rounded_pill(ix - 10 - g * 2, iy - g, 20 + g * 4, 2 + g * 2, 1 + g, COL_BMW_SKY, (uint8_t)(18 * (3 - g)));
    fill_rounded_pill(ix - 9, iy, 6, 2, 1, COL_BMW_ICE, 255);
    fill_rounded_pill(ix - 3, iy, 6, 2, 1, COL_BMW_SKY, 255);
    fill_rounded_pill(ix + 3, iy, 6, 2, 1, COL_BMW_M_RED, 255);
}
static void dock_paint(void) { dock_paint_ex(0); }
static int dock_indicator_moving(void) {
    for (int i = 0; i < DOCK_COUNT; i++) if (dock_active(i)) return fabsf((float)DOCK_ICON_X(i) - dock_ind_x) > 0.3f;
    return 0;
}

static void dock_hits(void) {
    climate_hits(CLIM_L_X, &climate_left);
    climate_hits(CLIM_R_X, &climate_right);
    for (int i = 0; i < DOCK_COUNT; i++) {
        if (hit_box(DOCK_ICON_X(i) - DOCK_HIT_W / 2, BAR_HIT_Y, DOCK_HIT_W, BAR_HIT_H)) {
            current_view = dock_target(i);
            if (i == 1) map_full = 0;
        }
    }
}

static void draw_dock(void) {
    dock_paint_ex(1);
    dock_hits();
}

/* Suggestion app tile (rounded gradient square + white glyph) */
/* Soft curved-glass highlight over the top 45% of a rounded tile */
static void gloss_top(int x, int y, int w, int h, int r) {
    for (int k = 0; k < 6; k++) {
        int hh = (h * 45 / 100) - k * 3;
        if (hh <= 2) break;
        fill_rounded_pill(x + 1, y + 1, w - 2, hh, r - 1, COL_WHITE, 7);
    }
}

static void draw_tile(int cx, int ty, int kind) {
    const uint32_t tops[3] = {0xFF83B6F8, 0xFFA096F4, 0xFF9AA9F5};
    const uint32_t bots[3] = {0xFF4A84E0, 0xFF6656D6, 0xFF5D73DA};
    int x = cx - 24, s = 48;
    fill_rounded_grad(x, ty, s, s, 11, tops[kind], bots[kind], 255);
    stroke_rounded((float)x + 0.5f, (float)ty + 0.5f, s - 1.0f, s - 1.0f, 10.5f, 1.0f, COL_WHITE, 40);
    float tcx = (float)cx, tcy = (float)ty + s * 0.5f;
    gloss_top(x, ty, s, s, 11);
    if (kind == 0) {
        /* sun with warm gradient, two-tone cloud in front */
        draw_circle_f(tcx + 5, tcy - 6, 7.0f, 0xFFFFB43C, 255);
        draw_circle_f(tcx + 4.2f, tcy - 6.8f, 5.6f, 0xFFFFD36B, 255);
        draw_circle_f(tcx + 3.4f, tcy - 7.6f, 3.0f, 0xFFFFEDB0, 220);
        draw_circle_f(tcx - 5, tcy + 3, 6.0f, 0xFFD9E4F7, 255);
        draw_circle_f(tcx + 2, tcy, 7.0f, 0xFFD9E4F7, 255);
        draw_circle_f(tcx + 8, tcy + 4, 5.0f, 0xFFD9E4F7, 255);
        draw_circle_f(tcx - 5, tcy + 2, 6.0f, 0xFFFAFCFF, 255);
        draw_circle_f(tcx + 2, tcy - 1, 7.0f, 0xFFFAFCFF, 255);
        draw_circle_f(tcx + 8, tcy + 3, 5.0f, 0xFFFAFCFF, 255);
        fill_rounded_pill((int)tcx - 11, (int)tcy + 2, 24, 7, 3, 0xFFFAFCFF, 255);
    } else if (kind == 1) {
        stroke_rounded(tcx - 13, tcy - 7.5f, 26, 15, 4.0f, 1.8f, COL_WHITE, 245);
        for (int i = -1; i <= 1; i++) draw_circle_f(tcx + i * 6.0f, tcy, 1.9f, COL_WHITE, 245);
    } else {
        for (int gy = 0; gy < 2; gy++)
            for (int gx = 0; gx < 2; gx++)
                fill_rounded_pill((int)tcx - 10 + gx * 11, (int)tcy - 10 + gy * 11, 9, 9, 2, COL_WHITE, 245);
        draw_circle_f((float)x + s - 3.0f, (float)ty + 3.0f, 4.6f, COL_CARD_TOP, 255);
        draw_circle_f((float)x + s - 3.0f, (float)ty + 3.0f, 3.2f, COL_WHITE, 255);
    }
}

static void draw_tile_label(int cx, int y, const char *s, int fade) {
    int w = text_w(FONT_BUTTON, s);
    if (fade) {
        int x0 = cx - 44;
        text_clip_x1 = cx + 44;
        text_fade_w = 18;
        text_draw_c(FONT_BUTTON, w > 88 ? x0 : cx - w / 2, y, s, CARD_ICON_COLOR);
        text_clip_x1 = 1 << 30;
        text_fade_w = 0;
    } else {
        text_draw_c(FONT_BUTTON, cx - w / 2, y, s, CARD_ICON_COLOR);
    }
}

/* Thin outline music note (stroke CARD_ICON_STROKE) at scale k (1 = ~12px tall) */
static void ico_note_thin(float cx, float cy, float k, uint32_t col, uint8_t a) {
    float t = CARD_ICON_STROKE;
    draw_ring_arc(cx - 3.0f * k, cy + 4.0f * k, 2.2f * k, t, 0, 360, col, a);
    draw_ring_arc(cx + 4.0f * k, cy + 2.6f * k, 2.2f * k, t, 0, 360, col, a);
    draw_line_f(cx - 0.8f * k, cy + 4.0f * k, cx - 0.8f * k, cy - 4.6f * k, t, col, a);
    draw_line_f(cx + 6.2f * k, cy + 2.6f * k, cx + 6.2f * k, cy - 6.0f * k, t, col, a);
    draw_line_f(cx - 0.8f * k, cy - 4.6f * k, cx + 6.2f * k, cy - 6.0f * k, t, col, a);
}

/* Now-playing artwork placeholder: flat dark square, sharp corners, thin grey note */
static void draw_media_art(int x, int y, int s) {
    fill_rounded_pill(x, y, s, s, 1, CARD_ART_COLOR, 255);
    ico_note_thin(x + s * 0.5f, y + s * 0.5f, s / 56.0f, CARD_LABEL_COLOR, 255);
}

/* Thin outline triangle */
static void tri_outline(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t col, uint8_t a) {
    draw_line_f(x0, y0, x1, y1, CARD_ICON_STROKE, col, a);
    draw_line_f(x1, y1, x2, y2, CARD_ICON_STROKE, col, a);
    draw_line_f(x2, y2, x0, y0, CARD_ICON_STROKE, col, a);
}

/* Previous / next track glyph, thin outline (dir -1 = previous) */
static void ico_track(float cx, float cy, int dir, uint32_t col, uint8_t a) {
    float d = (float)dir;
    tri_outline(cx - 4.5f * d, cy - 5.5f, cx - 4.5f * d, cy + 5.5f, cx + 3.5f * d, cy, col, a);
    draw_line_f(cx + 5.0f * d, cy - 5.5f, cx + 5.0f * d, cy + 5.5f, CARD_ICON_STROKE, col, a);
}

static void ico_play_thin(float cx, float cy, uint32_t col, uint8_t a) {
    tri_outline(cx - 3.5f, cy - 6.0f, cx - 3.5f, cy + 6.0f, cx + 5.5f, cy, col, a);
}

static void ico_pause_thin(float cx, float cy, uint32_t col, uint8_t a) {
    draw_line_f(cx - 3.0f, cy - 5.5f, cx - 3.0f, cy + 5.5f, CARD_ICON_STROKE, col, a);
    draw_line_f(cx + 3.0f, cy - 5.5f, cx + 3.0f, cy + 5.5f, CARD_ICON_STROKE, col, a);
}

static void ico_target_thin(float cx, float cy, uint32_t col, uint8_t a) {
    draw_ring_arc(cx, cy, 6.5f, CARD_ICON_STROKE, 0, 360, col, a);
    draw_ring_arc(cx, cy, 2.0f, CARD_ICON_STROKE, 0, 360, col, a);
}

static int nav_banner_live(void);
static void ov_present(int rx0, int ry0, int rx1, int ry1);
static int force_full = 0;

/* Live-map control: gestures on the tablet move the phone's Google camera. Sent as short text
 * datagrams to the phone (the mirror sender) on UDP :5303: "drag dx dy" in stream pixels,
 * "zoom n", "recentre", "layout home|full". */
static int map_ctl_fd = -1;
static uint64_t map_moved_ms = 0, map_layout_ms = 0, map_last_tap_ms = 0;
static int map_last_layout = -1, map_last_tap_x = 0, map_last_tap_y = 0;
static float map_drag_ax = 0.0f, map_drag_ay = 0.0f;

static void map_ctl(const char *fmt, ...) {
    if (!mir_shm || !mir_shm->peer_ip) return;
    if (map_ctl_fd < 0) map_ctl_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (map_ctl_fd < 0) return;
    char buf[96];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(MIRROR_CTRL_PORT) };
    a.sin_addr.s_addr = mir_shm->peer_ip;
    sendto(map_ctl_fd, buf, (size_t)n, MSG_DONTWAIT, (struct sockaddr *)&a, sizeof(a));
}

static int mirror_landscape(void) {
    uint32_t b = mir_shm->cur & 1;
    return mir_shm->w[b] > mir_shm->h[b];
}

/* Screen pixels per stream pixel for the current layout (matches render_mirror_clip). */
static float mirror_scale(void) {
    uint32_t b = mir_shm->cur & 1;
    float sw = (float)mir_shm->w[b], sh = (float)mir_shm->h[b];
    if (sw < 16.0f || sh < 16.0f) return 1.0f;
    return fmaxf((float)W / sw, (float)(map_full ? H : 512) / sh);
}

static void map_send_layout(void) {
    if (map_last_layout != map_full || frame_ms - map_layout_ms > 2000) {
        map_ctl("layout %s", map_full ? "full" : "home");
        map_last_layout = map_full;
        map_layout_ms = frame_ms;
    }
}

/* Drag pans, double-tap zooms in. in_area: the press started on open map (not a control). */
static void map_gestures(int in_area) {
    if (!in_area) return;
    if (touch_down && prev_touch_down && press_moved) {
        float sc = mirror_scale();
        map_drag_ax += (float)(touch_x - prev_touch_x) / sc;
        map_drag_ay += (float)(touch_y - prev_touch_y) / sc;
        int dx = (int)map_drag_ax, dy = (int)map_drag_ay;
        if (dx || dy) {
            map_ctl("drag %d %d", dx, dy);
            map_drag_ax -= (float)dx;
            map_drag_ay -= (float)dy;
            map_moved_ms = frame_ms;
        }
    }
    if (touch_released) {
        if (frame_ms - map_last_tap_ms < 350 && abs(press_x0 - map_last_tap_x) < 48 && abs(press_y0 - map_last_tap_y) < 48) {
            map_ctl("zoom 1");
            map_moved_ms = frame_ms;
            map_last_tap_ms = 0;
        } else {
            map_last_tap_ms = frame_ms;
            map_last_tap_x = press_x0;
            map_last_tap_y = press_y0;
        }
    }
    if (!touch_down) map_drag_ax = map_drag_ay = 0.0f;
}

static int map_recentre_shown(void) { return map_moved_ms && frame_ms - map_moved_ms < 20000; }

static void ico_zoom(float cx, float cy, int plus, uint32_t col) {
    draw_line_f(cx - 8, cy, cx + 8, cy, 2.4f, col, 245);
    if (plus) draw_line_f(cx, cy - 8, cx, cy + 8, 2.4f, col, 245);
}

static void ico_fullscreen(float cx, float cy, int collapse, uint32_t col) {
    /* Expand: corner brackets at the rim. Collapse: brackets with their corners near the middle. */
    const float l = 6.0f;
    for (int i = 0; i < 4; i++) {
        float sx = (i & 1) ? 1.0f : -1.0f, sy = (i & 2) ? 1.0f : -1.0f;
        float px = cx + sx * (collapse ? 3.0f : 10.0f), py = cy + sy * (collapse ? 3.0f : 10.0f);
        float dx = collapse ? sx * l : -sx * l, dy = collapse ? sy * l : -sy * l;
        draw_line_f(px, py, px + dx, py, 2.2f, col, 240);
        draw_line_f(px, py, px, py + dy, 2.2f, col, 240);
    }
}

/* Zoom pair + recentre, shared by Home and fullscreen. Returns 1 if the press hit one. */
static int map_zoom_controls(int x, int y) {
    glass_button(x, y, 48, 44, 10);
    ico_zoom(x + 24, y + 22, 1, COL_WHITE);
    glass_button(x, y + 52, 48, 44, 10);
    ico_zoom(x + 24, y + 74, 0, COL_WHITE);
    int hit = 0;
    if (hit_box(x, y, 48, 44)) { map_ctl("zoom 1"); map_moved_ms = frame_ms; hit = 1; }
    if (hit_box(x, y + 52, 48, 44)) { map_ctl("zoom -1"); map_moved_ms = frame_ms; hit = 1; }
    return hit;
}

static void map_recentre_button(int x, int y) {
    if (!map_recentre_shown()) return;
    glass_button(x, y, 168, 40, 10);
    ico_nav_arrow(x + 24, y + 20, 7.0f, 0.785f, COL_WHITE, 245);
    text_draw(FONT_BUTTON, x + 40, text_top(FONT_BUTTON, y + 20), "Recentre");
    if (hit_box(x, y, 168, 40)) { map_ctl("recentre"); map_moved_ms = 0; }
}

/* ---- Map search: on-screen keyboard; the query goes to the phone as "search <text>" and the
 * phone resolves it and flies its map there. Only offered on the phone's landscape map. ---- */
#define MS_MAX 60
#define MS_RECENT 4
static int map_search_open = 0;
static char ms_query[MS_MAX + 1];
static int ms_len = 0;
static char ms_recent[MS_RECENT][MS_MAX + 1];
static int ms_recent_n = 0;

static void ico_search(float cx, float cy, float s, uint32_t col, uint8_t a) {
    draw_ring_arc(cx - s * 0.18f, cy - s * 0.18f, s * 0.52f, 2.2f, 0, 360, col, a);
    draw_line_f(cx + s * 0.20f, cy + s * 0.20f, cx + s * 0.72f, cy + s * 0.72f, 2.6f, col, a);
}

static void map_search_open_ui(void) {
    map_search_open = 1;
    ms_len = 0;
    ms_query[0] = '\0';
}

static void map_search_submit(const char *q) {
    while (*q == ' ') q++;
    if (!*q) return;
    char t[MS_MAX + 1];
    snprintf(t, sizeof(t), "%s", q);
    for (int n = (int)strlen(t); n > 0 && t[n - 1] == ' '; n--) t[n - 1] = '\0';
    map_ctl("search %s", t);
    int dup = -1;
    for (int i = 0; i < ms_recent_n; i++)
        if (!strcasecmp(ms_recent[i], t)) dup = i;
    int last = dup >= 0 ? dup : (ms_recent_n < MS_RECENT ? ms_recent_n++ : MS_RECENT - 1);
    for (int i = last; i > 0; i--) memcpy(ms_recent[i], ms_recent[i - 1], sizeof(ms_recent[i]));
    snprintf(ms_recent[0], sizeof(ms_recent[0]), "%s", t);
    map_moved_ms = frame_ms; /* the phone holds the camera on the result; offer Recentre */
    map_search_open = 0;
}

static void ms_type(char c) {
    if (ms_len >= MS_MAX || (c == ' ' && (ms_len == 0 || ms_query[ms_len - 1] == ' '))) return;
    ms_query[ms_len++] = c;
    ms_query[ms_len] = '\0';
}

/* One key: lit while held, fires on press like the rest of the UI. Returns 1 on press. */
static int ms_key(int x, int y, int w, int h, const char *label, int accent) {
    int held = drag_box(x, y, w, h) && press_x0 >= x && press_x0 <= x + w && press_y0 >= y && press_y0 <= y + h;
    uint32_t top = accent ? COL_BMW_GLOW : 0xFF2A3560, bot = accent ? COL_BMW_BLUE : 0xFF1A2244;
    if (held) { top = accent ? 0xFF60A5FA : 0xFF3B4A80; bot = accent ? COL_BMW_GLOW : 0xFF2A3560; }
    fill_rounded_grad(x, y, w, h, 10, top, bot, 240);
    stroke_rounded(x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, 9.5f, 1.0f, COL_WHITE, 26);
    fill_rect_alpha(x + 10, y + 1, w - 20, 1, COL_WHITE, 40);
    if (label) text_center(FONT_HEADLINE, x + w / 2, text_top(FONT_HEADLINE, y + h / 2), label);
    return hit_box(x, y, w, h);
}

static void render_map_search(void) {
    if (!mirror_live()) { map_search_open = 0; force_full = 1; }
    fill_rect_alpha(0, 0, W, H, 0xFF070B18, 214);

    /* Field */
    const int fx = 24, fy = 20, fw = 840, fh = 56;
    fill_rounded_grad(fx, fy, fw, fh, 14, 0xFF1E2850, 0xFF141B38, 250);
    stroke_rounded(fx + 0.5f, fy + 0.5f, fw - 1.0f, fh - 1.0f, 13.5f, 1.4f, COL_BMW_GLOW, 200);
    ico_search(fx + 30, fy + fh / 2, 12.0f, COL_TEXT_2, 235);
    const int tx = fx + 56, ty = text_top(FONT_HEADLINE, fy + fh / 2);
    if (ms_len) {
        /* Keep the caret end in view for long queries */
        const char *shown = ms_query;
        while (*shown && text_w(FONT_HEADLINE, shown) > fw - 120) shown++;
        text_draw(FONT_HEADLINE, tx, ty, shown);
        int cw = text_w(FONT_HEADLINE, shown);
        fill_rect_alpha(tx + cw + 2, fy + 14, 2, fh - 28, COL_BMW_GLOW, 255);
        if (ms_key(fx + fw - 52, fy + 8, 40, 40, "x", 0)) { ms_len = 0; ms_query[0] = '\0'; }
    } else {
        fill_rect_alpha(tx, fy + 14, 2, fh - 28, COL_BMW_GLOW, 255);
        text_draw_c(FONT_HEADLINE, tx + 8, ty, "Search places", COL_TXT_SECONDARY);
    }
    if (ms_key(fx + fw + 12, fy, 1000 - fx - fw - 12, fh, NULL, 0)) map_search_open = 0;
    text_center(FONT_TITLE, (fx + fw + 12 + 1000) / 2, text_top(FONT_TITLE, fy + fh / 2), "Cancel");

    /* Recent searches */
    if (ms_recent_n) {
        text_draw(FONT_SECONDARY, fx + 4, 96, "RECENT");
        int cx = fx;
        for (int i = 0; i < ms_recent_n; i++) {
            int w = text_w(FONT_TITLE, ms_recent[i]) + 56;
            if (w > 300) w = 300;
            if (cx + w > 1000) break;
            fill_rounded_grad(cx, 120, w, 44, 22, 0xFF243058, 0xFF1A2244, 235);
            stroke_rounded(cx + 0.5f, 120.5f, w - 1.0f, 43.0f, 21.5f, 1.0f, COL_WHITE, 28);
            ico_search(cx + 22, 142, 7.0f, COL_TEXT_3, 230);
            text_clip_x1 = cx + w - 14; text_fade_w = 16;
            text_draw_c(FONT_TITLE, cx + 38, text_top(FONT_TITLE, 142), ms_recent[i], COL_TEXT_2);
            text_clip_x1 = 1 << 30; text_fade_w = 0;
            if (hit_box(cx, 120, w, 44)) { map_search_submit(ms_recent[i]); return; }
            cx += w + 10;
        }
    }

    /* Keyboard: 5 rows of 52 px keys on a 98 px pitch */
    static const char *rows[4] = {"1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm-"};
    static const int row_x[4] = {24, 24, 73, 73};
    const int kw = 90, kh = 52, pitch = 98, y0 = 292;
    char lab[2] = {0, 0};
    for (int r = 0; r < 4; r++) {
        int y = y0 + r * (kh + 8);
        for (int i = 0; rows[r][i]; i++) {
            lab[0] = rows[r][i];
            if (ms_key(row_x[r] + i * pitch, y, kw, kh, lab, 0)) ms_type(rows[r][i]);
        }
    }
    int y3 = y0 + 3 * (kh + 8), y4 = y0 + 4 * (kh + 8);
    int bx = 73 + 8 * pitch;
    if (ms_key(bx, y3, 996 - bx, kh, "<-", 0) && ms_len) ms_query[--ms_len] = '\0';
    if (ms_key(24, y4, kw, kh, ",", 0)) ms_type(',');
    if (ms_key(24 + pitch, y4, kw, kh, ".", 0)) ms_type('.');
    if (ms_key(24 + 2 * pitch, y4, 580, kh, "space", 0)) ms_type(' ');
    int sx = 24 + 2 * pitch + 588;
    if (ms_key(sx, y4, 996 - sx, kh, NULL, 1)) map_search_submit(ms_query);
    ico_search(sx + 34, y4 + kh / 2, 9.0f, COL_WHITE, 245);
    text_draw(FONT_TITLE_L, sx + 52, text_top(FONT_TITLE_L, y4 + kh / 2), "Search");
}

/* Glass keys floating over the map (also redrawn by the live-map fast path) */
static void draw_map_buttons(int live_map) {
    int portrait = 0;
    if (live_map) {
        uint32_t b = mir_shm->cur & 1;
        portrait = mir_shm->h[b] > mir_shm->w[b];
    }
    if (live_map && !portrait) {
        map_zoom_controls(944, 300);
        map_recentre_button(616, 416);
        glass_button(832, 416, 48, 40, 10);
        ico_search(834 + 22, 434, 9.0f, COL_WHITE, 245);
        if (hit_box(832, 416, 48, 40)) map_search_open_ui();
    } else {
        glass_button(616, 416, 168, 40, 10);
        ico_nav_arrow(640, 436, 7.0f, 0.785f, COL_WHITE, 245);
        text_draw(FONT_BUTTON, 656, text_top(FONT_BUTTON, 436), live_map ? "Centre map" : "Centre vehicle");
        if (hit_box(616, 416, 168, 40)) {
            if (live_map) mirror_pan = 0.5f;
            else map_recentering = 1;
        }
    }
    if (!live_map && link_up() && !nav_banner_live()) {
        const char *hint = "Live map: start ApacheOS map in RTR Dash";
        int hw = text_w(FONT_SECONDARY, hint) + 28;
        glass_button(1008 - hw, 56, hw, 32, 10);
        text_draw_c(FONT_SECONDARY, 1008 - hw + 14, text_top(FONT_SECONDARY, 72), hint, COL_TEXT_2);
    }
    glass_button(944, 416, 48, 40, 10);
    ico_car_front(968, 436, COL_WHITE, 235);
    if (hit_box(944, 416, 48, 40)) current_view = VIEW_VEHICLE;
    glass_button(888, 416, 48, 40, 10);
    ico_fullscreen(912, 436, 0, COL_WHITE);
    if (hit_box(888, 416, 48, 40)) { map_full = 1; map_last_layout = -1; }
}


/* Turn-by-turn banner over the map, fed by RTR Dash over the link daemon (UDP :5302).
 * Hidden when guidance is off or the feed has been silent for 4 s. */
static uint32_t nav_last_seq = 0;
static uint64_t nav_last_ms = 0;

static int nav_banner_live(void) {
    if (!link_shm || link_shm->magic != LINK_SHM_MAGIC) return 0;
    if (link_shm->nav_seq != nav_last_seq) { nav_last_seq = link_shm->nav_seq; nav_last_ms = frame_ms; }
    return link_shm->nav_active && nav_last_ms != 0 && frame_ms - nav_last_ms < 4000;
}

static void arrow_head(float tx, float ty, float dx, float dy, float s, uint32_t col, uint8_t a) {
    float l = sqrtf(dx * dx + dy * dy);
    dx /= l; dy /= l;
    float bx = tx - dx * s, by = ty - dy * s;
    fill_tri_aa(tx, ty, bx - dy * s * 0.72f, by + dx * s * 0.72f, bx + dy * s * 0.72f, by - dx * s * 0.72f, col, a);
}

static void ico_maneuver(float cx, float cy, int m, int exit_no, uint32_t col) {
    const float t = 5.0f;
    const uint8_t a = 255;
    float d = (m == NAV_RIGHT || m == NAV_SLIGHT_RIGHT || m == NAV_SHARP_RIGHT || m == NAV_UTURN_RIGHT) ? 1.0f : -1.0f;
    switch (m) {
    case NAV_LEFT: case NAV_RIGHT: {
        const float p[3][2] = {{-9 * d, 22}, {-9 * d, -2}, {8 * d, -2}};
        ico_polyline(cx, cy, p, 3, t, col, a);
        arrow_head(cx + 20 * d, cy - 2, d, 0, 14, col, a);
        break;
    }
    case NAV_SLIGHT_LEFT: case NAV_SLIGHT_RIGHT: {
        const float p[3][2] = {{-5 * d, 22}, {-5 * d, 6}, {5 * d, -6}};
        ico_polyline(cx, cy, p, 3, t, col, a);
        arrow_head(cx + 13 * d, cy - 16, d, -1.2f, 14, col, a);
        break;
    }
    case NAV_SHARP_LEFT: case NAV_SHARP_RIGHT: {
        const float p[3][2] = {{-8 * d, 22}, {-8 * d, -14}, {4 * d, 0}};
        ico_polyline(cx, cy, p, 3, t, col, a);
        arrow_head(cx + 12 * d, cy + 10, d, 1.1f, 14, col, a);
        break;
    }
    case NAV_UTURN_LEFT: case NAV_UTURN_RIGHT: {
        draw_line_f(cx - 9 * d, cy + 22, cx - 9 * d, cy - 6, t, col, a);
        draw_ring_arc(cx, cy - 6, 9.0f, t, 180.0f, 180.0f, col, a);
        draw_line_f(cx + 9 * d, cy - 6, cx + 9 * d, cy + 4, t, col, a);
        arrow_head(cx + 9 * d, cy + 16, 0, 1, 13, col, a);
        break;
    }
    case NAV_ROUNDABOUT: {
        draw_ring_arc(cx, cy - 2, 11.0f, t * 0.8f, 0.0f, 360.0f, col, a);
        draw_line_f(cx, cy + 24, cx, cy + 9, t, col, a);
        draw_line_f(cx + 8, cy - 10, cx + 15, cy - 17, t, col, a);
        arrow_head(cx + 22, cy - 24, 1, -1, 12, col, a);
        if (exit_no > 0) {
            char e[4];
            snprintf(e, sizeof(e), "%d", exit_no);
            text_center_c(FONT_SECONDARY, (int)cx, text_top(FONT_SECONDARY, (int)cy - 2), e, col);
        }
        break;
    }
    case NAV_ARRIVED:
        draw_circle_f(cx, cy - 6, 13.0f, col, a);
        fill_tri_aa(cx - 11, cy, cx + 11, cy, cx, cy + 22, col, a);
        draw_circle_f(cx, cy - 6, 5.0f, COL_BMW_BLUE, 255);
        break;
    default:
        draw_line_f(cx, cy + 22, cx, cy - 8, t, col, m == NAV_UNKNOWN ? 170 : a);
        arrow_head(cx, cy - 22, 0, -1, 15, col, m == NAV_UNKNOWN ? 170 : a);
        break;
    }
}

static void fmt_nav_dist(int m, char *out, size_t n) {
    if (m < 0) snprintf(out, n, "--");
    else if (m < 1000) snprintf(out, n, "%d m", m < 50 ? m : (m + 5) / 10 * 10);
    else snprintf(out, n, "%.1f km", m / 1000.0);
}

#define NAV_BW 488
#define NAV_BH 92
static void draw_nav_banner_at(int NAV_BX, int NAV_BY) {
    if (!nav_banner_live()) return;
    const link_shm_t *n = link_shm;
    draw_idrive_3d_card(NAV_BX, NAV_BY, NAV_BW, NAV_BH, 16, 0xFF15213A, 0xFF0C1426, 238, COL_BMW_SKY, 1);
    fill_rounded_grad(NAV_BX + 10, NAV_BY + 10, 72, 72, 12, COL_BMW_GLOW, COL_BMW_BLUE, 255);
    ico_maneuver(NAV_BX + 46, NAV_BY + 46, n->nav_maneuver, n->nav_exit, COL_WHITE);

    char big[24], road[96], instr[64], line2[176];
    if (n->nav_maneuver == NAV_ARRIVED) snprintf(big, sizeof(big), "Arrived");
    else fmt_nav_dist(n->nav_dist_m, big, sizeof(big));
    LINK_TEXT(n->nav_road, road);
    LINK_TEXT(n->nav_instr, instr);
    uint32_t c2 = COL_TEXT_2;
    if (n->nav_flags & NAV_FLAG_REROUTING) { snprintf(line2, sizeof(line2), "Rerouting..."); c2 = COL_AMBER; }
    else if (n->nav_flags & NAV_FLAG_GPS_LOST) { snprintf(line2, sizeof(line2), "GPS signal lost"); c2 = COL_AMBER; }
    else if (instr[0] && road[0]) snprintf(line2, sizeof(line2), "%s  -  %s", instr, road);
    else snprintf(line2, sizeof(line2), "%s", instr[0] ? instr : road);

    /* Remaining time and distance, right-aligned */
    char rt[24], rd[24];
    int secs = n->nav_rem_s;
    if (secs < 0) snprintf(rt, sizeof(rt), "--");
    else if (secs < 3600) snprintf(rt, sizeof(rt), "%d min", (secs + 59) / 60);
    else snprintf(rt, sizeof(rt), "%dh %02dm", secs / 3600, (secs % 3600) / 60);
    fmt_nav_dist(n->nav_rem_m, rd, sizeof(rd));
    int rx = NAV_BX + NAV_BW - 18;
    int rtw = text_w(FONT_BODY, rt);
    int rdw = text_w(FONT_LABEL, rd);
    text_draw(FONT_BODY, rx - rtw, NAV_BY + 22, rt);
    text_draw_c(FONT_LABEL, rx - rdw, NAV_BY + 52, rd, COL_TXT_SECONDARY);
    int right_w = (rtw > rdw ? rtw : rdw) + 24;

    text_clip_x1 = rx - right_w; text_fade_w = 24;
    text_draw(FONT_DISPLAY, NAV_BX + 98, NAV_BY + 12, big);
    text_draw_c(FONT_BUTTON, NAV_BX + 98, NAV_BY + 58, line2, c2);
    text_clip_x1 = 1 << 30; text_fade_w = 0;
}

static void draw_nav_banner(void) { draw_nav_banner_at(520, 52); }

/* Fullscreen map: the map fills the screen with floating controls only. */
static void render_map_full(int live_map) {
    int landscape = live_map && mirror_landscape();
    int on_ctl = (press_x0 >= (landscape ? 896 : 952) && press_y0 >= 8 && press_y0 <= 72) ||
                 (press_x0 >= 952 && press_y0 >= 228 && press_y0 <= 332) ||
                 (map_recentre_shown() && press_y0 >= 528 && press_x0 >= 420 && press_x0 <= 604);
    if (landscape) {
        map_gestures(!on_ctl);
    } else if (touch_down && prev_touch_down && !on_ctl) {
        map_recentering = 0;
        map_cam_x -= (float)(touch_x - prev_touch_x);
        map_cam_y -= (float)(touch_y - prev_touch_y);
    }
    if (nav_banner_live()) draw_nav_banner_at(16, 16);
    glass_button(960, 16, 48, 48, 12);
    ico_fullscreen(984, 40, 1, COL_WHITE);
    if (hit_box(952, 8, 64, 64)) { map_full = 0; map_last_layout = -1; }
    if (landscape) {
        glass_button(904, 16, 48, 48, 12);
        ico_search(906 + 22, 38, 10.0f, COL_WHITE, 245);
        if (hit_box(900, 8, 52, 64)) map_search_open_ui();
        map_zoom_controls(960, 236);
        map_recentre_button(428, 536);
    }
}


/* ---- Flowing liquid (charging screen, and inside the Home cards) ---- */
#define LQ_CELL 8
#define LQ_W (W / LQ_CELL + 2)
#define LQ_H (H / LQ_CELL + 2)
static uint32_t lq[LQ_W * LQ_H];

/* Flowing liquid colour at u (0..1.7 across the screen), v (0..1 down it); ex, ey: offset from
 * the centre of the surface it fills, for the soft vignette */
static uint32_t liquid_col(float u, float v, float tm, float ex, float ey) {
    const float dr = 6, dg = 30, db = 90, mr = 28, mg = 112, mb = 205;
    float a = sinf(u * 2.2f + tm * 0.35f + 1.3f * sinf(v * 1.9f - tm * 0.27f));
    float b = sinf(v * 2.6f - tm * 0.31f + 1.5f * sinf(u * 1.7f + tm * 0.22f));
    float c = sinf((u + v) * 1.6f + tm * 0.18f + a * 0.9f);
    float f = 0.5f + 0.22f * a + 0.18f * b + 0.10f * c;
    float k1 = fabsf(sinf(u * 3.0f + b * 2.2f + tm * 0.5f)), k2 = fabsf(sinf(v * 3.4f + a * 2.0f - tm * 0.4f));
    k1 *= k1; k1 *= k1; k1 *= k1;
    k2 *= k2; k2 *= k2; k2 *= k2;
    float caust = k1 * 0.45f + k2 * 0.35f;
    float e = 1.0f - 0.9f * (ex * ex * 1.4f + ey * ey * 2.0f);
    float r = (dr + (mr - dr) * f + caust * 120.0f) * e, g = (dg + (mg - dg) * f + caust * 175.0f) * e,
          bl = (db + (mb - db) * f + caust * 230.0f) * e;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (bl > 255) bl = 255;
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (bl < 0) bl = 0;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
}

/* Bilinear, dithered expansion of a liquid cell grid (LQ_CELL px cells) into a pixel buffer */
typedef struct { const uint32_t *grid; int gw; uint32_t *dst; int dw; } lq_expand_t;
static void liquid_expand(int i0, int i1, void *ctx) {
    const lq_expand_t *e = (const lq_expand_t *)ctx;
    static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    const int cs = LQ_CELL * SS;
    int cr[LQ_W], cg[LQ_W], cb[LQ_W];
    for (int y = i0; y < i1; y++) {
        int gy = y / cs, fy = (y % cs) * 256 / cs;
        const uint32_t *r0 = &e->grid[gy * e->gw], *r1 = &e->grid[(gy + 1) * e->gw];
        for (int gx = 0; gx < e->gw; gx++) {
            uint32_t a = r0[gx], b = r1[gx];
            cr[gx] = (int)((a >> 16) & 255) * (256 - fy) + (int)((b >> 16) & 255) * fy;
            cg[gx] = (int)((a >> 8) & 255) * (256 - fy) + (int)((b >> 8) & 255) * fy;
            cb[gx] = (int)(a & 255) * (256 - fy) + (int)(b & 255) * fy;
        }
        uint32_t *d = &e->dst[y * e->dw];
        const uint8_t *bay = bayer[y & 3];
        for (int gx = 0, x = 0; x < e->dw; gx++) {
            int R = cr[gx], G = cg[gx], B = cb[gx];
            int dR = (cr[gx + 1] - R) / cs, dG = (cg[gx + 1] - G) / cs, dB = (cb[gx + 1] - B) / cs;
            for (int k = 0; k < cs && x < e->dw; k++, x++) {
                int dv = bay[x & 3] * 16;
                d[x] = 0xFF000000u | ((uint32_t)((R + dv) >> 8) << 16) | ((uint32_t)((G + dv) >> 8) << 8) | (uint32_t)((B + dv) >> 8);
                R += dR; G += dG; B += dB;
            }
        }
    }
}

/* ---- Home widget stack: vertically swipeable cards that snap one card at a time ---- */
static int sorted_notifs(int *idx);
static void draw_avatar(float cx, float cy, float r, const char *name, int st);
static void ico_bell(float cx, float cy, uint32_t col, uint8_t a);

#define WG_X 80
#define WG_W 424
#define WG_Y0 48
#define WG_Y1 504
#define WG_GAP 16
enum { WG_MEDIA, WG_SHORTCUTS, WG_NAV, WG_NOTIFS, WG_CONTACTS, WG_SUGGEST, WG_COUNT };
static const int wg_h[WG_COUNT] = {208, 176, 136, 176, 144, 176};
static float wg_scroll = 0.0f, wg_target = 0.0f, wg_vel = 0.0f, wg_svel = 0.0f;

static int wg_dragging = 0;
static float wg_drag_from = 0.0f;
static uint64_t wg_last_ms = 0;

static int wg_total(void) {
    int t = 0;
    for (int i = 0; i < WG_COUNT; i++) t += wg_h[i] + (i ? WG_GAP : 0);
    return t;
}
/* Deck: the scroll runs until the last card is the front card */
static float wg_max(void) {
    return (float)(wg_total() - wg_h[WG_COUNT - 1]);
}
static int wg_animating(void) { return wg_dragging || fabsf(wg_scroll - wg_target) > 0.5f || fabsf(wg_svel) > 4.0f; }

/* A tap inside the visible part of the stack (never the end of a swipe). */
static int wg_tap(int x, int y, int w, int h) {
    return !wg_baking && press_y0 >= WG_Y0 && press_y0 < WG_Y1 && tap_box(x, y, w, h);
}

static void wg_scroll_update(void) {
    float dt = wg_last_ms ? (float)(frame_ms - wg_last_ms) / 1000.0f : 0.016f;
    if (dt <= 0.0f || dt > 0.1f) dt = 0.016f;
    wg_last_ms = frame_ms;
    int in_col = press_x0 >= WG_X - 16 && press_x0 <= WG_X + WG_W + 8 && press_y0 >= 44 && press_y0 < 508;
    float mx = wg_max();
    if (touch_down && prev_touch_down && in_col && press_moved && abs(touch_y - press_y0) >= abs(touch_x - press_x0)) {
        float dy = (float)(touch_y - prev_touch_y);
        if (wg_scroll < 0.0f || wg_scroll > mx) dy *= 0.35f; /* rubber band past the ends */
        wg_scroll -= dy;
        wg_vel = wg_vel * 0.6f + (-dy / dt) * 0.4f;
        if (!wg_dragging) wg_drag_from = wg_scroll;
        wg_dragging = 1;
        wg_target = wg_scroll;
        wg_svel = 0.0f;
        return;
    }
    if (wg_dragging && !touch_down) {
        wg_dragging = 0;
        /* Snap to the nearest card top; a flick moves exactly one card from where the swipe began */
        float mx2 = wg_max(), snaps[WG_COUNT], top = 0.0f;
        int ns = 0;
        for (int i = 0; i < WG_COUNT; i++) {
            float c = top > mx2 ? mx2 : top;
            if (ns == 0 || c > snaps[ns - 1] + 0.5f) snaps[ns++] = c;
            top += (float)(wg_h[i] + WG_GAP);
        }
        int near = 0, start = 0;
        for (int i = 1; i < ns; i++) {
            if (fabsf(snaps[i] - wg_scroll) < fabsf(snaps[near] - wg_scroll)) near = i;
            if (fabsf(snaps[i] - wg_drag_from) < fabsf(snaps[start] - wg_drag_from)) start = i;
        }
        /* Paging: a flick, or a drag of more than ~a fifth of a card, moves one card that way */
        float moved = wg_scroll - wg_drag_from;
        if (near == start && (fabsf(wg_vel) > 400.0f || fabsf(moved) > 48.0f))
            near = start + ((fabsf(moved) > 8.0f ? moved : wg_vel) > 0.0f ? 1 : -1);
        if (near < 0) near = 0;
        if (near >= ns) near = ns - 1;
        wg_target = snaps[near];
        /* hand the finger's velocity to the spring, capped so a hard flick still lands softly */
        wg_svel = wg_vel > 2400.0f ? 2400.0f : (wg_vel < -2400.0f ? -2400.0f : wg_vel);
        wg_vel = 0.0f;
    }
    /* Critically damped spring: carries the flick, settles without overshoot */
    const float ks = 170.0f, cs = 2.0f * sqrtf(170.0f);
    for (int st = 0; st < 2; st++) {
        float h2 = dt * 0.5f;
        float acc = ks * (wg_target - wg_scroll) - cs * wg_svel;
        wg_svel += acc * h2;
        wg_scroll += wg_svel * h2;
    }
    if (fabsf(wg_target - wg_scroll) < 0.4f && fabsf(wg_svel) < 4.0f) { wg_scroll = wg_target; wg_svel = 0.0f; }

}

/* Card label ("My Phone" / "Suggestions" style): small, light weight, grey */
static void wg_label(int x, int y, const char *title) {
    text_draw_c(FONT_LABEL, x, text_top(FONT_LABEL, y + 24), title, COL_TXT_SECONDARY);
}

static void wg_header(int y, const char *title) { wg_label(WG_X + 48, y, title); }

/* Matte graphite key inside a card: same lean as the slab, flat fill, 1px top/left catch-light */
static void wg_pill(int x, int y, int w, int h) {
    const float s = CARD_SKEW;
    float fx = (float)(x * SS), fy = (float)(y * SS), fw = (float)(w * SS), fh = (float)(h * SS);
    float hw = fw * 0.5f, hh = fh * 0.5f, cx = fx + hw, cy = fy + hh, R = (float)(CARD_RADIUS * SS);
    for (int yy = (int)fy; yy < (int)(fy + fh); yy++) {
        float off = s * ((float)yy + 0.5f - fy), ty = ((float)yy - fy) / (fh - 1.0f);
        uint32_t c = lerp_col(CARD_TILE_TOP, CARD_TILE_BOTTOM, ty);
        for (int xx = (int)(fx + off) - 1; xx < (int)(fx + off + fw) + 2; xx++) {
            float lx = (float)xx + 0.5f - off;
            float cov = 0.5f - rrect_sdf(lx, (float)yy + 0.5f, cx, cy, hw, hh, R);
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blend_px(xx, yy, dither_px(xx, yy, c), (uint8_t)(cov * 255.0f));
            if ((float)yy - fy < 1.0f * SS || lx - fx < 1.0f * SS)
                blend_px(xx, yy, CARD_EDGE_HIGHLIGHT, (uint8_t)(cov * CARD_EDGE_HL_ALPHA));
        }
    }
}

static void wg_media(int y) {
    int has_media = link_up() && media_title[0];
    if (has_media && strstr(media_app, "Spotify")) ico_spotify(112, y + 24);
    else ico_note_thin(112, y + 24, 1.0f, CARD_LABEL_COLOR, 255);
    wg_label(124, y, has_media ? media_app : "Media");
    text_clip_x1 = 376; text_fade_w = 32;
    text_draw(FONT_HEADLINE, 104, y + 46, has_media ? media_title : "Nothing playing");
    text_clip_x1 = 376; text_fade_w = 26;
    text_draw(FONT_SECONDARY, 104, y + 80, has_media ? media_artist : (link_up() ? "Play music on your phone" : "Connect phone: ApacheOS Link"));
    text_clip_x1 = 1 << 30; text_fade_w = 0;
    draw_media_art(384, y + 16, 88);
    const int ccy = y + 160;
    const int ctl_x[4] = {128, 208, 288, 436};
    uint8_t ca = has_media ? 255 : 120;
    ico_track(ctl_x[0], ccy, -1, CARD_ICON_COLOR, ca);
    if (media_playing) ico_pause_thin(ctl_x[1], ccy, CARD_ICON_COLOR, ca);
    else ico_play_thin(ctl_x[1], ccy, CARD_ICON_COLOR, ca);
    ico_track(ctl_x[2], ccy, 1, CARD_ICON_COLOR, ca);
    ico_target_thin(ctl_x[3], ccy, CARD_ICON_COLOR, 255);
    if (has_media && wg_tap(ctl_x[0] - 26, ccy - 26, 52, 52)) link_cmd("media prev");
    if (has_media && wg_tap(ctl_x[1] - 26, ccy - 26, 52, 52)) link_cmd("media toggle");
    if (has_media && wg_tap(ctl_x[2] - 26, ccy - 26, 52, 52)) link_cmd("media next");
    if (wg_tap(ctl_x[3] - 26, ccy - 26, 52, 52) || wg_tap(104, y + 36, 264, 70)) current_view = VIEW_MEDIA;
}

static void wg_shortcuts(int y) {
    ico_apps(108, y + 24, CARD_LABEL_COLOR, 255);
    wg_header(y, "Shortcuts");
    static const char *lbl[4] = {"Phone", "Notifications", "Full map", "Vehicle"};
    for (int i = 0; i < 4; i++) {
        int py = y + 52 + (i >> 1) * 60, pw = 186, ph = 50;
        int px = 96 + (i & 1) * 194 + (int)lroundf(CARD_SKEW * (float)(py - y));
        wg_pill(px, py, pw, ph);
        px += (int)lroundf(CARD_SKEW * ph * 0.5f);
        float icx = px + 26.0f, icy = py + 25.0f;
        if (i == 0) ico_phone(icx, icy, CARD_ICON_COLOR, 255);
        else if (i == 1) ico_bell(icx, icy, CARD_ICON_COLOR, 255);
        else if (i == 2) ico_nav_arrow(icx, icy, 7.0f, 0.785f, CARD_ICON_COLOR, 255);
        else ico_car_front(icx, icy, CARD_ICON_COLOR, 255);
        text_draw(FONT_BUTTON, px + 48, text_top(FONT_BUTTON, py + 25), lbl[i]);
        char num[4];
        snprintf(num, sizeof(num), "%d", i + 1);
        text_draw(FONT_SECONDARY, px + pw - 18, py + ph - 20, num);
        if (wg_tap(px, py, pw, ph)) {
            if (i == 0) current_view = VIEW_PHONE;
            else if (i == 1) current_view = VIEW_NOTIFS;
            else if (i == 2) { map_full = 1; map_last_layout = -1; }
            else current_view = VIEW_VEHICLE;
        }
    }
}

static void wg_nav(int y) {
    ico_nav_arrow(110, y + 24, 7.0f, 0.785f, CARD_LABEL_COLOR, 255);
    wg_header(y, "Navigation");
    if (nav_banner_live()) {
        const link_shm_t *n = link_shm;
        fill_rounded_grad(104, y + 48, 64, 64, 12, COL_BMW_GLOW, COL_BMW_BLUE, 255);
        ico_maneuver(136, y + 80, n->nav_maneuver, n->nav_exit, COL_WHITE);
        char big[24], road[96], instr[64], rem[48], rd[24];
        if (n->nav_maneuver == NAV_ARRIVED) snprintf(big, sizeof(big), "Arrived");
        else fmt_nav_dist(n->nav_dist_m, big, sizeof(big));
        LINK_TEXT(n->nav_road, road);
        LINK_TEXT(n->nav_instr, instr);
        fmt_nav_dist(n->nav_rem_m, rd, sizeof(rd));
        if (n->nav_rem_s >= 0) snprintf(rem, sizeof(rem), "%d min  -  %s left", (n->nav_rem_s + 59) / 60, rd);
        else snprintf(rem, sizeof(rem), "%s left", rd);
        text_clip_x1 = WG_X + WG_W - 16; text_fade_w = 24;
        text_draw(FONT_HEADLINE_L, 184, y + 48, big);
        text_draw(FONT_SECONDARY, 184, y + 80, road[0] ? road : instr);
        text_draw(FONT_SECONDARY, 184, y + 100, rem);
        text_clip_x1 = 1 << 30; text_fade_w = 0;
    } else {
        text_draw(FONT_HEADLINE, 104, y + 52, "No active route");
        text_draw(FONT_SECONDARY, 104, y + 86, mirror_live() ? "Start a route in RTR Dash" : "Map not connected");
        wg_pill(352, y + 56, 128, 44);
        text_draw_c(FONT_LABEL, 416 - text_w(FONT_LABEL, "Full map") / 2, text_top(FONT_LABEL, y + 78), "Full map", CARD_ICON_COLOR);
    }
    if (wg_tap(WG_X, y, WG_W, wg_h[WG_NAV])) { map_full = 1; map_last_layout = -1; }
}

static void wg_notifs(int y) {
    ico_bell(110, y + 24, CARD_LABEL_COLOR, 255);
    wg_header(y, "Notifications");
    if (!link_up()) {
        text_draw(FONT_SECONDARY, 104, y + 64, "Connect phone: ApacheOS Link");
    } else {
        int idx[LINK_MAX_NOTIFS];
        int n = sorted_notifs(idx);
        if (n > 0) {
            char cnt[8];
            snprintf(cnt, sizeof(cnt), "%d", n);
            int bw = text_w(FONT_CAPTION, cnt) + 16;
            fill_rounded_pill(WG_X + WG_W - 24 - bw, y + 14, bw, 20, 10, COL_BMW_SKY, 230);
            text_center_c(FONT_CAPTION, WG_X + WG_W - 24 - bw / 2, text_top(FONT_CAPTION, y + 24), cnt, COL_TXT_PRIMARY);
        }
        if (n == 0) text_draw(FONT_SECONDARY, 104, y + 64, "No notifications");
        for (int i = 0; i < n && i < 2; i++) {
            const link_notif_t *nt = &link_shm->notifs[idx[i]];
            char app[40], title[96], text[256];
            LINK_TEXT(nt->app, app);
            LINK_TEXT(nt->title, title);
            LINK_TEXT(nt->text, text);
            int ry = y + 48 + i * 60;
            draw_avatar(122.0f, ry + 24.0f, 17.0f, app, FONT_LABEL);
            text_clip_x1 = WG_X + WG_W - 20; text_fade_w = 24;
            text_draw(FONT_BUTTON, 150, ry + 6, title[0] ? title : app);
            text_draw(FONT_SECONDARY, 150, ry + 28, text);
            text_clip_x1 = 1 << 30; text_fade_w = 0;
        }
    }
    if (wg_tap(WG_X, y, WG_W, wg_h[WG_NOTIFS])) current_view = VIEW_NOTIFS;
}

static void wg_contacts(int y) {
    ico_phone(110, y + 24, CARD_LABEL_COLOR, 255);
    wg_header(y, "Contacts");
    int n = link_up() ? (int)link_shm->contact_count : 0;
    if (n == 0) {
        text_draw(FONT_SECONDARY, 104, y + 64, link_up() ? "No contacts synced" : "Connect phone: ApacheOS Link");
        return;
    }
    int shown = 0;
    for (int i = 0; i < n && shown < 4; i++) {
        char name[48], first[16];
        LINK_TEXT(link_shm->contacts[i].name, name);
        if (!((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= 'a' && name[0] <= 'z'))) continue;
        int cx = 132 + shown++ * 96;
        size_t k = 0;
        while (name[k] && name[k] != ' ' && k < sizeof(first) - 1) { first[k] = name[k]; k++; }
        first[k] = 0;
        draw_avatar((float)cx, y + 74.0f, 24.0f, name, FONT_TITLE_L);
        text_clip_x1 = cx + 44; text_fade_w = 12;
        text_draw(FONT_SECONDARY, cx - text_w(FONT_SECONDARY, first) / 2, y + 108, first);
        text_clip_x1 = 1 << 30; text_fade_w = 0;
        if (wg_tap(cx - 44, y + 44, 88, 90)) { sel_contact = i; current_view = VIEW_PHONE; }
    }
}

static void wg_suggest(int y) {
    ico_suggest(110, y + 24, CARD_LABEL_COLOR, 255);
    wg_label(124, y, "Suggestions");
    const int tile_cx[3] = {167, 292, 417};
    for (int i = 0; i < 3; i++) draw_tile(tile_cx[i], y + 48, i);
    draw_tile_label(tile_cx[0], y + 104, "Weather", 0);
    draw_tile_label(tile_cx[1], y + 104, "My Modes", 0);
    draw_tile_label(tile_cx[1], y + 122, "and My Modes", 1);
    draw_tile_label(tile_cx[2], y + 104, "Connected-", 0);
    draw_tile_label(tile_cx[2], y + 122, "Drive", 0);
    if (wg_tap(tile_cx[1] - 48, y + 40, 96, 104)) current_view = VIEW_SYSTEM;
    if (wg_tap(tile_cx[2] - 48, y + 40, 96, 104)) current_view = VIEW_VEHICLE;
}

static void wg_content(int i, int y) {
    if (i == WG_MEDIA) wg_media(y);
    else if (i == WG_SHORTCUTS) wg_shortcuts(y);
    else if (i == WG_NAV) wg_nav(y);
    else if (i == WG_NOTIFS) wg_notifs(y);
    else if (i == WG_CONTACTS) wg_contacts(y);
    else wg_suggest(y);
}

/* Each card is baked once into an offscreen band (premultiplied ARGB, the card drawn at band row
 * WG_BAND_TOP), then composited over the live map. The slab is baked once; the content layer is
 * re-baked only when its data changes. Alpha comes from drawing each layer on black and on white. */
#define WG_BW 528
#define WG_BAND_TOP 8
#define WG_BAND_EXTRA 36
#define WG_MAXBH (208 + WG_BAND_EXTRA)
static uint32_t wg_bg[WG_COUNT][WG_BW * SS * WG_MAXBH * SS];
static uint32_t wg_band[WG_COUNT][WG_BW * SS * WG_MAXBH * SS]; /* content layer, over slab + liquid */
static uint32_t wg_tmp_b[WG_BW * SS * WG_MAXBH * SS], wg_tmp_w[WG_BW * SS * WG_MAXBH * SS];
static uint32_t wg_sig_done[WG_COUNT];
static uint8_t wg_bg_done[WG_COUNT];
static uint8_t wg_mask[WG_COUNT][WG_BW * SS * WG_MAXBH * SS]; /* slab body coverage: where the frost shows */
static uint32_t wg_frost[PW * PH];
static uint32_t wg_frost_key = 0;
static uint64_t wg_frost_ms = 0;

/* Blurred, icy copy of the map behind the card column; rebuilt only when the map under it moves
 * (at most every 250 ms for the live phone map, whose blur hides the lag). */
static void wg_frost_update(void) {
    int live = mirror_live();
    uint32_t key = live ? (0x80000000u | (mir_shm->seq * 2654435761u >> 1)) : (((uint32_t)map_cam_x << 16) ^ (uint32_t)map_cam_y) | 1u;
    if (key == wg_frost_key || (live && wg_frost_key >> 31 && frame_ms - wg_frost_ms < 250)) return;
    wg_frost_key = key;
    wg_frost_ms = frame_ms;
    frost_region(wg_frost, (WG_X - 16) * SS, (WG_Y0 - 14) * SS, WG_BW * SS, 512 * SS);
}

static void wg_two_pass(int i, int slab, uint32_t *out) {
    int bw = WG_BW * SS, bh = (wg_h[i] + WG_BAND_EXTRA) * SS, n = bw * bh;
    uint32_t *save = cv;
    int sw = cv_w, sh = cv_h, c0 = clip_y0, c1 = clip_y1, tx = text_clip_x1, tf = text_fade_w;
    wg_baking = 1;
    for (int pass = 0; pass < 2; pass++) {
        uint32_t *buf = pass ? wg_tmp_w : wg_tmp_b, fill = pass ? 0xFFFFFFFFu : 0xFF000000u;
        for (int k = 0; k < n; k++) buf[k] = fill;
        set_canvas(buf, bw, bh);
        clip_y0 = 0; clip_y1 = bh;
        if (slab) draw_slab_card(WG_X, WG_BAND_TOP, WG_W, wg_h[i], CARD_RADIUS);
        else wg_content(i, WG_BAND_TOP);
    }
    wg_baking = 0;
    set_canvas(save, sw, sh);
    clip_y0 = c0; clip_y1 = c1; text_clip_x1 = tx; text_fade_w = tf;
    for (int k = 0; k < n; k++) {
        uint32_t b = wg_tmp_b[k], w = wg_tmp_w[k];
        int d = (int)(((w >> 16) & 255) - ((b >> 16) & 255)) + (int)(((w >> 8) & 255) - ((b >> 8) & 255)) + (int)((w & 255) - (b & 255));
        int a = 255 - d / 3;
        if (a < 0) a = 0; else if (a > 255) a = 255;
        out[k] = ((uint32_t)a << 24) | (b & 0xFFFFFFu);
    }
}

static inline uint32_t premul_over(uint32_t src, uint32_t dst) {
    uint32_t a = src >> 24, inv = 255 - a;
    uint32_t r = ((src >> 16) & 255) + ((((dst >> 16) & 255) * inv + 127) / 255);
    uint32_t g = ((src >> 8) & 255) + ((((dst >> 8) & 255) * inv + 127) / 255);
    uint32_t b = (src & 255) + (((dst & 255) * inv + 127) / 255);
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    uint32_t da = dst >> 24, oa = a + (da * inv + 127) / 255;
    return (oa << 24) | (r << 16) | (g << 8) | b;
}

static void wg_bake(int i) {
    if (!wg_bg_done[i]) {
        wg_two_pass(i, 1, wg_bg[i]);
        int bw = WG_BW * SS, bh = (wg_h[i] + WG_BAND_EXTRA) * SS;
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++)
                wg_mask[i][y * bw + x] = (uint8_t)(slab_cov(x, y, WG_X * SS, WG_BAND_TOP * SS, WG_W * SS, wg_h[i] * SS, CARD_RADIUS * SS) * 255.0f);
        wg_bg_done[i] = 1;
    }
    wg_two_pass(i, 0, wg_band[i]);
}

static uint32_t fnv(uint32_t h, const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    for (size_t k = 0; k < n; k++) h = (h ^ b[k]) * 16777619u;
    return h;
}
static uint32_t fnv_s(uint32_t h, const char *s) { return fnv(h, s, strlen(s) + 1); }

static uint32_t wg_sig(int i) {
    uint32_t h = 2166136261u;
    int up = link_up();
    h = fnv(h, &up, sizeof(up));
    if (i == WG_MEDIA) {
        h = fnv_s(h, media_title); h = fnv_s(h, media_artist); h = fnv_s(h, media_app);
        h = fnv(h, &media_playing, sizeof(media_playing));
    } else if (i == WG_NAV) {
        int live = nav_banner_live(), ml = mirror_live();
        h = fnv(h, &live, sizeof(live)); h = fnv(h, &ml, sizeof(ml));
        if (live) {
            const link_shm_t *n = link_shm;
            h = fnv(h, &n->nav_maneuver, 4); h = fnv(h, &n->nav_dist_m, 4); h = fnv(h, &n->nav_rem_m, 4);
            h = fnv(h, &n->nav_rem_s, 4); h = fnv_s(h, n->nav_road); h = fnv_s(h, n->nav_instr);
        }
    } else if (i == WG_NOTIFS && up) {
        int idx[LINK_MAX_NOTIFS];
        int n = sorted_notifs(idx);
        h = fnv(h, &n, sizeof(n));
        for (int k = 0; k < n && k < 2; k++) {
            h = fnv_s(h, link_shm->notifs[idx[k]].key);
            h = fnv_s(h, link_shm->notifs[idx[k]].title);
            h = fnv_s(h, link_shm->notifs[idx[k]].text);
        }
    } else if (i == WG_CONTACTS && up) {
        uint32_t c = link_shm->contact_count;
        h = fnv(h, &c, sizeof(c));
        for (uint32_t k = 0; k < c && k < 8; k++) h = fnv_s(h, link_shm->contacts[k].name);
    }
    return h | 1u;
}

/* Card deck, anchored to the bottom of the column (just above the dock): the front card's bottom sits
 * at DECK_BOTTOM; the next two wait behind it, smaller and darker, with only their top edges peeking out
 * above it. Swiping up slides the front card up and
 * away while the card behind grows forward into its place. The deck position p is continuous
 * (card index + fraction), derived from wg_scroll so dragging and the snap spring work unchanged. */
#define DECK_BOTTOM (WG_Y1 - 6)
#define WG_SHADOW_Y1 512 /* the front card's drop shadow may run below the column, down to the dock */
static float wg_deck_pos(void) {
    float top = 0.0f;
    for (int i = 0; i < WG_COUNT - 1; i++) {
        float step = (float)(wg_h[i] + WG_GAP);
        if (wg_scroll < top + step) return (float)i + (wg_scroll - top) / step;
        top += step;
    }
    return (float)(WG_COUNT - 1) + (wg_scroll - top) / (float)(wg_h[WG_COUNT - 1] + WG_GAP);
}

/* The charging screen's liquid, in band coordinates (shared by every card), redrawn once a frame */
#define CLQ_W (WG_BW / LQ_CELL + 2)
#define CLQ_H (WG_MAXBH / LQ_CELL + 2)
static const int card_liquid_on = CARD_LIQUID_ALPHA > 0;
static uint32_t wg_lq_grid[CLQ_W * CLQ_H];
static uint32_t wg_lq[WG_BW * SS * WG_MAXBH * SS];
static uint64_t wg_lq_ms = 0;

static void wg_liquid_update(void) {
    if (!CARD_LIQUID_ALPHA || frame_ms == wg_lq_ms) return;
    wg_lq_ms = frame_ms;
    float tm = (float)(frame_ms % 3600000u) / 1000.0f;
    const float ku = 1.7f / (1024.0f * CARD_LIQUID_SCALE), kv = 1.0f / (600.0f * CARD_LIQUID_SCALE);
    for (int gy = 0; gy < CLQ_H; gy++) {
        float py = (float)(gy * LQ_CELL), ey = (py - (WG_BAND_TOP + 104.0f)) / 208.0f;
        for (int gx = 0; gx < CLQ_W; gx++) {
            float px = (float)(gx * LQ_CELL), ex = (px - (WG_X + WG_W * 0.5f)) / (float)WG_W;
            wg_lq_grid[gy * CLQ_W + gx] = liquid_col(px * ku, py * kv, tm, ex * 0.8f, ey * 0.6f);
        }
    }
    lq_expand_t e = { wg_lq_grid, CLQ_W, wg_lq, WG_BW * SS };
    par_for(WG_MAXBH * SS, liquid_expand, &e);
}

static inline uint32_t bilerp_px(const uint32_t *s0, const uint32_t *s1, int xi, int wx, int wy) {
    uint32_t a = s0[xi], b = s0[xi + 1], c = s1[xi], d = s1[xi + 1], o = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        int t = (int)((a >> sh) & 255) * (256 - wx) + (int)((b >> sh) & 255) * wx;
        int u = (int)((c >> sh) & 255) * (256 - wx) + (int)((d >> sh) & 255) * wx;
        int v = (t * (256 - wy) + u * wy) >> 16;
        o |= (uint32_t)(v > 255 ? 255 : v) << sh;
    }
    return o;
}

/* Per pixel, bottom to top: map, frosted map (slab body), slab + shadow, liquid (slab body),
 * press lift, content; then the deck's dim and fade. */
static void wg_blit_card(int i, float top, float sc, int dim, int fade, float clip_bot, int lift) {
    int cy0 = (WG_Y0 - 6) * SS, cy1 = (int)(clip_bot * SS), bw = WG_BW * SS;
    if (cy1 > WG_SHADOW_Y1 * SS) cy1 = WG_SHADOW_Y1 * SS;
    int bh = (wg_h[i] + WG_BAND_EXTRA) * SS;
    float bcy = ((float)WG_BAND_TOP + wg_h[i] * 0.5f) * SS, bcx = (WG_X + WG_W * 0.5f) * SS;
    float scy = (top + wg_h[i] * 0.5f * sc) * SS;
    int r0 = (int)(scy - bcy * sc) - 1, r1 = (int)(scy + (bh - bcy) * sc) + 1;
    if (r1 <= cy0 || r0 >= cy1) return;
    if (wg_sig_done[i] != wg_sig(i)) { wg_bake(i); wg_sig_done[i] = wg_sig(i); }
    int scaled = sc < 0.999f;
    float inv = 1.0f / sc;
    uint32_t fa = fade >= 256 ? 256 : (uint32_t)fade;
    for (int sy = r0 < cy0 ? cy0 : r0; sy < (r1 > cy1 ? cy1 : r1); sy++) {
        uint32_t *dst = &backbuf[sy * PW];
        float rf = bcy + ((float)sy + 0.5f - scy) * inv - 0.5f;
        int ri = (int)floorf(rf);
        if (ri < 0 || ri >= bh) continue;
        int wy = (int)((rf - ri) * 256.0f), ri1 = ri + 1 < bh ? ri + 1 : ri;
        const uint32_t *b0 = &wg_bg[i][ri * bw], *b1 = &wg_bg[i][ri1 * bw];
        const uint32_t *f0 = &wg_band[i][ri * bw], *f1 = &wg_band[i][ri1 * bw];
        const uint32_t *lrow = &wg_lq[ri * bw];
        const uint8_t *mrow0 = &wg_mask[i][ri * bw], *mrow = &wg_mask[i][(wy >= 128 ? ri1 : ri) * bw];
        const uint32_t *frow = &wg_frost[sy * PW];
        for (int x = (WG_X - 12) * SS; x < bw; x++) {
            uint32_t bgp, fgp, lc, m;
            if (!scaled) {
                bgp = b0[x]; fgp = f0[x]; lc = lrow[x]; m = mrow0[x];
            } else {
                float xf = bcx + ((float)x + 0.5f - bcx) * inv - 0.5f;
                int xi = (int)floorf(xf);
                if (xi < 0 || xi + 1 >= bw) continue;
                int wx = (int)((xf - xi) * 256.0f);
                m = mrow[wx >= 128 ? xi + 1 : xi];
                bgp = bilerp_px(b0, b1, xi, wx, wy);
                fgp = bilerp_px(f0, f1, xi, wx, wy);
                lc = lrow[xi];
            }
            if (!(bgp >> 24) && !(fgp >> 24)) continue;
            uint32_t base = dst[x], under = base;
            if (m) under = mix_px(under, frow[x], (m * fa) >> 8);
            uint32_t c = premul_over(bgp, under) | 0xFF000000u;
            if (m) {
                if (CARD_LIQUID_ALPHA) c = mix_px(c, lc, CARD_LIQUID_ALPHA * m / 255);
                if (lift) c = mix_px(c, CARD_EDGE_HIGHLIGHT, CARD_PRESS_LIFT * m / 255);
            }
            c = premul_over(fgp, c) | 0xFF000000u;
            if (dim < 256) c = mix_px(c, 0xFF000000u, (uint32_t)(256 - dim) * (bgp >> 24) >> 8);
            dst[x] = fa < 256 ? mix_px(base, c, fa) : c;
        }
    }
}

static void wg_compose(void) {
    wg_frost_update();
    wg_liquid_update();
    float p = wg_deck_pos();
    int f0 = (int)floorf(p);
    if (f0 < 0) f0 = 0;
    if (f0 > WG_COUNT - 1) f0 = WG_COUNT - 1;
    float fr = p - (float)f0;
    /* height of the front slot eases between the leaving card and the arriving one */
    float hf = (float)wg_h[f0];
    if (f0 + 1 < WG_COUNT) hf += ((float)wg_h[f0 + 1] - hf) * (fr < 0.0f ? 0.0f : (fr > 1.0f ? 1.0f : fr));
    /* back to front, the leaving card last so it slides over the deck */
    for (int i = WG_COUNT - 1; i >= 0; i--) {
        float rel = (float)i - p;
        if (rel <= -1.0f || rel > 2.6f) continue;
        if (rel <= 0.0f) {
            /* front / leaving: slides straight up, solid until it fades over the last 30% */
            float top = (float)(DECK_BOTTOM - wg_h[i]) + rel * (float)(wg_h[i] + 40);
            int fade = rel > -0.7f ? 256 : (int)((1.0f + rel) / 0.3f * 256.0f);
            int lift = rel > -0.02f && touch_down && !press_moved && press_x0 >= WG_X && press_x0 < WG_X + WG_W &&
                       press_y0 >= (int)top && press_y0 < (int)top + wg_h[i];
            wg_blit_card(i, top, 1.0f, 256, fade < 0 ? 0 : fade, (float)WG_SHADOW_Y1, lift);
        } else if (rel < 1.0f) {
            /* no cards peek out behind the front one: the next card only appears while it grows forward */
            float d = rel;
            float sc = 1.0f - 0.06f * d;
            float top = (float)DECK_BOTTOM - hf;
            int dim = 256 - (int)(d * 72.0f);
            int fade = (int)((1.0f - d) * 256.0f);
            wg_blit_card(i, top, sc, dim, fade, (float)DECK_BOTTOM, 0);
        }
    }
}

static void wg_rail(void) {
    float view = (float)(WG_Y1 - WG_Y0), total = (float)wg_total();
    float th = 428.0f * view / total, f = wg_max() > 0.0f ? wg_scroll / wg_max() : 0.0f;
    if (f < 0.0f) f = 0.0f; else if (f > 1.0f) f = 1.0f;
    fill_rounded_pill(68, 60, 3, 428, 1, COL_WHITE, 26);
    fill_rounded_pill(67, 60 + (int)((428.0f - th) * f), 5, (int)th, 2, COL_BMW_GLOW, 220);
}

static void render_widgets(void) {
    wg_scroll_update();
    wg_compose();
    /* Taps: run the cards' hit tests with drawing clipped away */
    if (touch_released) {
        int c0 = clip_y0, c1 = clip_y1;
        clip_y0 = clip_y1 = 0;
        /* only the settled front card of the deck takes taps */
        float p = wg_deck_pos();
        int f = (int)lroundf(p);
        if (fabsf(p - (float)f) < 0.02f && f >= 0 && f < WG_COUNT) wg_content(f, DECK_BOTTOM - wg_h[f]);
        clip_y0 = c0; clip_y1 = c1;
    }
    wg_rail();
}

/* Swipe frames redraw only the widget column over the live map. */
#define WG_RX0 56
#define WG_RX1 532
static int wg_fast_ok = 0;
static void wg_fast_frame(void) {
    if (mirror_live()) {
        render_mirror_clip(WG_RX0, 44, WG_RX1, 512);
    } else {
        int ox = (int)map_cam_x * SS, oy = (int)map_cam_y * SS;
        for (int y = 44 * SS; y < 512 * SS; y++)
            memcpy(&backbuf[y * PW + WG_RX0 * SS], &world_map[(y + oy) * WMW + ox + WG_RX0 * SS], (size_t)(WG_RX1 - WG_RX0) * SS * 4);
    }
    apply_vignette_clip(WG_RX0, WG_RX1, 44, 512);
    wg_scroll_update();
    wg_compose();
    wg_rail();
    ov_present(WG_RX0, 44, WG_RX1, 512);
}

static void render_home(int aa_live) {
    (void)aa_live;
    /* Map drag-to-pan and recentre animation */
    int on_buttons = (touch_y >= 410 && touch_y <= 462 && ((touch_x >= 610 && touch_x <= 790) || touch_x >= 938));
    int live_map = mirror_live();
    if (live_map && mirror_landscape()) {
        int on_ctl = (press_x0 >= 880 && press_y0 >= 292 && press_y0 <= 462) ||
                     (press_x0 >= 826 && press_y0 >= 410 && press_y0 <= 462) ||
                     (press_x0 >= 610 && press_x0 <= 790 && press_y0 >= 410 && press_y0 <= 462) ||
                     (nav_banner_live() && press_x0 >= 520 && press_y0 <= 148);
        map_gestures(press_x0 > 520 && press_y0 > 44 && press_y0 < 510 && !on_ctl);
    } else if (touch_down && prev_touch_down && touch_x > 520 && touch_y > 44 && touch_y < 510 && !on_buttons) {
        if (live_map) {
            mirror_pan -= (float)(touch_y - prev_touch_y) / 500.0f;
            if (mirror_pan < 0.0f) mirror_pan = 0.0f;
            if (mirror_pan > 1.0f) mirror_pan = 1.0f;
        } else {
            map_recentering = 0;
            map_cam_x -= (float)(touch_x - prev_touch_x);
            map_cam_y -= (float)(touch_y - prev_touch_y);
        }
    }
    if (map_recentering) {
        map_cam_x += (MAP_CAM_X0 - map_cam_x) * 0.18f;
        map_cam_y += (MAP_CAM_Y0 - map_cam_y) * 0.18f;
        if (fabsf(map_cam_x - MAP_CAM_X0) < 0.5f && fabsf(map_cam_y - MAP_CAM_Y0) < 0.5f) {
            map_cam_x = MAP_CAM_X0; map_cam_y = MAP_CAM_Y0; map_recentering = 0;
        }
    }

    /* Layout on an 8px grid: cards x 80..504, 24px inner padding */
    /* Left rail: decorative signature only, no touch targets */
    draw_signature();

    render_widgets();

    /* Map overlay buttons */
    draw_map_buttons(live_map);
    draw_nav_banner();
}

/* SPORT VIEW: Dual-Pod M-Sport / xDrive Cluster */
static void render_sport(float temp_c) {
    draw_idrive_3d_card(32, 50, 960, 452, 22, 0xFF0E1522, 0xFF070B12, 232, COL_CARD_BORDER, 0);
    /* Subtle M-Sport tri-color top bar */
    fill_rect(64, 50, 42, 3, COL_CYAN);
    fill_rect(106, 50, 42, 3, COL_BMW_BLUE);
    fill_rect(148, 50, 42, 3, COL_M_RED);
    text_draw_c(FONT_BUTTON, 64, 72, "BMW xDRIVE  |  M-SPORT TELEMETRY", COL_SILVER);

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
            text_center_c(FONT_TINY, lx + (int)(cosf(ang) * 90.0f), ly + (int)(sinf(ang) * 90.0f) - 6, nl, COL_MUTED);
        }
    }
    char sb[16]; snprintf(sb, sizeof(sb), "%d", (int)spd);
    text_center(FONT_GAUGE, lx, ly - 36, sb);
    text_center_c(FONT_BUTTON, lx, ly + 36, "KM/H", COL_SILVER);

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
        text_center_c(FONT_TINY, rx + (int)(cosf(ang) * 90.0f), ry + (int)(sinf(ang) * 90.0f) - 6, nl, t >= 7 ? COL_M_RED : COL_MUTED);
    }
    char rb[16]; snprintf(rb, sizeof(rb), "%.1f", rpm);
    text_center(FONT_GAUGE, rx, ry - 36, rb);
    text_center_c(FONT_BUTTON, rx, ry + 36, "x1000 RPM", COL_SILVER);

    /* Center Gear & Live xDrive Torque Split */
    int gear = 1 + (int)(spd / 26.0f); if (gear > 8) gear = 8;
    char gb[8]; snprintf(gb, sizeof(gb), "D%d", map_cruise ? gear : 0);
    draw_idrive_3d_card(446, 156, 132, 134, 18, 0xFF121C2C, 0xFF0A1019, 228, mode_colors[ride_mode], 1);
    text_center_c(FONT_SECONDARY, 512, 174, "xDRIVE", COL_SILVER);
    text_center(FONT_DISPLAY, 512, 204, map_cruise ? gb : "P");

    int rear_pct = 55 + (int)(15.0f * sinf(anim_phase * 0.9f));
    int front_pct = 100 - rear_pct;
    char tq[32]; snprintf(tq, sizeof(tq), "F %d%%  |  R %d%%", front_pct, rear_pct);
    text_center_c(FONT_SECONDARY, 512, 310, tq, COL_SILVER);
    fill_rounded_pill(446, 334, 132, 5, 2, 0xFF1A2538, 220);
    fill_rounded_pill(446, 334, (132 * front_pct) / 100, 5, 2, COL_BMW_SKY, 240);

    int secs = lap_ms / 1000;
    char lstr[64]; snprintf(lstr, sizeof(lstr), "LAP %02d:%02d.%02d   |   TEMP %.1fC", secs / 60, secs % 60, (lap_ms % 1000) / 10, temp_c);
    text_draw(FONT_TITLE_L, 64, 444, lstr);
    draw_frosted_card(658, 430, 144, 48, 14, 0xFF141D2B, 0xFF0C121C, 220, lap_running ? COL_M_RED : COL_GREEN, 1);
    text_center(FONT_BUTTON, 730, 445, lap_running ? "STOP" : "START LAP");
    if (hit_box(658, 430, 144, 48)) lap_running = !lap_running;
    draw_frosted_card(818, 430, 130, 48, 14, 0xFF141D2B, 0xFF0C121C, 220, COL_CARD_BORDER, 0);
    text_center_c(FONT_BUTTON, 883, 445, "RESET", COL_SILVER);
    if (hit_box(818, 430, 130, 48)) { lap_running = 0; lap_ms = 0; }
}

/* MEDIA VIEW */
static void fmt_mss(uint32_t ms, char *out, size_t n) {
    uint32_t sec = ms / 1000;
    if (sec >= 3600) snprintf(out, n, "%u:%02u:%02u", sec / 3600, (sec / 60) % 60, sec % 60);
    else snprintf(out, n, "%u:%02u", sec / 60, sec % 60);
}

/* Album art (or a placeholder) at x,y size sz with rounded corners, drop shadow and a glass sheen. */
static void draw_album_art(int x, int y, int sz) {
    for (int k = 0; k < 8; k++)
        fill_rounded_pill(x - 6 + k, y + 2 + k * 2, sz + 12 - 2 * k, sz + 8 - 2 * k, 14, 0xFF000000, 10);
    int aw = link_up() ? (int)link_shm->art_w : 0, ah = link_up() ? (int)link_shm->art_h : 0;
    const float r = 8.0f * SS;
    int X = x * SS, Y = y * SS, S = sz * SS;
    for (int yy = 0; yy < S; yy++) {
        for (int xx = 0; xx < S; xx++) {
            float qx = fabsf(xx + 0.5f - S * 0.5f) - (S * 0.5f - r), qy = fabsf(yy + 0.5f - S * 0.5f) - (S * 0.5f - r);
            float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
            float d = sqrtf(ox * ox + oy * oy) - r;
            if (d > 0.5f) continue;
            uint32_t c;
            if (aw > 0) {
                c = 0xFF000000u | link_shm->art[(yy * ah / S) * aw + xx * aw / S];
            } else {
                c = lerp_col(0xFF2B4C9E, 0xFF0D1A3E, (float)(xx + yy) / (2.0f * S));
            }
            blend_px(X + xx, Y + yy, c, d > -0.5f ? (uint8_t)(255 * (0.5f - d)) : 255);
        }
    }
    if (aw <= 0) draw_icon(ICON_DOCK_MUSIC, x + sz * 0.5f, y + sz * 0.5f, COL_WHITE, 160);
    for (int k = 0; k < 5; k++) fill_rounded_pill(x + 1, y + 1, sz - 2, sz * 40 / 100 - k * 4, 7, COL_WHITE, 4);
    stroke_rounded(x + 0.5f, y + 0.5f, sz - 1.0f, sz - 1.0f, 7.5f, 1.0f, COL_WHITE, 40);
}

static void draw_skip15(int icon, float cx, float cy) {
    draw_icon(icon, cx, cy, COL_WHITE, 235);
    text_center_c(FONT_TINY, (int)cx, text_top(FONT_TINY, (int)cy + 1), "15", COL_TXT_PRIMARY);
}

/* Media: iDrive "now playing" - big light title, progress, transport row, cover art on the right */
static void render_media(void) {
    int has = link_up() && media_title[0];
    draw_icon(ICON_BACK, 66, 96, COL_WHITE, 235);
    if (hit_box(34, 64, 64, 64)) current_view = VIEW_HOME;
    draw_icon(ICON_SETTINGS, 962, 96, COL_WHITE, 215);
    if (hit_box(932, 66, 60, 60)) current_view = VIEW_SYSTEM;
    ico_car_top(40, 300, COL_WHITE, 200);

    char album[96];
    album[0] = 0;
    if (has) LINK_TEXT(link_shm->media_album, album);
    const int lx = 124, rx = 606;
    text_clip_x1 = rx; text_fade_w = 56;
    text_draw(FONT_DISPLAY_L, lx, 112, has ? media_title : "Nothing playing");
    text_clip_x1 = rx; text_fade_w = 40;
    text_draw_c(FONT_BODY, lx, 168, has ? media_artist : (link_up() ? "Play music on your phone" : "Connect phone: ApacheOS Link"), COL_TEXT_2);
    if (album[0]) text_draw(FONT_SECONDARY, lx, 216, album);
    text_clip_x1 = 1 << 30; text_fade_w = 0;

    /* Progress */
    uint32_t pos = media_pos_base + (media_playing ? (uint32_t)(frame_ms - media_pos_t0) : 0);
    if (media_dur && pos > media_dur) pos = media_dur;
    float f = (has && media_dur) ? (float)pos / (float)media_dur : 0.0f;
    char t0[16], t1[18];
    fmt_mss(has ? pos : 0, t0, sizeof(t0));
    t1[0] = '-';
    fmt_mss(has && media_dur > pos ? media_dur - pos : 0, t1 + 1, sizeof(t1) - 1);
    text_draw_c(FONT_SECONDARY, lx, 258, t0, COL_TEXT_2);
    text_draw_c(FONT_SECONDARY, rx - text_w(FONT_SECONDARY, t1), 258, t1, COL_TEXT_2);
    const int py = 288, pw = rx - lx;
    fill_rounded_pill(lx, py - 1, pw, 3, 1, COL_WHITE, 52);
    if (f > 0.0f) fill_rounded_pill(lx, py - 1, (int)(pw * f), 3, 1, COL_WHITE, 235);
    draw_circle_f(lx + pw * f, (float)py + 0.5f, 6.0f, COL_WHITE, 255);
    if (has && media_dur && tap_box(lx - 8, py - 22, pw + 16, 44)) {
        float nf = (float)(press_x0 - lx) / (float)pw;
        if (nf < 0) nf = 0;
        if (nf > 1) nf = 1;
        link_cmd("media seek %d", (int)(nf * media_dur) - (int)pos);
    }

    /* Transport row under the progress bar */
    const int cy = 344;
    uint8_t ca = has ? 235 : 110;
    draw_icon(ICON_ADD, 266, cy, COL_WHITE, ca);
    draw_skip15(ICON_REWIND, 332, cy);
    draw_icon(media_playing ? ICON_PAUSE : ICON_PLAY, 400, cy, COL_WHITE, ca);
    draw_skip15(ICON_FORWARD, 468, cy);
    if (has && tap_box(240, cy - 26, 52, 52)) link_cmd("media like");
    if (has && tap_box(306, cy - 26, 52, 52)) link_cmd("media seek -15000");
    if (has && tap_box(370, cy - 30, 60, 60)) link_cmd("media toggle");
    if (has && tap_box(442, cy - 26, 52, 52)) link_cmd("media seek 15000");

    /* Cover art with previous / speed / next beneath it */
    draw_album_art(664, 104, 200);
    draw_icon(ICON_PREV, 704, cy, COL_WHITE, ca);
    char sp[8];
    int spd = link_up() && link_shm->media_speed_x100 > 0 ? link_shm->media_speed_x100 : 100;
    if (spd % 100 == 0) snprintf(sp, sizeof(sp), "%dx", spd / 100);
    else snprintf(sp, sizeof(sp), "%d.%dx", spd / 100, (spd % 100) / 10);
    text_draw_ca(FONT_BUTTON, 764 - text_w(FONT_BUTTON, sp) / 2, text_top(FONT_BUTTON, cy), sp, text_styles[FONT_BUTTON].col, ca);
    draw_icon(ICON_NEXT, 824, cy, COL_WHITE, ca);
    if (has && tap_box(678, cy - 26, 52, 52)) link_cmd("media prev");
    if (has && tap_box(740, cy - 26, 48, 52)) link_cmd("media speed");
    if (has && tap_box(798, cy - 26, 52, 52)) link_cmd("media next");
}

static void render_apps(void) {
    draw_idrive_3d_card(64, 54, 896, 444, 22, 0xFF0D131D, 0xFF080B12, 232, COL_CARD_BORDER, 0);
    text_draw_c(FONT_TITLE_L, 100, 78, "APPLICATIONS", COL_SILVER);
    const char *app_names[6] = {
        openauto_available ? "OpenAuto (AA)" : "Navigation",
        "xDrive Gauges", "Spotify Media", "Vehicle Status", "System Setup", "Cruise Demo"
    };
    const int targets[6] = {VIEW_HOME, VIEW_SPORT, VIEW_MEDIA, VIEW_VEHICLE, VIEW_SYSTEM, -1};
    for (int i = 0; i < 6; i++) {
        int col = i % 3, row = i / 3;
        int ax = 104 + col * 276, ay = 136 + row * 164;
        draw_idrive_3d_card(ax, ay, 248, 140, 18, 0xFF141D2B, 0xFF0C121C, 225, COL_CARD_BORDER, 0);
        text_center(FONT_TITLE_L, ax + 124, ay + 58, app_names[i]);
        if (hit_box(ax, ay, 248, 140)) {
            if (i == 0 && (openauto_available || frame_aa_live)) {
                request_projection(frame_aa_live);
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
/* GPU car stage (logical coords) */
#define CAR_SX 424
#define CAR_SY 66
#define CAR_SW 560
#define CAR_SH 280

static float car_yaw = -38.0f, car_pitch = 13.0f, car_vyaw = 0.0f;
static int car_dragging = 0, car_last_x = 0, car_last_y = 0;
static int car_gpu = -2;
static uint32_t car_bg[CAR_SW * SS * CAR_SH * SS];
static int car_bg_valid = 0;
static int car_settled = 1;
static float car_drawn_yaw = 1e9f, car_drawn_pitch = 1e9f;
static const uint32_t *car_img = NULL;

static void blit_premul(int x, int y, int w, int h, const uint32_t *src) {
    for (int r = 0; r < h; r++) {
        int py = y + r;
        if ((unsigned)py >= (unsigned)cv_h) continue;
        const uint32_t *s = src + (size_t)r * w;
        uint32_t *d = cv + (size_t)py * cv_w;
        for (int c = 0; c < w; c++) {
            int px = x + c;
            if ((unsigned)px >= (unsigned)cv_w) continue;
            uint32_t p = s[c];
            uint32_t a = p >> 24;
            if (!p) continue;
            if (a == 255) { d[px] = p; continue; }
            uint32_t q = d[px], ia = 255 - a;
            uint32_t rr = ((p >> 16) & 0xFF) + (((q >> 16) & 0xFF) * ia + 127) / 255;
            uint32_t gg = ((p >> 8) & 0xFF) + (((q >> 8) & 0xFF) * ia + 127) / 255;
            uint32_t bb = (p & 0xFF) + ((q & 0xFF) * ia + 127) / 255;
            d[px] = 0xFF000000u | (rr > 255 ? 255 : rr) << 16 | (gg > 255 ? 255 : gg) << 8 | (bb > 255 ? 255 : bb);
        }
    }
}

static void update_car_controls(void) {
    int inside = touch_x >= CAR_SX && touch_x < CAR_SX + CAR_SW && touch_y >= CAR_SY && touch_y < CAR_SY + CAR_SH;
    if (touch_down && (car_dragging || (touch_just_pressed && inside))) {
        if (!car_dragging) {
            car_dragging = 1;
            car_vyaw = 0.0f;
        } else {
            float dx = (float)(touch_x - car_last_x);
            car_vyaw = car_vyaw * 0.4f + dx * 0.55f * 0.6f;
            car_yaw += dx * 0.55f;
            car_pitch += (float)(touch_y - car_last_y) * 0.22f;
            if (car_pitch < 3.0f) car_pitch = 3.0f;
            if (car_pitch > 38.0f) car_pitch = 38.0f;
        }
        car_last_x = touch_x;
        car_last_y = touch_y;
        return;
    }
    car_dragging = 0;
    static int bench = -1;
    if (bench < 0) bench = getenv("APACHEOS_CAR_BENCH") != NULL;
    if (bench) car_vyaw = 2.0f;
    car_yaw += car_vyaw;
    car_vyaw *= 0.94f;
    if (fabsf(car_vyaw) < 0.02f) car_vyaw = 0.0f;
    if (car_yaw > 360.0f) car_yaw -= 360.0f;
    if (car_yaw < -360.0f) car_yaw += 360.0f;
}

static void draw_car_stage(void) {
    if (car_gpu == -2) {
        car_gpu = car3d_init(CAR_SW * SS, CAR_SH * SS);
        if (getenv("APACHEOS_CAR_YAW")) car_yaw = (float)atof(getenv("APACHEOS_CAR_YAW"));
        if (getenv("APACHEOS_CAR_PITCH")) car_pitch = (float)atof(getenv("APACHEOS_CAR_PITCH"));
    }
    if (car_gpu != 0) {
        draw_argb_sprite(626, 134, 320, 170, asset_car_320x170);
        return;
    }
    update_car_controls();
    if (!car_img || car_yaw != car_drawn_yaw || car_pitch != car_drawn_pitch) {
        static double car_ms_sum = 0;
        static int car_ms_n = 0;
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        car_img = car3d_render(car_yaw, car_pitch, 0);
        car_settled = 1;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        car_ms_sum += (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
        if (++car_ms_n == 120) {
            fprintf(stderr, "car3d: %s, avg render+readback %.2f ms\n", car3d_renderer(), car_ms_sum / car_ms_n);
            car_ms_sum = 0;
            car_ms_n = 0;
        }
        car_drawn_yaw = car_yaw;
        car_drawn_pitch = car_pitch;
    }
    if (cv == backbuf) {
        for (int r = 0; r < CAR_SH * SS; r++)
            memcpy(&car_bg[r * CAR_SW * SS], &backbuf[(CAR_SY * SS + r) * PW + CAR_SX * SS], CAR_SW * SS * 4);
        car_bg_valid = 1;
    }
    if (car_img) blit_premul(CAR_SX * SS, CAR_SY * SS, CAR_SW * SS, CAR_SH * SS, car_img);
    text_center_c(FONT_TINY, CAR_SX + CAR_SW / 2, CAR_SY + CAR_SH - 26, "DRAG TO ROTATE", COL_SILVER);
}

/* While the car is being turned, redraw only its stage over the cached background. */
static void car_fast_frame(void) {
    update_car_controls();
    int changed = car_yaw != car_drawn_yaw || car_pitch != car_drawn_pitch;
    if (!changed && car_settled) return;
    static uint64_t fps_t0 = 0;
    static int fps_n = 0;
    if (!fps_t0) fps_t0 = mono_ms();
    if (++fps_n == 120) {
        fprintf(stderr, "car3d: drag path %.1f fps\n", 120000.0 / (double)(mono_ms() - fps_t0));
        fps_n = 0;
        fps_t0 = mono_ms();
    }
    static int prof = -1;
    if (prof < 0) prof = getenv("CAR3D_PROFILE") != NULL;
    struct timespec ta, tb, tc, td;
    clock_gettime(CLOCK_MONOTONIC, &ta);
    car_img = car3d_render(car_yaw, car_pitch, changed);
    car_settled = !changed;
    car_drawn_yaw = car_yaw;
    car_drawn_pitch = car_pitch;
    clock_gettime(CLOCK_MONOTONIC, &tb);
    for (int r = 0; r < CAR_SH * SS; r++)
        memcpy(&backbuf[(CAR_SY * SS + r) * PW + CAR_SX * SS], &car_bg[r * CAR_SW * SS], CAR_SW * SS * 4);
    if (car_img) blit_premul(CAR_SX * SS, CAR_SY * SS, CAR_SW * SS, CAR_SH * SS, car_img);
    text_center_c(FONT_TINY, CAR_SX + CAR_SW / 2, CAR_SY + CAR_SH - 26, "DRAG TO ROTATE", COL_SILVER);
    clock_gettime(CLOCK_MONOTONIC, &tc);
    present_fb_region(CAR_SX, CAR_SY, CAR_SX + CAR_SW, CAR_SY + CAR_SH);
    clock_gettime(CLOCK_MONOTONIC, &td);
    if (prof) {
        static double a1, a2, a3;
        static int pn;
#define MS(x, y) (((y).tv_sec - (x).tv_sec) * 1e3 + ((y).tv_nsec - (x).tv_nsec) / 1e6)
        a1 += MS(ta, tb); a2 += MS(tb, tc); a3 += MS(tc, td);
#undef MS
        if (++pn == 60) {
            fprintf(stderr, "car frame: render %.1f ms, composite %.1f ms, present %.1f ms\n", a1 / pn, a2 / pn, a3 / pn);
            a1 = a2 = a3 = 0;
            pn = 0;
        }
    }
}

static void render_vehicle(int bat_pct, int volt_mv, int curr_ma, float temp_c,
                           long uptime_s, unsigned long free_mb, unsigned long total_mb) {
    draw_idrive_3d_card(32, 50, 960, 452, 22, 0xFF0D131D, 0xFF080B12, 228, COL_CARD_BORDER, 0);
    text_draw_c(FONT_BUTTON, 68, 74, "BMW xDRIVE  |  VEHICLE & KERNEL DIAGNOSTICS", COL_SILVER);

    draw_car_stage();
    draw_frosted_card(646, 360, 280, 100, 16, 0xFF121B29, 0xFF0A0F18, 220, COL_CARD_BORDER, 0);
    text_center_c(FONT_BUTTON, 786, 376, "xDRIVE AWD  |  NOMINAL", COL_GREEN);
    char vt[64];
    snprintf(vt, sizeof(vt), "MODE: %s   |   %.1f C", mode_names[ride_mode], temp_c);
    text_center_c(FONT_BUTTON, 786, 410, vt, COL_SILVER);

    char b[128];
    unsigned long used_mb = total_mb > free_mb ? (total_mb - free_mb) : 0;
    snprintf(b, sizeof(b), "BATTERY:  %d%%  |  %d mV  |  %d mA", bat_pct, volt_mv, curr_ma);
    text_draw_c(FONT_TITLE_L, 68, 134, b, COL_GREEN);
    snprintf(b, sizeof(b), "RAM USED: %lu MB / %lu MB", used_mb, total_mb);
    text_draw(FONT_TITLE_L, 68, 184, b);
    snprintf(b, sizeof(b), "KERNEL:   4.4.146+ armv7l  |  %ld s", uptime_s);
    text_draw_c(FONT_BUTTON, 68, 232, b, COL_SILVER);
    snprintf(b, sizeof(b), "DISPLAY:  1024x600 RGBA_8888 (mtkfb)");
    text_draw_c(FONT_BUTTON, 68, 278, b, COL_SILVER);
    snprintf(b, sizeof(b), "INPUTS:   %s  |  %s", touch_fd >= 0 ? "gt9xx Touch" : "No Touch", kpd_fd >= 0 ? "mtk-kpd" : "No Keys");
    text_draw_c(FONT_BUTTON, 68, 324, b, COL_CYAN);
    snprintf(b, sizeof(b), "WIRELESS: Wi-Fi AP + BT Android Auto");
    text_draw_c(FONT_BUTTON, 68, 370, b, COL_SILVER);
    snprintf(b, sizeof(b), "AUDIO:    mt-snd-card (/dev/snd/pcmC0D0p)");
    text_draw_c(FONT_BUTTON, 68, 416, b, COL_AMBER);
}

/* SYSTEM SETTINGS VIEW */
static void render_system(void) {
    draw_idrive_3d_card(32, 50, 960, 452, 22, 0xFF0D131D, 0xFF080B12, 228, COL_CARD_BORDER, 0);
    text_draw_c(FONT_BUTTON, 68, 74, "SYSTEM SETTINGS", COL_SILVER);
    char bbuf[64]; snprintf(bbuf, sizeof(bbuf), "DISPLAY BRIGHTNESS: %d%%", (brightness_level * 100) / 255);
    text_draw(FONT_TITLE_L, 68, 128, bbuf);
    int sx = 68, sy = 166, sw = 888, sh = 42;
    draw_frosted_card(sx, sy, sw, sh, 12, 0xFF141D2B, 0xFF0C121C, 220, COL_CARD_BORDER, 0);
    int fill = ((brightness_level - 20) * (sw - 8)) / (255 - 20); if (fill < 16) fill = 16;
    fill_rounded_pill(sx + 4, sy + 4, fill, sh - 8, 10, COL_BMW_SKY, 230);
    if (drag_box(sx, sy - 12, sw, sh + 24)) write_brightness(20 + ((touch_x - sx) * (255 - 20)) / sw);

    text_draw_c(FONT_BUTTON, 68, 240, "xDRIVE DRIVING MODE", COL_SILVER);
    for (int m = 0; m < 4; m++) {
        int mx = 68 + m * 226, my = 272;
        int active = (ride_mode == m);
        draw_idrive_3d_card(mx, my, 210, 68, 16, 0xFF141D2B, 0xFF0C121C, 220, active ? mode_colors[m] : COL_CARD_BORDER, active ? 1 : 0);
        text_center_c(FONT_TITLE_L, mx + 105, my + 24, mode_names[m], active ? mode_colors[m] : COL_SILVER);
        if (hit_box(mx, my, 210, 68)) ride_mode = m;
    }

    draw_frosted_card(68, 388, 260, 72, 16, 0xFF142238, 0xFF0C1524, 230, COL_BMW_SKY, 1);
    text_center(FONT_TITLE_L, 198, 414, "REBOOT SYSTEM");
#ifndef __APPLE__
    if (hit_box(68, 388, 260, 72)) { sync(); reboot(RB_AUTOBOOT); }
#endif

    draw_frosted_card(352, 388, 260, 72, 16, 0xFF3A1016, 0xFF22090D, 230, COL_M_RED, 1);
    text_center(FONT_TITLE_L, 482, 414, "POWER OFF");
#ifndef __APPLE__
    if (hit_box(352, 388, 260, 72)) { sync(); reboot(RB_POWER_OFF); }
#else
    if (hit_box(352, 388, 260, 72)) { running = 0; }
#endif
}

/* =========================================================================
 * PHONE LINK: status pills, phone & notification views, toast, incoming call
 * ========================================================================= */

static uint32_t avatar_col(const char *s) {
    static const uint32_t pal[6] = {0xFF2563EB, 0xFF7C3AED, 0xFF0891B2, 0xFF059669, 0xFFD97706, 0xFFDB2777};
    unsigned h = 5381;
    for (; s && *s; s++) h = h * 33u + (unsigned char)*s;
    return pal[h % 6];
}

static void draw_avatar(float cx, float cy, float r, const char *name, int st) {
    draw_circle_f(cx, cy, r, avatar_col(name), 255);
    char ini[2] = {'?', 0};
    for (const char *p = name; p && *p; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')) {
            ini[0] = (*p >= 'a' && *p <= 'z') ? (char)(*p - 32) : *p;
            break;
        }
    }
    text_center(st, (int)cx, text_top(st, (int)cy), ini);
}

static void ico_bell(float cx, float cy, uint32_t col, uint8_t a) {
    draw_ring_arc(cx, cy - 1.0f, 5.5f, 1.8f, 180.0f, 180.0f, col, a);
    draw_line_f(cx - 5.5f, cy - 1.0f, cx - 6.5f, cy + 4.0f, 1.8f, col, a);
    draw_line_f(cx + 5.5f, cy - 1.0f, cx + 6.5f, cy + 4.0f, 1.8f, col, a);
    draw_line_f(cx - 7.5f, cy + 4.5f, cx + 7.5f, cy + 4.5f, 1.8f, col, a);
    draw_circle_f(cx, cy + 7.0f, 1.6f, col, a);
}

static void fmt_dur(uint64_t ms, char *out, size_t n) {
    unsigned s = (unsigned)(ms / 1000);
    if (s >= 3600) snprintf(out, n, "%u:%02u:%02u", s / 3600, (s / 60) % 60, s % 60);
    else snprintf(out, n, "%02u:%02u", s / 60, s % 60);
}

static int sorted_notifs(int *idx) {
    int n = 0;
    if (!link_up()) return 0;
    for (int i = 0; i < LINK_MAX_NOTIFS; i++) if (link_shm->notifs[i].active) idx[n++] = i;
    for (int a = 1; a < n; a++) {
        int v = idx[a], b = a - 1;
        while (b >= 0 && link_shm->notifs[idx[b]].time_ms < link_shm->notifs[v].time_ms) { idx[b + 1] = idx[b]; b--; }
        idx[b + 1] = v;
    }
    return n;
}

/* Per-frame sync: media position base, call timer, new-notification toast */
static void link_frame(void) {
    if (!link_up()) {
        media_playing = 0;
        media_title[0] = 0;
        notif_seen_init = 0;
        last_call_state = LINK_CALL_IDLE;
        return;
    }
    char t[96];
    LINK_TEXT(link_shm->media_title, t);
    uint32_t p = link_shm->media_pos_ms;
    int pl = link_shm->media_playing;
    static uint32_t last_raw_pos = 0xFFFFFFFFu;
    if (strcmp(t, media_title) || p != last_raw_pos || pl != media_playing) {
        snprintf(media_title, sizeof(media_title), "%s", t);
        media_pos_base = p;
        last_raw_pos = p;
        media_pos_t0 = frame_ms;
        media_playing = pl;
    }
    LINK_TEXT(link_shm->media_artist, media_artist);
    LINK_TEXT(link_shm->media_app, media_app);
    media_dur = link_shm->media_dur_ms;

    int cs = link_shm->call_state;
    if (cs == LINK_CALL_ACTIVE && last_call_state != LINK_CALL_ACTIVE) call_t0 = frame_ms;
    last_call_state = cs;

    int idx[LINK_MAX_NOTIFS];
    int n = sorted_notifs(idx);
    uint64_t newest = n ? link_shm->notifs[idx[0]].time_ms : 0;
    if (!notif_seen_init) { notif_seen_ms = newest; notif_seen_init = 1; return; }
    if (n && newest > notif_seen_ms) {
        const link_notif_t *nt = &link_shm->notifs[idx[0]];
        notif_seen_ms = newest;
        LINK_TEXT(nt->app, toast_app);
        LINK_TEXT(nt->title, toast_title);
        LINK_TEXT(nt->text, toast_text);
        toast_start = frame_ms;
        toast_until = frame_ms + 6000;
    }
}

/* Active call: green handset, caller and timer in the status row, centred under the handle */
static void draw_link_status(void) {
    char name[64], d[16], s[96];
    if (!link_up() || (link_shm->call_state != LINK_CALL_ACTIVE && link_shm->call_state != LINK_CALL_DIALING)) return;
    LINK_TEXT(link_shm->call_name, name);
    if (link_shm->call_state == LINK_CALL_ACTIVE) fmt_dur(frame_ms - call_t0, d, sizeof(d));
    else snprintf(d, sizeof(d), "calling");
    snprintf(s, sizeof(s), "%s  %s", name[0] ? name : "Call", d);
    int cw = text_w(FONT_STATUS, s) + 18;
    int cx = W / 2 - cw / 2;
    st_phone(cx + 4.0f, STATUS_CY, STATUS_LAMP_COL, 255);
    text_draw(FONT_STATUS, cx + 18, text_top(FONT_STATUS, STATUS_CY), s);
    if (hit_box(cx - 8, 0, cw + 16, 38)) current_view = VIEW_PHONE;
}

static void draw_not_linked(int cx, int cy) {
    text_center(FONT_HEADLINE, cx, cy - 30, "Phone not connected");
    text_center_c(FONT_BUTTON, cx, cy + 6, "Join the ApacheOS Wi-Fi and open ApacheOS Link", COL_TXT_SECONDARY);
}

/* Telephone: iDrive layout - phone + menu on the left, the selected list on the right */
enum { TAB_CALLS, TAB_FAVS, TAB_CONTACTS, TAB_DIAL };
static int phone_tab = TAB_CALLS, calls_missed_only = 0;
static float phone_scroll[4];
static char dial_buf[32];

static void draw_phone_glyph(int x, int y) {
    for (int k = 0; k < 6; k++) fill_rounded_pill(x - 3 + k, y + 3 + k, 50 - 2 * k, 86 - 2 * k, 12, 0xFF000000, 12);
    fill_rounded_grad(x, y, 44, 82, 9, 0xFF6F93E8, 0xFF1A2C63, 255);
    fill_rounded_grad(x + 3, y + 3, 38, 76, 7, 0xFF4F78D4, 0xFF0E1B42, 255);
    for (int k = 0; k < 4; k++) fill_rounded_pill(x + 4, y + 4, 36, 30 - k * 6, 6, COL_WHITE, 9);
    stroke_rounded(x + 0.5f, y + 0.5f, 43.0f, 81.0f, 8.5f, 1.0f, COL_WHITE, 70);
}

/* One list row: icon or avatar, two lines of text, optional right-hand detail. Returns 1 on tap. */
static int phone_row(int y, int icon, uint32_t icol, const char *avatar, const char *l1, const char *l2, const char *right,
                     int card) {
    if (icon >= 0) draw_icon(icon, 432, y + 22, icol, 235);
    else if (avatar) draw_avatar(434.0f, y + 26.0f, 17.0f, avatar, FONT_LABEL);
    text_clip_x1 = right ? 780 : 900; text_fade_w = 28;
    text_draw(FONT_BODY, 462, y + 6, l1);
    if (l2 && l2[0]) text_draw(FONT_SECONDARY, 462, y + 32, l2);
    text_clip_x1 = 1 << 30; text_fade_w = 0;
    if (right) text_draw_c(FONT_SECONDARY, (card ? 918 : 966) - text_w(FONT_SECONDARY, right), y + 10, right, COL_TEXT_2);
    if (card) {
        liquid_glass(934, y + 6, 40, 40, 10, 0);
        draw_icon(ICON_CARD, 954, y + 26, COL_WHITE, 220);
    }
    return 0;
}

static void phone_list_scroll(int tab, int n, int rh, int y0, int y1) {
    float mx = (float)(n * rh - (y1 - y0));
    if (mx < 0) mx = 0;
    if (touch_down && prev_touch_down && press_moved && press_x0 >= 400 && press_y0 >= y0 && press_y0 < y1)
        phone_scroll[tab] -= (float)(touch_y - prev_touch_y);
    if (phone_scroll[tab] < 0) phone_scroll[tab] = 0;
    if (phone_scroll[tab] > mx) phone_scroll[tab] = mx;
}

static int phone_row_tap(int y, int y0, int y1, int x1) {
    return press_y0 >= y0 && press_y0 < y1 && tap_box(400, y, x1 - 400, 56);
}

static void render_phone(void) {
    draw_icon(ICON_BACK, 66, 96, COL_WHITE, 235);
    if (hit_box(34, 64, 64, 64)) current_view = VIEW_HOME;
    draw_icon(ICON_SETTINGS, 962, 96, COL_WHITE, 215);
    if (hit_box(932, 66, 60, 60)) current_view = VIEW_SYSTEM;
    ico_car_top(40, 300, COL_WHITE, 200);

    int up = link_up();
    draw_phone_glyph(124, 72);
    text_draw_c(FONT_TITLE, 186, 86, "My Phone", up ? COL_SEL : COL_TXT_SECONDARY);
    if (up) {
        int lvl = link_shm->signal_level;
        draw_icon(ICON_SIGNAL, 196, 124, COL_WHITE, lvl < 0 ? 90 : (uint8_t)(120 + lvl * 33));
        int b = link_shm->battery_pct;
        ico_battery_h(212, 119, b < 0 ? 0 : b, b >= 0 && b <= 20 ? COL_MISSED : 0xFF3DDC84, 255);
    } else {
        text_draw(FONT_SECONDARY, 186, 112, "Not connected");
    }

    static const char *menu[4] = {"Calls", "Favourites", "Contacts", "Dial"};
    static const int micon[4] = {ICON_CALLS, ICON_FAV, ICON_CONTACTS, ICON_DIAL};
    if (sel_contact >= 0) { phone_tab = TAB_CONTACTS; }
    for (int i = 0; i < 4; i++) {
        int my = 212 + i * 48;
        uint32_t c = phone_tab == i ? COL_SEL : COL_WHITE;
        draw_icon(micon[i], 138, my, c, 240);
        text_draw_c(FONT_BODY, 162, text_top(FONT_BODY, my), menu[i], c);
        if (tap_box(116, my - 22, 220, 44)) { phone_tab = i; sel_contact = -1; }
    }

    if (!up) { draw_not_linked(700, 280); return; }
    const int ly0 = 128, ly1 = 504, rh = 60;

    if (phone_tab == TAB_CALLS) {
        /* All / Missed filter pills */
        liquid_glass(512, 78, 108, 34, 17, !calls_missed_only);
        draw_icon(ICON_CALLS, 540, 95, calls_missed_only ? COL_WHITE : COL_SEL, 235);
        text_draw_c(FONT_LABEL, 556, text_top(FONT_LABEL, 95), "All", calls_missed_only ? COL_TXT_PRIMARY : COL_SEL);
        if (calls_missed_only) liquid_glass(636, 78, 124, 34, 17, 1);
        draw_icon(ICON_CALL_MISSED, 662, 95, calls_missed_only ? COL_SEL : COL_MISSED, 235);
        text_draw_c(FONT_LABEL, 678, text_top(FONT_LABEL, 95), "Missed", calls_missed_only ? COL_SEL : COL_TXT_PRIMARY);
        if (tap_box(512, 70, 108, 50)) { calls_missed_only = 0; phone_scroll[TAB_CALLS] = 0; }
        if (tap_box(636, 70, 124, 50)) { calls_missed_only = 1; phone_scroll[TAB_CALLS] = 0; }

        int idx[LINK_MAX_CALLS], n = 0;
        for (uint32_t i = 0; i < link_shm->call_count && i < LINK_MAX_CALLS; i++)
            if (!calls_missed_only || link_shm->calls[i].kind == LINK_CALL_MISSED) idx[n++] = (int)i;
        if (n == 0) {
            text_draw_c(FONT_BODY, 462, 160, calls_missed_only ? "No missed calls" : "No recent calls", COL_TXT_SECONDARY);
            text_draw(FONT_SECONDARY, 462, 194, "Allow call log access in ApacheOS Link to see calls here");
            return;
        }
        phone_list_scroll(TAB_CALLS, n, rh, ly0, ly1);
        clip_y0 = ly0 * SS; clip_y1 = ly1 * SS;
        for (int k = 0; k < n; k++) {
            int y = ly0 + k * rh - (int)phone_scroll[TAB_CALLS];
            if (y + rh < ly0 || y > ly1) continue;
            const link_calllog_t *c = &link_shm->calls[idx[k]];
            char name[48], num[24], lbl[24], when[24];
            LINK_TEXT(c->name, name);
            LINK_TEXT(c->number, num);
            LINK_TEXT(c->kind_label, lbl);
            LINK_TEXT(c->when, when);
            int ic = c->kind == LINK_CALL_MISSED ? ICON_CALL_MISSED : c->kind == LINK_CALL_OUT ? ICON_CALL_OUT : ICON_CALL_IN;
            phone_row(y, ic, c->kind == LINK_CALL_MISSED ? COL_MISSED : COL_WHITE, NULL, name[0] ? name : (num[0] ? num : "Unknown"),
                      lbl, when, 1);
            if (num[0] && press_y0 >= ly0 && press_y0 < ly1 && tap_box(926, y, 56, 56)) {
                snprintf(dial_buf, sizeof(dial_buf), "%s", num);
                phone_tab = TAB_DIAL;
            } else if (num[0] && phone_row_tap(y, ly0, ly1, 924)) {
                link_cmd("dial %s", num);
            }
        }
        clip_y0 = 0; clip_y1 = PH;
    } else if (phone_tab == TAB_FAVS || phone_tab == TAB_CONTACTS) {
        int favs = phone_tab == TAB_FAVS;
        int n = 0, total = (int)link_shm->contact_count;
        static int idx[LINK_MAX_CONTACTS];
        for (int i = 0; i < total && i < LINK_MAX_CONTACTS; i++)
            if (!favs || link_shm->contacts[i].fav) idx[n++] = i;
        char hdr[48];
        snprintf(hdr, sizeof(hdr), favs ? "%d favourites" : "%d contacts", n);
        text_draw(FONT_SECONDARY, 462, 88, hdr);
        if (n == 0) {
            text_draw_c(FONT_BODY, 462, 160, favs ? "No favourites" : "No contacts", COL_TXT_SECONDARY);
            if (favs) text_draw(FONT_SECONDARY, 462, 194, "Star contacts on your phone to see them here");
            return;
        }
        if (!favs && sel_contact >= 0 && sel_contact < total) {
            phone_scroll[TAB_CONTACTS] = (float)(sel_contact * rh);
        }
        phone_list_scroll(phone_tab, n, rh, ly0, ly1);
        clip_y0 = ly0 * SS; clip_y1 = ly1 * SS;
        int first = (int)phone_scroll[phone_tab] / rh;
        for (int k = first; k < n && k < first + 9; k++) {
            int y = ly0 + k * rh - (int)phone_scroll[phone_tab];
            const link_contact_t *c = &link_shm->contacts[idx[k]];
            char name[48], num[24];
            LINK_TEXT(c->name, name);
            LINK_TEXT(c->number, num);
            if (!favs && idx[k] == sel_contact) fill_rounded_pill(404, y + 2, 584, rh - 4, 12, COL_BMW_SKY, 60);
            phone_row(y, -1, 0, name, name, num, NULL, 0);
            if (c->fav && !favs) draw_icon(ICON_FAV, 966, y + 26, COL_SEL, 200);
            if (phone_row_tap(y, ly0, ly1, 1000)) link_cmd("dial %s", num);
        }
        clip_y0 = 0; clip_y1 = PH;
        if (touch_down && press_moved) sel_contact = -1;
    } else {
        /* Dial pad */
        size_t dl = strlen(dial_buf);
        int tw = text_w(FONT_DISPLAY, dial_buf);
        if (dl) text_draw(FONT_DISPLAY, 700 - tw / 2, 84, dial_buf);
        else text_draw_c(FONT_BODY, 700 - text_w(FONT_BODY, "Enter a number") / 2, 94, "Enter a number", COL_TXT_SECONDARY);
        static const char *keys[12] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "0", "#"};
        for (int k = 0; k < 12; k++) {
            int kx = 610 + (k % 3) * 90, ky = 176 + (k / 3) * 62;
            liquid_glass(kx - 36, ky - 26, 72, 52, 26, 0);
            text_draw(FONT_HEADLINE_L, kx - text_w(FONT_HEADLINE_L, keys[k]) / 2, text_top(FONT_HEADLINE_L, ky), keys[k]);
            if (tap_box(kx - 40, ky - 30, 80, 60) && dl < sizeof(dial_buf) - 1) { dial_buf[dl++] = keys[k][0]; dial_buf[dl] = 0; }
        }
        fill_rounded_grad(664, 430, 72, 56, 28, 0xFF34D36A, 0xFF138A3E, 255);
        for (int k = 0; k < 4; k++) fill_rounded_pill(665, 431, 70, 24 - k * 5, 27, COL_WHITE, 8);
        draw_icon(ICON_CALL, 700, 458, COL_WHITE, 255);
        if (dl && tap_box(660, 426, 80, 64)) link_cmd("dial %s", dial_buf);
        draw_icon(ICON_BACKSPACE, 790, 458, COL_WHITE, dl ? 220 : 90);
        if (dl && tap_box(760, 430, 60, 56)) dial_buf[--dl] = 0;
    }
}

static void render_notifs(void) {
    draw_idrive_3d_card(32, 50, 960, 452, 22, 0xFF0D131D, 0xFF080B12, 228, COL_CARD_BORDER, 0);
    text_draw_c(FONT_BUTTON, 68, 74, "NOTIFICATIONS", COL_SILVER);
    if (!link_up()) { draw_not_linked(512, 280); return; }

    int idx[LINK_MAX_NOTIFS];
    int n = sorted_notifs(idx);
    if (n == 0) {
        ico_bell(512, 240, COL_TEXT_3, 200);
        text_center_c(FONT_TITLE_L, 512, 268, "No notifications", COL_TXT_SECONDARY);
        return;
    }
    draw_frosted_card(808, 62, 152, 38, 19, 0xFF141D2B, 0xFF0C121C, 220, COL_CARD_BORDER, 0);
    text_center(FONT_BUTTON, 884, text_top(FONT_BUTTON, 81), "CLEAR ALL");
    if (hit_box(808, 58, 152, 46)) {
        for (int i = 0; i < n; i++) link_cmd("dismiss %s", link_shm->notifs[idx[i]].key);
    }

    const int lx = 56, ly = 112, lw = 912, lh = 376, rh = 76;
    int max_scroll = n * rh - lh;
    if (max_scroll < 0) max_scroll = 0;
    if (touch_down && prev_touch_down && press_y0 >= ly && press_y0 <= ly + lh)
        notif_scroll -= touch_y - prev_touch_y;
    if (notif_scroll < 0) notif_scroll = 0;
    if (notif_scroll > max_scroll) notif_scroll = max_scroll;

    long long now_epoch = (long long)time(NULL) * 1000;
    for (int k = notif_scroll / rh; k < n; k++) {
        int y = ly + k * rh - notif_scroll;
        if (y < ly - 1) continue;
        if (y + rh > ly + lh + 1) break;
        const link_notif_t *nt = &link_shm->notifs[idx[k]];
        char app[40], title[96], text[160], meta[80];
        LINK_TEXT(nt->app, app);
        LINK_TEXT(nt->title, title);
        LINK_TEXT(nt->text, text);
        long long ago = (now_epoch - (long long)nt->time_ms) / 60000;
        if (ago < 0 || ago > 7 * 24 * 60) snprintf(meta, sizeof(meta), "%s", app);
        else if (ago < 1) snprintf(meta, sizeof(meta), "%s  -  now", app);
        else if (ago < 60) snprintf(meta, sizeof(meta), "%s  -  %lldm", app, ago);
        else if (ago < 1440) snprintf(meta, sizeof(meta), "%s  -  %lldh", app, ago / 60);
        else snprintf(meta, sizeof(meta), "%s  -  %lldd", app, ago / 1440);

        fill_rounded_grad(lx, y, lw, rh - 8, 14, 0xFF18233A, 0xFF111A2C, 235);
        stroke_rounded(lx + 0.5f, y + 0.5f, lw - 1.0f, rh - 9.0f, 13.5f, 1.0f, COL_WHITE, 18);
        draw_avatar(lx + 34.0f, y + (rh - 8) * 0.5f, 20.0f, app, FONT_TITLE);
        text_clip_x1 = lx + lw - 70; text_fade_w = 40;
        text_draw_c(FONT_CAPTION, lx + 68, y + 6, meta, COL_BMW_GLOW);
        text_draw(FONT_TITLE, lx + 68, y + 22, title[0] ? title : app);
        text_draw_c(FONT_SECONDARY, lx + 68, y + 44, text, COL_TEXT_2);
        text_clip_x1 = 1 << 30; text_fade_w = 0;

        float bx = lx + lw - 34.0f, by = y + (rh - 8) * 0.5f;
        draw_circle_f(bx, by, 16.0f, 0xFF26324D, 255);
        draw_line_f(bx - 5, by - 5, bx + 5, by + 5, 2.0f, COL_WHITE, 220);
        draw_line_f(bx + 5, by - 5, bx - 5, by + 5, 2.0f, COL_WHITE, 220);
        if (tap_box((int)bx - 26, (int)by - 26, 52, 52)) link_cmd("dismiss %s", nt->key);
    }
}

static int toast_visible(void) { return toast_until > frame_ms; }

static void draw_toast(void) {
    float t = ease_out_quart((float)(frame_ms - toast_start) / 420.0f);
    float out = (float)(toast_until - frame_ms) / 320.0f;
    if (out < 1.0f) t = ease_out_quart(out < 0.0f ? 0.0f : out);
    int y = 48 - (int)((1.0f - t) * 30.0f);
    uint8_t a = (uint8_t)(t * 245.0f);
    draw_idrive_3d_card(262, y, 500, 76, 18, 0xFF15213A, 0xFF0C1426, a, COL_BMW_SKY, 1);
    draw_avatar(300.0f, y + 38.0f, 20.0f, toast_app, FONT_TITLE);
    text_clip_x1 = 744; text_fade_w = 30;
    text_draw_ca(FONT_CAPTION, 334, y + 8, toast_app, COL_BMW_GLOW, a);
    text_draw_ca(FONT_TITLE, 334, y + 24, toast_title[0] ? toast_title : toast_app, text_styles[FONT_TITLE].col, a);
    text_draw_ca(FONT_SECONDARY, 334, y + 46, toast_text, COL_TEXT_2, a);
    text_clip_x1 = 1 << 30; text_fade_w = 0;
}

static int call_ringing(void) { return link_up() && link_shm->call_state == LINK_CALL_RINGING; }

#define CALL_BTN_Y 410
static void incoming_call_hits(void) {
    if (hit_box(400 - 56, CALL_BTN_Y - 56, 112, 112)) link_cmd("hangup");
    if (hit_box(624 - 56, CALL_BTN_Y - 56, 112, 112)) link_cmd("answer");
}

static void draw_incoming_call(void) {
    char name[64], num[32];
    LINK_TEXT(link_shm->call_name, name);
    LINK_TEXT(link_shm->call_number, num);
    fill_rect_alpha(0, 0, W, H, 0xFF05070F, 175);
    draw_idrive_3d_card(262, 100, 500, 400, 26, 0xFF14213A, 0xFF0B1324, 242, COL_GREEN, 1);
    text_center_c(FONT_BUTTON, 512, 126, "INCOMING CALL", COL_GREEN);
    float pulse = 0.5f + 0.5f * sinf(anim_phase * 5.0f);
    draw_ring_arc(512.0f, 214.0f, 54.0f + 8.0f * pulse, 2.0f, 0, 360, COL_GREEN, (uint8_t)(160 * (1.0f - pulse)));
    draw_avatar(512.0f, 214.0f, 46.0f, name[0] ? name : num, FONT_DISPLAY);
    text_clip_x1 = 740; text_fade_w = 20;
    text_center(FONT_HEADLINE_L, 512, 280, name[0] ? name : "Unknown caller");
    text_clip_x1 = 1 << 30; text_fade_w = 0;
    if (num[0] && strcmp(num, name)) text_center_c(FONT_BUTTON, 512, 318, num, COL_TXT_SECONDARY);

    draw_circle_f(400.0f, (float)CALL_BTN_Y, 36.0f, COL_M_RED, 255);
    ico_phone(400.0f, (float)CALL_BTN_Y, COL_WHITE, 255);
    text_center_c(FONT_SECONDARY, 400, CALL_BTN_Y + 44, "Decline", COL_TEXT_2);
    draw_circle_f(624.0f, (float)CALL_BTN_Y, 36.0f, 0xFF16A34A, 255);
    ico_phone(624.0f, (float)CALL_BTN_Y, COL_WHITE, 255);
    text_center_c(FONT_SECONDARY, 624, CALL_BTN_Y + 44, "Answer", COL_TEXT_2);
}

/* =========================================================================
 * Animation: screen changes run on two snapshots (old and new screen) composited with an ease-out
 * glide and cross-fade, never full redraws; the touch ripple and the notification toast are
 * overlays drawn over a saved clean copy of their area, so they animate at display rate on top of
 * whatever path drew the frame.
 * ========================================================================= */
static uint32_t snap_old[PW * PH], snap_new[PW * PH], ov_base[PW * PH];
static int trans_active = 0, trans_dir = 1, trans_fade_only = 0, trans_dock_live = 0;
static uint64_t trans_t0 = 0;
#define TRANS_MS 360


static inline uint32_t mix256(uint32_t a, uint32_t b, uint32_t t) {
    uint32_t it = 256 - t;
    uint32_t rb = (((a & 0xFF00FFu) * it + (b & 0xFF00FFu) * t) >> 8) & 0xFF00FFu;
    uint32_t g = (((a & 0x00FF00u) * it + (b & 0x00FF00u) * t) >> 8) & 0x00FF00u;
    return 0xFF000000u | rb | g;
}

typedef struct { int y0, off_old, off_new; uint32_t t; } comp_job;
static void compose_slice(int i0, int i1, void *ctx) {
    const comp_job *c = (const comp_job *)ctx;
    int off_old = c->off_old, off_new = c->off_new;
    uint32_t t = c->t;
    for (int y = c->y0 + i0; y < c->y0 + i1; y++) {
        const uint32_t *o = &snap_old[y * PW], *n = &snap_new[y * PW];
        uint32_t *d = &backbuf[y * PW];
        for (int x = 0; x < PW; x++) {
            int ox = x - off_old, nx = x - off_new;
            if (ox < 0) ox = 0; else if (ox >= PW) ox = PW - 1;
            if (nx < 0) nx = 0; else if (nx >= PW) nx = PW - 1;
            d[x] = mix256(o[ox], n[nx], t);
        }
    }
}
static void compose_rows(int y0, int y1, int off_old, int off_new, uint32_t t) {
    comp_job c = {y0, off_old, off_new, t};
    par_for(y1 - y0, compose_slice, &c);
}

/* p: linear progress 0..1. Content glides in from the side it belongs to while the old screen
 * drifts the other way and fades; status bar cross-fades in place; the dock stays live. */
static void warp_compose(float p);
static int trans_kind;
static void trans_compose(float p) {
    if (trans_kind == 1) { warp_compose(p); return; }
    float e = ease_out_quart(p);
    float fade = ease_out_quart(p * 1.15f);
    uint32_t t = (uint32_t)(fade * 256.0f);
    int on = trans_fade_only ? 0 : (int)lroundf((1.0f - e) * 64.0f * SS) * trans_dir;
    int oo = trans_fade_only ? 0 : -(int)lroundf(e * 24.0f * SS) * trans_dir;
    int content_end = trans_dock_live ? 512 * SS : PH;
    compose_rows(0, 44 * SS, 0, 0, t);
    compose_rows(44 * SS, content_end, oo, on, t);
    if (trans_dock_live) dock_paint();
}

/* ---- Warp transition (iDrive X full-screen map / charging): the old screen smears into
 * horizontal light streaks under a blue bloom that sweeps across, and the new screen resolves
 * out of the blue wash, blurred first and then sharp. ---- */
static int trans_kind = 0, trans_ms = TRANS_MS;
#define WARP_MS 780
static float smooth01(float a, float b, float x) {
    float t = (x - a) / (b - a);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return t * t * (3.0f - 2.0f * t);
}

static void blur_row(const uint32_t *src, uint32_t *dst, int n, int r, uint32_t *sr, uint32_t *sg, uint32_t *sb) {
    if (r < 1) { memcpy(dst, src, (size_t)n * 4); return; }
    sr[0] = sg[0] = sb[0] = 0;
    for (int x = 0; x < n; x++) {
        uint32_t c = src[x];
        sr[x + 1] = sr[x] + ((c >> 16) & 255);
        sg[x + 1] = sg[x] + ((c >> 8) & 255);
        sb[x + 1] = sb[x] + (c & 255);
    }
    /* sums stay under 2^20, so a 12-bit reciprocal keeps the product within 32 bits */
    const uint32_t inv_in = 4096u / (uint32_t)(2 * r + 1);
    for (int x = 0; x < n; x++) {
        int a = x - r, b = x + r + 1;
        uint32_t inv = inv_in;
        if (a < 0 || b > n) {
            if (a < 0) a = 0;
            if (b > n) b = n;
            inv = 4096u / (uint32_t)(b - a);
        }
        uint32_t R = ((sr[b] - sr[a]) * inv) >> 12, G = ((sg[b] - sg[a]) * inv) >> 12, B = ((sb[b] - sb[a]) * inv) >> 12;
        dst[x] = 0xFF000000u | (R << 16) | (G << 8) | B;
    }
}

typedef struct { float p; const uint16_t *light; } warp_ctx;
static void warp_slice(int i0, int i1, void *vctx) {
    const warp_ctx *c = (const warp_ctx *)vctx;
    float p = c->p;
    float eo = smooth01(0.0f, 0.55f, p), ei = smooth01(0.30f, 1.0f, p);
    int ro = (int)(eo * 46.0f * SS), rn = (int)((1.0f - ei) * 60.0f * SS);
    uint32_t t = (uint32_t)(smooth01(0.26f, 0.72f, p) * 256.0f);
    uint32_t tint = (uint32_t)((1.0f - ei) * 0.62f * 256.0f);
    uint32_t *buf = malloc(sizeof(uint32_t) * (size_t)(PW * 2 + (PW + 1) * 3));
    if (!buf) return;
    uint32_t *A = buf, *B = buf + PW, *sr = buf + 2 * PW, *sg = sr + PW + 1, *sb = sg + PW + 1;
    /* While every visible layer is smeared, adjacent scanlines are indistinguishable: compute one
     * row in two and copy it down (halves the cost in the middle of the warp). */
    int pair = (t >= 256 || ro >= 4 * SS) && (t == 0 || rn >= 4 * SS);
    for (int y = i0; y < i1; y += pair ? 2 : 1) {
        if (t < 256) blur_row(&snap_old[y * PW], A, PW, ro, sr, sg, sb);
        if (t > 0) blur_row(&snap_new[y * PW], B, PW, rn, sr, sg, sb);
        /* streaks: each scanline gets its own brightness so the light reads as horizontal rays */
        uint32_t h = (uint32_t)(y / SS) * 2654435761u;
        uint32_t rowk = 184 + (((h >> 16) & 255) * 128 >> 8); /* 0.72..1.22 in 1/256 */
        uint32_t *d = &backbuf[y * PW];
        for (int x = 0; x < PW; x++) {
            uint32_t m;
            if (t == 0) m = A[x];
            else {
                uint32_t n = tint ? mix256(B[x], 0xFF0E3A8C, tint) : B[x];
                m = t >= 256 ? n : mix256(A[x], n, t);
            }
            uint32_t L = (c->light[x] * rowk) >> 8;
            if (L > 256) L = 256;
            if (L) {
                /* screen-blend a cyan-blue light: c += (255 - c) * L * k */
                uint32_t r = (m >> 16) & 255, g = (m >> 8) & 255, b = m & 255;
                r += ((255 - r) * L * 108) >> 16;
                g += ((255 - g) * L * 184) >> 16;
                b += ((255 - b) * L * 246) >> 16;
                m = 0xFF000000u | (r << 16) | (g << 8) | b;
            }
            d[x] = m;
        }
        if (pair && y + 1 < i1) memcpy(&backbuf[(y + 1) * PW], d, (size_t)PW * 4);
    }
    free(buf);
}

static void warp_compose(float p) {
    static uint16_t light[PW];
    float bump = sinf(3.14159265f * smooth01(0.0f, 0.92f, p));
    float front = -0.45f + 1.9f * smooth01(0.0f, 0.82f, p);
    for (int x = 0; x < PW; x++) {
        float fx = (float)x / (float)PW;
        if (trans_dir < 0) fx = 1.0f - fx;
        float d = (fx - front) / 0.30f;
        float l = bump * (0.32f + 0.95f * expf(-d * d));
        light[x] = (uint16_t)((l > 1.0f ? 1.0f : l) * 256.0f);
    }
    warp_ctx c = {p, light};
    par_for(PH, warp_slice, &c);
}

/* ---- Charging screen: flowing blue liquid, "CHARGING" label, big rolling percentage ---- */
static int chg_prev_view = VIEW_HOME, chg_from = 0, chg_press_ok = 0;
static int drawn_view = -1, drawn_full = 0;
static uint64_t chg_t0 = 0;
static int g_bat_pct = 0, g_charging = 0, g_fast = 0;
static void open_charging(void) {
    if (current_view == VIEW_CHARGING) return;
    chg_prev_view = current_view;
    current_view = VIEW_CHARGING;
    chg_press_ok = 0;
    chg_t0 = frame_ms + WARP_MS; /* the reveal starts once the warp has landed */
    chg_from = g_bat_pct > 40 ? g_bat_pct - 37 : 0;
}

static void liquid_rows(int i0, int i1, void *ctx) {
    float tm = *(const float *)ctx;
    for (int gy = i0; gy < i1; gy++) {
        float v = (float)gy / (LQ_H - 1);
        for (int gx = 0; gx < LQ_W; gx++) {
            float u = (float)gx / (LQ_W - 1) * 1.7f;
            lq[gy * LQ_W + gx] = liquid_col(u, v, tm, u / 1.7f - 0.5f, v - 0.5f);
        }
    }
}
static void liquid_cells(float tm) { par_for(LQ_H, liquid_rows, &tm); }

static void draw_big_number_raw(const char *num, int x, int y, float smear, uint8_t a) {
    int nw = text_w(FONT_HERO, num);
    for (int k = 1; k <= 2; k++) {
        text_draw_ca(FONT_HERO, x - 2 * k, y, num, 0xFF9FD0FF, (uint8_t)(a * 0.12f));
        text_draw_ca(FONT_HERO, x + 2 * k, y, num, 0xFF9FD0FF, (uint8_t)(a * 0.12f));
    }
    if (smear > 1.0f) {
        for (int k = -2; k <= 2; k++) {
            if (!k) continue;
            text_draw_ca(FONT_HERO, x, y + (int)(k * smear / 2.0f), num, text_styles[FONT_HERO].col, (uint8_t)(a * 0.2f));
        }
        text_draw_ca(FONT_HERO, x, y, num, text_styles[FONT_HERO].col, (uint8_t)(a * 0.6f));
    } else {
        text_draw_ca(FONT_HERO, x, y, num, text_styles[FONT_HERO].col, a);
    }
    text_draw_ca(FONT_DISPLAY_L, x + nw + 12, y + 70, "%", COL_TEXT_2, a);
}

/* The glowing number is baked (on black and on white, for exact alpha) into a cached layer and
 * only re-baked while it counts or fades; afterwards each frame just composites it. */
#define NUM_LW 640
#define NUM_LH 220
static uint32_t num_layer[NUM_LW * SS * NUM_LH * SS], num_b[NUM_LW * SS * NUM_LH * SS], num_w[NUM_LW * SS * NUM_LH * SS];
static char num_key[48];

static void draw_big_number(const char *num, int cx, int y, float smear, uint8_t a) {
    int nw = text_w(FONT_HERO, num), pw = text_w(FONT_DISPLAY_L, "%");
    int x = cx - (nw + 12 + pw) / 2, lx = cx - NUM_LW / 2, ly = y - 40;
    char key[48];
    snprintf(key, sizeof(key), "%s|%d|%d|%d", num, (int)smear, a, y);
    int bw = NUM_LW * SS, bh = NUM_LH * SS, n = bw * bh;
    if (strcmp(key, num_key)) {
        snprintf(num_key, sizeof(num_key), "%s", key);
        uint32_t *save = cv;
        int sw = cv_w, sh = cv_h, c0 = clip_y0, c1 = clip_y1;
        for (int pass = 0; pass < 2; pass++) {
            uint32_t *buf = pass ? num_w : num_b, fill = pass ? 0xFFFFFFFFu : 0xFF000000u;
            for (int k = 0; k < n; k++) buf[k] = fill;
            set_canvas(buf, bw, bh);
            clip_y0 = 0; clip_y1 = bh;
            draw_big_number_raw(num, x - lx, y - ly, smear, a);
        }
        set_canvas(save, sw, sh);
        clip_y0 = c0; clip_y1 = c1;
        for (int k = 0; k < n; k++) {
            uint32_t b = num_b[k], w = num_w[k];
            int d = (int)(((w >> 16) & 255) - ((b >> 16) & 255)) + (int)(((w >> 8) & 255) - ((b >> 8) & 255)) + (int)((w & 255) - (b & 255));
            int al = 255 - d / 3;
            if (al < 0) al = 0; else if (al > 255) al = 255;
            num_layer[k] = ((uint32_t)al << 24) | (b & 0xFFFFFFu);
        }
    }
    for (int r = 0; r < bh; r++) {
        int sy = ly * SS + r;
        if (sy < 0 || sy >= PH) continue;
        const uint32_t *src = &num_layer[r * bw];
        uint32_t *dst = &backbuf[sy * PW + lx * SS];
        for (int c = 0; c < bw; c++) {
            uint32_t px = src[c], al = px >> 24;
            if (al) dst[c] = al == 255 ? (px | 0xFF000000u) : (premul_over(px, dst[c]) | 0xFF000000u);
        }
    }
}

static void render_charging(void) {
    float tm = ((float)frame_ms - (float)chg_t0) / 1000.0f;
    liquid_cells(tm + 40.0f);
    lq_expand_t ex = { lq, LQ_W, backbuf, PW };
    par_for(PH, liquid_expand, &ex);

    float la = smooth01(0.05f, 0.6f, tm);
    if (la > 0.0f) {
        const char *w1 = g_charging ? (g_fast ? "FAST" : "") : "BATTERY";
        const char *w2 = g_charging ? "CHARGING" : "";
        int a = text_w(FONT_TITLE, w1), b = text_w(FONT_TITLE, w2);
        int gap = (w1[0] && w2[0]) ? 6 : 0, x = 512 - (a + gap + b) / 2;
        int y = 150 - (int)((1.0f - la) * 10.0f);
        text_draw_ca(FONT_TITLE, x, y, w1, text_styles[FONT_TITLE].col, (uint8_t)(255 * la));
        text_draw_ca(FONT_TITLE, x + a + gap, y, w2, 0xFFD6E6FF, (uint8_t)(235 * la));
    }
    float na = smooth01(0.25f, 0.75f, tm);
    if (na > 0.0f) {
        float k = ease_out_quart(smooth01(0.25f, 1.9f, tm)), k2 = ease_out_quart(smooth01(0.25f, 1.9f, tm - 0.03f));
        float v = chg_from + (g_bat_pct - chg_from) * k, speed = (k - k2) / 0.03f * (g_bat_pct - chg_from);
        char num[8];
        snprintf(num, sizeof(num), "%d", (int)(v + 0.5f));
        float smear = speed * 0.22f;
        if (smear > 22.0f) smear = 22.0f;
        draw_big_number(num, 512, 196 + (int)((1.0f - na) * 18.0f), smear, (uint8_t)(255 * na));
    }
}

/* ---- Overlays (0: touch ripple, 1: toast) ---- */
typedef struct { int on, dirty, x0, y0, x1, y1; } ov_t;
static ov_t ov[2];
static int rp_x, rp_y;
static uint64_t rp_t0;
#define RIPPLE_MS 420

static void ov_capture(ov_t *b) {
    for (int y = b->y0 * SS; y < b->y1 * SS; y++)
        memcpy(&ov_base[y * PW + b->x0 * SS], &backbuf[y * PW + b->x0 * SS], (size_t)(b->x1 - b->x0) * SS * 4);
}

static void ripple_start(int x, int y) {
    ov_t *b = &ov[0];
    if (b->on || b->dirty) {
        for (int yy = b->y0 * SS; yy < b->y1 * SS; yy++)
            memcpy(&backbuf[yy * PW + b->x0 * SS], &ov_base[yy * PW + b->x0 * SS], (size_t)(b->x1 - b->x0) * SS * 4);
    }
    rp_x = x; rp_y = y; rp_t0 = frame_ms;
    b->x0 = x - 64 < 0 ? 0 : x - 64; b->y0 = y - 64 < 0 ? 0 : y - 64;
    b->x1 = x + 64 > W ? W : x + 64; b->y1 = y + 64 > H ? H : y + 64;
    ov_capture(b);
    b->on = 1; b->dirty = 1;
}

static void toast_overlay_sync(void) {
    ov_t *b = &ov[1];
    int vis = toast_visible();
    if (vis && !b->on) {
        b->x0 = 250; b->y0 = 8; b->x1 = 776; b->y1 = 140;
        ov_capture(b);
        b->on = 1; b->dirty = 1;
    } else if (!vis && b->on) {
        b->on = 0; /* stays dirty for one clean-up present */
    }
}

static void draw_ripple(void) {
    float p = (float)(frame_ms - rp_t0) / (float)RIPPLE_MS;
    if (p >= 1.0f || press_moved) { ov[0].on = 0; return; }
    float e = ease_out_quart(p), r = 14.0f + 40.0f * e, fade = (1.0f - p) * (1.0f - p);
    float cx = rp_x * SS, cy = rp_y * SS, R = r * SS;
    int x0 = ov[0].x0 * SS, y0 = ov[0].y0 * SS, x1 = ov[0].x1 * SS, y1 = ov[0].y1 * SS;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = sqrtf(dx * dx + dy * dy);
            if (d > R + 1.5f * SS) continue;
            float g = 1.0f - d / R;
            float a = (g > 0 ? g * g * 90.0f : 0.0f) + fmaxf(0.0f, 1.0f - fabsf(d - R) / (1.5f * SS)) * 120.0f;
            a *= fade;
            if (a >= 1.0f) blend_px(x, y, COL_SEL, (uint8_t)(a > 255 ? 255 : a));
        }
    }
}

static int ov_animating(void) { return ov[0].on || ov[0].dirty || (ov[1].on && (frame_ms - toast_start < 450 || toast_until - frame_ms < 400)) || (!ov[1].on && ov[1].dirty); }

/* Finish a frame whose freshly drawn area is R: refresh overlay backdrops inside R, restore them
 * outside R (the overlay drawn last frame is still there), draw overlays, present R + overlays. */
static void ov_present(int rx0, int ry0, int rx1, int ry1) {
    toast_overlay_sync();
    int bx0 = rx0, by0 = ry0, bx1 = rx1, by1 = ry1;
    if (rx1 <= rx0 || ry1 <= ry0) { bx0 = by0 = 1 << 20; bx1 = by1 = -1; }
    for (int i = 0; i < 2; i++) {
        ov_t *b = &ov[i];
        if (!b->on && !b->dirty) continue;
        for (int y = b->y0; y < b->y1; y++) {
            int in_y = y >= ry0 && y < ry1;
            for (int sy = y * SS; sy < (y + 1) * SS; sy++) {
                uint32_t *bk = &backbuf[sy * PW], *bs = &ov_base[sy * PW];
                for (int x = b->x0 * SS; x < b->x1 * SS; x++) {
                    if (in_y && x >= rx0 * SS && x < rx1 * SS) bs[x] = bk[x];
                    else bk[x] = bs[x];
                }
            }
        }
        if (b->x0 < bx0) bx0 = b->x0;
        if (b->y0 < by0) by0 = b->y0;
        if (b->x1 > bx1) bx1 = b->x1;
        if (b->y1 > by1) by1 = b->y1;
        if (!b->on) b->dirty = 0;
    }
    if (ov[0].on) draw_ripple();
    if (ov[1].on) draw_toast();
    if (bx1 > bx0 && by1 > by0) present_fb_region(bx0, by0, bx1, by1);
}

/* ---- Boot / wake splash: "Inspired by (roundel) BMW" and the credit line on black.
 * The roundel spins in at the centre under a blue bloom, glides into its slot while the words
 * slide in from either side, a light sweeps the line, a hairline draws out and the credit settles;
 * then everything fades to black and the UI fades in. A tap skips to the fade. ---- */
#define SPLASH_TEXT_PREFIX "Inspired by"
#define SPLASH_TEXT_BRAND  "BMW"
#define SPLASH_TEXT_CREDIT "Reverse engineered and built by Vishal Nikam"
#define SPLASH_LOGO_D      48      /* roundel diameter, logical px */
#define SPLASH_GAP         20      /* roundel to each word */
#define SPLASH_BRAND_TRACK 5.0f
#define SPLASH_LINE_CY     272     /* centre of the main line */
#define SPLASH_CREDIT_Y    336     /* top of the credit line */
#define SPLASH_RULE_Y      316
#define SPLASH_RULE_W      440
#define SPLASH_GLOW        0xFF1C69D4
#define SPLASH_HOLD_MS     3400    /* fade-out starts here */
#define SPLASH_FADE_MS     500
#define SPLASH_REVEAL_MS   650     /* UI fade-in from black */

static int splash_active = 0, splash_reveal = 0;
static uint64_t splash_t0 = 0;

static float splash_ease(float a, float b, float t) { return ease_out_quart((t - a) / (b - a)); }

static float text_wf_tracked(int st, const char *s, float track) {
    int n = 0;
    for (const char *q = s; *q; q++) n += ((unsigned char)*q & 0xC0) != 0x80;
    return text_wf(st, s) + track * (float)(n > 0 ? n - 1 : 0);
}

/* Text at a sub-pixel logical x with extra tracking; `sweep` (canvas px, <0 = off) lifts glyphs towards white */
static void splash_text(int st, float x, float cy, const char *s, uint32_t col, int alpha, float track, float sweep) {
    if (!font_ready || alpha <= 0) return;
    if (alpha > 255) alpha = 255;
    int baseline = (int)lroundf((cy - style_cap[st] * 0.5f + style_cap[st]) * SS);
    float cx = x * SS;
    int prev = 0;
    while (*s) {
        int cp = utf8_next(&s);
        cx += text_kern(st, prev, cp);
        int ix = (int)floorf(cx);
        int phase = (int)((cx - (float)ix) * GLYPH_PHASES);
        if (phase >= GLYPH_PHASES) phase = GLYPH_PHASES - 1;
        CachedGlyph *g = get_glyph(st, style_cp(st, cp), phase);
        for (int r = 0; r < g->h; r++) {
            for (int c = 0; c < g->w; c++) {
                uint32_t ga = gamma_lut[g->bmp[r * g->w + c]];
                if (ga <= 2) continue;
                int px = ix + g->xoff + c;
                uint32_t pc = col;
                uint32_t a = (ga * (uint32_t)alpha) >> 8;
                if (sweep >= 0.0f) {
                    float k = 1.0f - fabsf((float)px - sweep) / (54.0f * SS);
                    if (k > 0.0f) { pc = lerp_col(col, 0xFFFFFFFF, k * 0.85f); a += (uint32_t)((float)(255 - a) * k * 0.5f * (float)alpha / 255.0f); }
                }
                blend_px(px, baseline + g->yoff + r, pc, (uint8_t)(a > 255 ? 255 : a));
            }
        }
        cx += g->advance + (*s ? track * SS : 0.0f);
        prev = cp;
    }
}

/* Roundel at canvas centre (cx, cy), scaled and rotated, premultiplied bilinear */
static void splash_logo(float cx, float cy, float scale, float ang, int alpha) {
#if SS == 2
    const uint8_t *src = logo_bmw_96; const int n = LOGO_BMW_96_PX;
#else
    const uint8_t *src = logo_bmw_48; const int n = LOGO_BMW_48_PX;
#endif
    if (alpha <= 0 || scale <= 0.01f) return;
    float ca = cosf(ang), sa = sinf(ang), half = (float)n * 0.5f, rad = half * scale * 1.42f + 2.0f;
    int x0 = (int)(cx - rad), x1 = (int)(cx + rad), y0 = (int)(cy - rad), y1 = (int)(cy + rad);
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            float dx = ((float)x + 0.5f - cx) / scale, dy = ((float)y + 0.5f - cy) / scale;
            float u = ca * dx + sa * dy + half - 0.5f, v = -sa * dx + ca * dy + half - 0.5f;
            int iu = (int)floorf(u), iv = (int)floorf(v);
            if (iu < -1 || iv < -1 || iu >= n || iv >= n) continue;
            float fu = u - (float)iu, fv = v - (float)iv, acc[4] = {0, 0, 0, 0};
            for (int k = 0; k < 4; k++) {
                int su = iu + (k & 1), sv = iv + (k >> 1);
                if (su < 0 || sv < 0 || su >= n || sv >= n) continue;
                float w = ((k & 1) ? fu : 1.0f - fu) * ((k >> 1) ? fv : 1.0f - fv);
                const uint8_t *p = &src[(sv * n + su) * 4];
                float pa = (float)p[3] * w;
                acc[0] += p[0] * pa; acc[1] += p[1] * pa; acc[2] += p[2] * pa; acc[3] += pa;
            }
            if (acc[3] < 2.0f) continue;
            uint32_t col = 0xFF000000u | ((uint32_t)(acc[0] / acc[3]) << 16) | ((uint32_t)(acc[1] / acc[3]) << 8) | (uint32_t)(acc[2] / acc[3]);
            blend_px(x, y, col, (uint8_t)(acc[3] * (float)alpha / 255.0f));
        }
    }
}

static void splash_glow(float cx, float cy, float r, float peak) {
    if (peak <= 0.002f) return;
    int x0 = (int)(cx - r), x1 = (int)(cx + r), y0 = (int)(cy - r), y1 = (int)(cy + r);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float dx = (float)x - cx, dy = (float)y - cy, d = sqrtf(dx * dx + dy * dy) / r;
            if (d >= 1.0f) continue;
            float f = (1.0f - d) * (1.0f - d);
            blend_px(x, y, SPLASH_GLOW, (uint8_t)(f * peak * 255.0f));
        }
}

static void splash_start(void) {
    splash_active = 1;
    splash_reveal = 0;
    splash_t0 = mono_ms();
}

/* Draws the splash for time t (ms) into backbuf; returns 0 once it has finished */
static int splash_render(uint32_t t) {
    memset(backbuf, 0, sizeof(backbuf));
    if (t >= SPLASH_HOLD_MS + SPLASH_FADE_MS) return 0;
    float tf = (float)t;
    float out = t > SPLASH_HOLD_MS ? 1.0f - (tf - SPLASH_HOLD_MS) / SPLASH_FADE_MS : 1.0f;
    out *= out;

    /* final layout of the main line */
    float pw = text_wf(FONT_SPLASH_PREFIX, SPLASH_TEXT_PREFIX);
    float bw = text_wf_tracked(FONT_SPLASH_BRAND, SPLASH_TEXT_BRAND, SPLASH_BRAND_TRACK);
    float total = pw + SPLASH_GAP * 2 + SPLASH_LOGO_D + bw;
    float lx = (float)W * 0.5f - total * 0.5f;
    float logo_cx = lx + pw + SPLASH_GAP + SPLASH_LOGO_D * 0.5f;
    float cy = (float)SPLASH_LINE_CY;

    /* roundel: spins in large at the centre, then glides into its slot */
    float li = splash_ease(250.0f, 1250.0f, tf);
    float glide = splash_ease(1000.0f, 1700.0f, tf);
    float lcx = (float)W * 0.5f + (logo_cx - (float)W * 0.5f) * glide;
    float lscale = (0.55f + 0.95f * li) + (1.0f - 1.5f) * glide; /* 0.55 -> 1.5 at the centre, settles to 1.0 */
    float ang = -1.5708f * (1.0f - li);
    float bloom = splash_ease(250.0f, 1100.0f, tf) * (1.0f - 0.65f * splash_ease(1100.0f, 2200.0f, tf));
    splash_glow(lcx * SS, cy * SS, (130.0f - 40.0f * glide) * SS, 0.30f * bloom * out);
    splash_logo(lcx * SS, cy * SS, lscale * (float)SPLASH_LOGO_D / (float)LOGO_BMW_48_PX, ang, (int)(255.0f * li * out));

    /* words slide in from either side of the roundel */
    float wp = splash_ease(1150.0f, 1900.0f, tf), wb = splash_ease(1250.0f, 2000.0f, tf);
    float sweep = -1.0f;
    if (tf > 2000.0f && tf < 2800.0f) {
        float sp = (tf - 2000.0f) / 800.0f;
        sweep = (lx - 40.0f + (total + 80.0f) * sp * sp * (3.0f - 2.0f * sp)) * SS;
    }
    splash_text(FONT_SPLASH_PREFIX, lx - 28.0f * (1.0f - wp), cy, SPLASH_TEXT_PREFIX, COL_TXT_SECONDARY, (int)(255.0f * wp * out), 0.0f, sweep);
    splash_text(FONT_SPLASH_BRAND, logo_cx + SPLASH_LOGO_D * 0.5f + SPLASH_GAP + 28.0f * (1.0f - wb), cy, SPLASH_TEXT_BRAND,
                COL_TXT_PRIMARY, (int)(242.0f * wb * out), SPLASH_BRAND_TRACK, sweep);

    /* hairline draws out from the centre, brightest in the middle */
    float rw = splash_ease(1900.0f, 2700.0f, tf) * SPLASH_RULE_W * 0.5f;
    for (int x = (int)((W * 0.5f - rw) * SS); x < (int)((W * 0.5f + rw) * SS); x++) {
        float d = fabsf((float)x / SS - W * 0.5f) / (SPLASH_RULE_W * 0.5f);
        for (int k = 0; k < SS; k++) blend_px(x, SPLASH_RULE_Y * SS + k, 0xFF6A8FD0, (uint8_t)(150.0f * (1.0f - d * d) * out));
    }

    /* credit fades up, its tracking closing in */
    float cp = splash_ease(2200.0f, 3100.0f, tf);
    float ctr = 1.5f + 3.5f * (1.0f - cp);
    float cw = text_wf_tracked(FONT_SPLASH_CREDIT, SPLASH_TEXT_CREDIT, ctr);
    splash_text(FONT_SPLASH_CREDIT, (float)W * 0.5f - cw * 0.5f, (float)SPLASH_CREDIT_Y + 9.0f * (1.0f - cp) + style_cap[FONT_SPLASH_CREDIT] * 0.5f,
                SPLASH_TEXT_CREDIT, COL_TXT_SECONDARY, (int)(230.0f * cp * out), ctr, -1.0f);
    return 1;
}

/* Power key: blank the panel and stop drawing; the next press wakes into the splash */
static void screen_sleep(void) {
    screen_off = 1;
    splash_active = 0;
    memset(backbuf, 0, sizeof(backbuf));
    present_fb();
#ifndef __APPLE__
    int fd = open("/sys/class/leds/lcd-backlight/brightness", O_WRONLY);
    if (fd >= 0) { if (write(fd, "0", 1) < 0) {} close(fd); }
#endif
}

static void screen_wake(void) {
    screen_off = 0;
    memset(backbuf, 0, sizeof(backbuf));
    present_fb();
    write_brightness(brightness_level);
    splash_start();
}

int main(void) {
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    if (init_fb() < 0) return 1;
    init_inputs();
    init_font();
    init_vignette();
    bake_world_map();
    init_aa_ipc();
    init_link_ipc();
    init_mirror_ipc();
    openauto_available = (access("/mnt/openauto/usr/local/bin/autoapp", X_OK) == 0);
    write_brightness(225);
    splash_start();
#ifdef __APPLE__
    if (getenv("APACHEOS_DUMP") && !getenv("APACHEOS_SPLASH_T")) splash_active = 0; /* frame dumps skip the splash */
#endif

    if (getenv("APACHEOS_VIEW")) current_view = atoi(getenv("APACHEOS_VIEW"));
#ifdef __APPLE__
    if (getenv("APACHEOS_WG_SCROLL")) wg_scroll = wg_target = (float)atof(getenv("APACHEOS_WG_SCROLL"));
#endif

    int aa_poll_div = 0;
    while (running) {
        ++aa_poll_div;
        if (!aa_shm && (aa_poll_div % 30) == 0) init_aa_ipc();
        if (!link_shm && (aa_poll_div % 30) == 0) init_link_ipc();
        if (!mir_shm && (aa_poll_div % 30) == 15) init_mirror_ipc();
        poll_inputs();
        update_gestures();
        frame_ms = mono_ms();
        if (power_pressed) {
            power_pressed = 0;
            if (screen_off) screen_wake();
            else screen_sleep();
        }
        if (screen_off) { usleep(50000); continue; }
        if (splash_active) {
            uint32_t st = (uint32_t)(frame_ms - splash_t0);
#ifdef __APPLE__
            if (getenv("APACHEOS_SPLASH_T")) st = (uint32_t)atoi(getenv("APACHEOS_SPLASH_T"));
#endif
            /* a tap jumps straight to the fade-out */
            if (touch_just_pressed && st < SPLASH_HOLD_MS) { splash_t0 = frame_ms - SPLASH_HOLD_MS; st = SPLASH_HOLD_MS; }
            touch_just_pressed = 0;
            touch_released = 0;
            if (splash_render(st)) {
                present_fb();
#ifdef __APPLE__
                if (getenv("APACHEOS_SPLASH_T") && getenv("APACHEOS_DUMP")) {
                    FILE *df = fopen(getenv("APACHEOS_DUMP"), "wb");
                    if (df) {
                        fprintf(df, "P6\n%d %d\n255\n", PW, PH);
                        for (int i = 0; i < PW * PH; i++) {
                            uint8_t px[3] = {(uint8_t)(backbuf[i] >> 16), (uint8_t)(backbuf[i] >> 8), (uint8_t)backbuf[i]};
                            fwrite(px, 1, 3, df);
                        }
                        fclose(df);
                    }
                    running = 0;
                }
#endif
                usleep(16000);
                continue;
            }
            splash_active = 0;
            splash_reveal = 1;
            force_full = 1;
            frame_ms = mono_ms();
        }
        anim_phase += 0.016f;
        if (lap_running) lap_ms += 16;

        /* Overlays take their taps first so nothing underneath reacts */
        link_frame();
        int ringing = call_ringing();
        if (ringing) {
            incoming_call_hits();
            touch_just_pressed = 0;
            touch_released = 0;
        } else if (toast_visible() && hit_box(262, 44, 500, 84)) {
            current_view = VIEW_NOTIFS;
            toast_until = 0;
            touch_just_pressed = 0;
            touch_released = 0;
        }

#ifdef __APPLE__
        int bat_pct = 86;
        int volt_uv = 4120000;
        int curr_ua = 420000;
        int temp_d = 200;
        g_bat_pct = bat_pct; g_charging = 1; g_fast = 1;
        unsigned long total_mb = 906;
        unsigned long free_mb = 778;
        long uptime_s = (long)anim_phase;
#else
        int bat_pct = read_sysfs_int("/sys/class/power_supply/battery/capacity", 0);
        int volt_uv = read_sysfs_int("/sys/class/power_supply/battery/voltage_now", 0);
        int curr_ua = read_sysfs_int("/sys/class/power_supply/battery/current_now", 0);
        int temp_d = read_sysfs_int("/sys/class/power_supply/battery/temp", 300);
        int charging = 0;
        {
            char st[16] = "";
            FILE *sf = fopen("/sys/class/power_supply/battery/status", "r");
            if (sf) { if (!fgets(st, sizeof(st), sf)) st[0] = 0; fclose(sf); }
            charging = !strncmp(st, "Charging", 8) || !strncmp(st, "Full", 4);
        }
        /* This kernel's fuel gauge reports capacity -1 (Android computes it in userspace), so
         * estimate from the cell voltage, corrected for the charge/discharge current. */
        if (bat_pct < 0 || bat_pct > 100) {
            static const float ocv[11] = {3.40f, 3.68f, 3.74f, 3.77f, 3.79f, 3.82f, 3.87f, 3.92f, 3.98f, 4.06f, 4.18f};
            float v = (float)volt_uv / 1e6f, i = fabsf((float)curr_ua) / 1e6f;
            v += charging ? -i * 0.12f : i * 0.12f;
            float pct = 0.0f;
            if (v >= ocv[10]) pct = 100.0f;
            else for (int k = 0; k < 10; k++)
                if (v >= ocv[k] && v < ocv[k + 1]) pct = (k + (v - ocv[k]) / (ocv[k + 1] - ocv[k])) * 10.0f;
            static float smooth = -1.0f;
            smooth = smooth < 0.0f ? pct : smooth + (pct - smooth) * 0.02f;
            bat_pct = (int)(smooth + 0.5f);
        }
        g_bat_pct = bat_pct;
        g_charging = charging;
        g_fast = charging && abs(curr_ua) > 1500000;
        {
            static int last_chg = -1;
            if (last_chg == 0 && charging && !ringing) open_charging();
            last_chg = charging;
        }

        struct sysinfo si;
        sysinfo(&si);
        unsigned long total_mb = (si.totalram * si.mem_unit) / (1024 * 1024);
        unsigned long free_mb = ((si.freeram + si.bufferram) * si.mem_unit) / (1024 * 1024);
        long uptime_s = si.uptime;
#endif

        int aa_live = (aa_shm && aa_shm->magic == AA_SHM_MAGIC && aa_shm->active == 1);
        frame_aa_live = aa_live;

        /* Screen change in progress: composite the two snapshots; a touch finishes it at once */
        if (trans_active) {
            float p = (float)(mono_ms() - trans_t0) / (float)trans_ms;
            if (p >= 1.0f || touch_just_pressed || ringing) {
                trans_active = 0;
                force_full = 1;
            } else {
                trans_compose(p);
                present_fb();
                continue;
            }
        }
        if (touch_just_pressed && !ringing) ripple_start(touch_x, touch_y);

        /* Charging screen animates every frame on its own; a tap returns to where you were */
        if (current_view == VIEW_CHARGING && drawn_view == VIEW_CHARGING && !aa_live && !ringing && !force_full &&
            !trans_active) {
            if (touch_just_pressed) chg_press_ok = 1;
            if (touch_released && chg_press_ok) {
                chg_press_ok = 0;
                current_view = chg_prev_view == VIEW_CHARGING ? VIEW_HOME : chg_prev_view;
            } else {
                render_charging();
                ov_present(0, 0, W, H);
                continue;
            }
        }

        /* Widget swipe fast path: a press in the stack (or its snap animation) redraws only the column */
        {
            int in_col = press_x0 >= WG_X - 16 && press_x0 <= WG_X + WG_W + 8 && press_y0 >= 44 && press_y0 < 508;
            int col_active = (touch_down && in_col) || (!touch_down && wg_animating());
            if (wg_fast_ok && !force_full && col_active && !touch_released && current_view == VIEW_HOME && !map_full && !map_search_open &&
                !aa_live && !aa_fullscreen && !ringing
#ifdef __APPLE__
                && !getenv("APACHEOS_DUMP")
#endif
            ) {
                wg_fast_frame();
                continue;
            }
        }
        /* Live-map fast path: while nothing but the map changes on Home, redraw only the map area
         * right of the cards for each new video frame; the full UI is rebuilt every 500 ms or on input. */
        {
            static uint64_t last_full_ms = 0;
            static int last_full_live_home = 0;
            static uint32_t drawn_seq = 0;
            int live = !aa_live && !aa_fullscreen && mirror_live() && !map_search_open;
            int quiet = !touch_down && !touch_just_pressed && !touch_up_event && !ringing && !wg_animating() && !force_full;
            int mode = map_full ? 2 : (current_view == VIEW_HOME ? 1 : 0);
            if (live) {
                if (mirror_landscape()) map_send_layout();
                else map_full = 0;
            }
            if (live && quiet && mode && last_full_live_home == mode && frame_ms - last_full_ms < 500) {
                if (mir_shm->seq == drawn_seq) {
                    /* the cards' liquid keeps flowing between phone-map frames */
                    if (mode == 1 && card_liquid_on) { wg_fast_frame(); usleep(16000); }
                    else usleep(4000);
                    continue;
                }
                drawn_seq = mir_shm->seq;
                if (mode == 2) {
                    render_mirror_clip(0, 0, W, H);
                    render_map_full(1);
                } else {
                    render_mirror_clip(504, 44, W, 512);
                    apply_vignette_clip(504, W, 44, 512);
                    draw_map_buttons(1);
                    draw_nav_banner();
                }
                if (mode == 2) ov_present(0, 0, W, H);
                else ov_present(504, 44, W, 512);
                if (mode == 1 && card_liquid_on) wg_fast_frame();
                continue;
            }
            last_full_ms = frame_ms;
            last_full_live_home = live ? mode : 0;
            if (live) drawn_seq = mir_shm->seq;
        }
        {
            static uint64_t car_full_ms = 0;
            int on_car = current_view == VIEW_VEHICLE && car_gpu == 0 && car_bg_valid && !aa_fullscreen && !ringing && !toast_visible();
            int in_stage = touch_x >= CAR_SX && touch_x < CAR_SX + CAR_SW && touch_y >= CAR_SY && touch_y < CAR_SY + CAR_SH;
            int moving = car_dragging || car_vyaw != 0.0f || (touch_just_pressed && in_stage);
            int tap_elsewhere = (touch_just_pressed || touch_up_event) && !in_stage && !car_dragging;
            if (on_car && !splash_reveal && !tap_elsewhere && (moving || frame_ms - car_full_ms < 1000)) {
                car_fast_frame();
                usleep(moving ? 2000 : 16000);
                continue;
            }
            car_full_ms = frame_ms;
            if (current_view != VIEW_VEHICLE) car_bg_valid = 0;
        }
        /* Static screens redraw only on input, new phone data or their clock tick; in between only
         * the overlays (ripple, toast) animate. */
        {
            static uint64_t last_full_ms = 0;
            static uint32_t last_lseq = 0;
            uint32_t lseq = link_shm ? link_shm->seq : 0;
            int idle_view = !aa_live && (map_search_open || (!map_full &&
                            (current_view == VIEW_MEDIA || current_view == VIEW_PHONE || current_view == VIEW_NOTIFS)));
            int need = force_full || !idle_view || touch_down || touch_just_pressed || touch_up_event || ringing ||
                       lseq != last_lseq || frame_ms - last_full_ms >= (current_view == VIEW_MEDIA ? 500u : 1000u) ||
                       dock_indicator_moving();
            if (!need) {
                if (ov_animating()) ov_present(0, 0, 0, 0);
                else usleep(8000);
                continue;
            }
            last_full_ms = frame_ms;
            last_lseq = lseq;
            force_full = 0;
        }
        int render_view = current_view, render_full = map_full;
        int view_change = drawn_view >= 0 && (render_view != drawn_view || render_full != drawn_full) && !ringing && !aa_live;
        if (splash_reveal) view_change = !ringing; /* backbuf still holds the splash's last (black) frame */
        if (view_change) {
            memcpy(snap_old, backbuf, sizeof(backbuf));
            ov[0].on = ov[0].dirty = 0;
        }
        wg_fast_ok = 0; /* set again below if this full frame is Home */
        int app_bg = !aa_live && !map_full && (current_view == VIEW_MEDIA || current_view == VIEW_PHONE);
        int chg_view = !aa_live && current_view == VIEW_CHARGING;
        if (chg_view) {
            render_charging();
        } else if (app_bg) {
            build_view_bg(current_view == VIEW_MEDIA);
            memcpy(backbuf, view_bg, sizeof(backbuf));
            apply_edge_vignette_px(0, PW, 0, PH);
        } else {
            render_map(aa_live);
        }

        if (chg_view) {
            /* drawn above */
        } else if (map_search_open && !aa_live) {
            if (!map_full) apply_vignette();
            render_map_search();
        } else if (map_full && !aa_live) {
            render_map_full(mirror_live());
        } else if (aa_live && aa_fullscreen) {
            /* Fullscreen Android Auto with floating return pill */
            if (hit_box(884, 14, 126, 36)) {
                aa_fullscreen = 0;
            } else {
                if (touch_just_pressed) aa_send_touch(0, touch_x, touch_y);
                else if (touch_down && (touch_x != prev_touch_x || touch_y != prev_touch_y)) aa_send_touch(2, touch_x, touch_y);
                else if (!touch_down && prev_touch_down) aa_send_touch(1, touch_x, touch_y);
            }
            draw_frosted_card(884, 14, 126, 36, 18, 0xFF0A1D42, 0xFF06122B, 220, COL_BMW_SKY, 0);
            text_center(FONT_BUTTON, 947, text_top(FONT_BUTTON, 32), "iDrive");
        } else {
            if (!app_bg) apply_vignette();
            draw_status_bar(bat_pct, temp_d / 10.0f);
            draw_link_status();

            if (current_view == VIEW_HOME) { render_home(aa_live); wg_fast_ok = !map_full; }
            else if (current_view == VIEW_SPORT) render_sport(temp_d / 10.0f);
            else if (current_view == VIEW_MEDIA) render_media();
            else if (current_view == VIEW_APPS) render_apps();
            else if (current_view == VIEW_VEHICLE) render_vehicle(bat_pct, volt_uv / 1000, curr_ua / 1000, temp_d / 10.0f, uptime_s, free_mb, total_mb);
            else if (current_view == VIEW_PHONE) render_phone();
            else if (current_view == VIEW_NOTIFS) render_notifs();
            else render_system();

            draw_dock();
        }
        if (ringing) {
            draw_incoming_call();
            present_fb();
        } else if (view_change) {
            memcpy(snap_new, backbuf, sizeof(backbuf));
            trans_dir = (render_view == VIEW_HOME && !render_full) ? -1 : 1;
            trans_fade_only = render_full != drawn_full;
            trans_dock_live = !render_full && !drawn_full && render_view != VIEW_CHARGING && drawn_view != VIEW_CHARGING;
            /* iDrive's warp for opening the full map or the charging screen; leaving the full map warps back */
            trans_kind = 0;
            trans_ms = TRANS_MS;
            if ((render_full && !drawn_full) || render_view == VIEW_CHARGING) { trans_kind = 1; trans_ms = WARP_MS; trans_dir = 1; }
            else if (drawn_full && !render_full) { trans_kind = 1; trans_ms = 600; trans_dir = -1; }
            if (splash_reveal) { trans_kind = 0; trans_ms = SPLASH_REVEAL_MS; trans_fade_only = 1; trans_dock_live = 0; }
            trans_active = 1;
            trans_t0 = mono_ms();
            trans_compose(0.0f);
            present_fb();
        } else {
            ov_present(0, 0, W, H);
        }
        drawn_view = render_view;
        drawn_full = render_full;
        splash_reveal = 0;
#ifdef __APPLE__
        {
            static int frame_no = 0;
            const char *dump = getenv("APACHEOS_DUMP");
            if (dump && ++frame_no == (getenv("APACHEOS_DUMP_FRAME") ? atoi(getenv("APACHEOS_DUMP_FRAME")) : 3)) {
                FILE *df = fopen(dump, "wb");
                if (df) {
                    fprintf(df, "P6\n%d %d\n255\n", PW, PH);
                    for (int i = 0; i < PW * PH; i++) {
                        uint8_t px[3] = {(uint8_t)(backbuf[i] >> 16), (uint8_t)(backbuf[i] >> 8), (uint8_t)backbuf[i]};
                        fwrite(px, 1, 3, df);
                    }
                    fclose(df);
                }
                running = 0;
            }
        }
#endif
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

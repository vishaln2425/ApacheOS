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
#include <sys/wait.h>
#include <poll.h>
#endif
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
#define CARD_TILE_TOP        0xFF323945 /* key / pill inside a card */
#define CARD_TILE_BOTTOM     0xFF262B34

static volatile int running = 1;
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
extern int mac_power_dn, mac_power_up; /* 'L' in the preview stands in for the power key (hold it for the menu) */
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

/* Live bike readings relayed by RTR Dash over UDP; NULL once no packet has come for BIKE_STALE_MS or the
 * phone has no bike link */
#define BIKE_STALE_MS 2500u
static const link_shm_t *bike_live(void) {
    static uint32_t last_seq;
    static uint64_t last_ms;
    if (!link_shm || link_shm->magic != LINK_SHM_MAGIC) return NULL;
    uint32_t seq = link_shm->bike_seq;
    uint64_t now = mono_ms();
    if (seq != last_seq) { last_seq = seq; last_ms = now; }
    if (!last_ms || now - last_ms > BIKE_STALE_MS || !link_shm->bike_on) return NULL;
    return link_shm;
}

/* Phone screen mirror (live Google Maps etc.), decoded by apacheos-mirror */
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
/* Power key: a short press (released before POWER_LONG_MS) sets power_pressed; holding it opens the power menu */
#define POWER_LONG_MS 700
static int power_held = 0, power_long_fired = 0;
static uint64_t power_down_ms = 0;

static void power_key_event(int down) {
    if (down) {
        if (!power_held) { power_held = 1; power_long_fired = 0; power_down_ms = mono_ms(); }
    } else if (power_held) {
        power_held = 0;
        if (!power_long_fired) power_pressed = 1;
    }
}
static int volume_pct = 100;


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
static int call_silenced = 0, call_hidden = 0; /* ringer silenced from the call screen; call screen minimised */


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
/* ---- Media view (iDrive X now playing), logical px; measured off the BMW reference scaled so the
 * cover is MEDIA_ART_SIZE. Vertical positions hang off the cover's top edge. ---- */
#define MEDIA_TITLE_PX     36.0f       /* track title, Light */
#define MEDIA_ARTIST_PX    17.0f       /* artist, Regular */
#define MEDIA_ALBUM_PX     11.5f       /* album, Regular */
#define MEDIA_TIME_PX      11.0f       /* elapsed / remaining, Regular */
#define MEDIA_SPEED_PX     12.0f       /* "1x" under the cover */
#define MEDIA_SKIP_PX      8.5f        /* "15" inside the skip arrows */
#define MEDIA_COL_ARTIST   0xFFDADDE2
#define MEDIA_COL_ALBUM    0xFF9AA1AC
#define MEDIA_COL_TIME     0xFFC9CED6
#define MEDIA_COL_X        124         /* text column left; same x as the status-bar app name */
#define MEDIA_COL_R        583         /* text column / progress bar right edge */
#define MEDIA_ART_X        632
#define MEDIA_ART_Y        164
#define MEDIA_ART_SIZE     200
#define MEDIA_ART_R        1           /* corner radius: a plain square cover */
#define MEDIA_ART_FADE_MS  200
#define MEDIA_ART_EMPTY    0xFF20242B  /* placeholder square */
#define MEDIA_NOTE_COL     0xFF6B717C  /* placeholder note */
#define MEDIA_TITLE_BASE   (MEDIA_ART_Y + 53)  /* baselines */
#define MEDIA_ARTIST_BASE  (MEDIA_ART_Y + 83)
#define MEDIA_ALBUM_BASE   (MEDIA_ART_Y + 133)
#define MEDIA_TIME_BASE    (MEDIA_ART_Y + 180)
#define MEDIA_BAR_Y        (MEDIA_ART_Y + MEDIA_ART_SIZE) /* BMW: the bar lines up with the cover's bottom */
#define MEDIA_PROGRESS_H   1.5f
#define MEDIA_PROGRESS_A   230         /* played part, ~90% white */
#define MEDIA_PROGRESS_BG_A 77         /* unplayed part, ~30% white */
#define MEDIA_THUMB_D      6.0f
#define MEDIA_CTRL_Y       (MEDIA_ART_Y + 237)
#define MEDIA_CTRL_DX      60          /* add, -15, play, +15, centred on the bar */
#define MEDIA_CTRL_ICON    20          /* icon px (tools/icons/icons.txt MEDIA_*) */
#define MEDIA_CTRL_A       217         /* ~85% white */
#define MEDIA_STROKE       1.5f        /* procedural strokes (pause bars) */
#define MEDIA_CTRL_HIT     52          /* touch target */
#define MEDIA_SIDE_DX      48          /* previous / next either side of the cover's centre (BMW ~43; 48 keeps 48 px targets) */
#define MEDIA_SIDE_ICON    20
#define MEDIA_BACK_X       44          /* back chevron, gear */
#define MEDIA_BACK_Y       (MEDIA_ART_Y - 28)
#define MEDIA_GEAR_X       852
#define MEDIA_GEAR_Y       (MEDIA_ART_Y - 25)
#define MEDIA_MARQUEE_PXS  30.0f       /* title scroll speed, px/s */
#define MEDIA_MARQUEE_GAP  64          /* blank run between the end and the repeat */
#define MEDIA_MARQUEE_HOLD 2500        /* ms parked at the start before each pass */
#define MEDIA_DOT_D        6.0f        /* green "playing" dot after the status-bar app name */
#define MEDIA_BG_SAT       1.20f       /* cover wash saturation (1 = as the cover; dark tints need a lift) */
#define MEDIA_BG_LUM_MIN   18.0f       /* wash luminance for a black cover, 0-255 */
#define MEDIA_BG_LUM_MAX   64.0f       /* ... and for a white one, before the knee */
#define MEDIA_BG_WASH_L    0.15f       /* wash strength at the left edge */
#define MEDIA_BG_WASH_R    0.90f       /* ... and at the right */
#define MEDIA_BG_STREAK_W  0.20f       /* light streak half-width, screen heights */
#define MEDIA_BG_STREAK_A  0.70f
#define MEDIA_BG_KNEE      46.0f       /* luminance soft clip, keeps white text readable */
#define MEDIA_BG_NAVY_TOP  0xFF08101F  /* under the wash: navy, showing through on the left */
#define MEDIA_BG_NAVY_BOT  0xFF0B1A38
/* Telephone background (iDrive X): lifted navy, a soft blue light streak from the centre towards the
 * upper right, and a gentle baked-in edge falloff instead of the global vignette */
#define PHONE_BG_TOP       0xFF111A2E
#define PHONE_BG_BOT       0xFF0E1526
#define PHONE_BG_STREAK    0xFF22407E
#define PHONE_BG_STREAK_A  0.60f
#define PHONE_BG_GLOW      0xFF16264A  /* broad glow behind the list */
#define PHONE_BG_GLOW_A    0.55f
#define PHONE_BG_EDGE_L    0.15f       /* darkening at the very left / right / top edge */
#define PHONE_BG_EDGE_R    0.15f
#define PHONE_BG_EDGE_T    0.20f
#define PHONE_BG_EDGE_B    0.80f       /* under the dock */

/* Menu background (iDrive X app drawer): calm teal-leaning blue, a soft light just below the tabs,
 * falling off to dark navy (not black) at the sides, corners and under the dock */
#define MENU_BG_TOP        0xFF15324F  /* top, away from the glow */
#define MENU_BG_BOT        0xFF0D1727
#define MENU_BG_GLOW       0xFF1D5A90
#define MENU_BG_GLOW_A     0.66f
#define MENU_BG_GLOW_X     0.50f       /* glow centre, screen fractions */
#define MENU_BG_GLOW_Y     0.20f
#define MENU_BG_GLOW_RX    0.36f       /* glow radii, screen widths / heights */
#define MENU_BG_GLOW_RY    0.50f
#define MENU_BG_EDGE       0xFF0B1424  /* sides and corners */
#define MENU_BG_EDGE_X     0.32f       /* side falloff width, screen widths */
#define MENU_BG_EDGE_A     0.80f
#define MENU_BG_EDGE_B     0.22f       /* bottom falloff height, screen heights */
#define MENU_BG_EDGE_BA    0.70f
#define MENU_TAB_TEXT_PX   15.0f
#define MENU_TAB_TEXT_COL  0xFFDCE3EC
#define MENU_LABEL_PX      14.0f
#define MENU_LABEL_COL     0xFFF2F4F7
#define MENU_EMPTY_COL     0xFF8E95A0

#define BODY_TRACK -0.25f /* Saira runs a touch wider than the iDrive X face */
typedef struct {
    uint8_t face;
    uint8_t tabular; /* digits from the font's tnum set, unkerned, so clocks and set-points don't jitter */
    float px;
    uint32_t col;
    float track; /* extra advance per glyph, px (negative tightens) */
} TextStyle;
enum {
    FONT_STATUS, FONT_STATUS_UNIT, FONT_BODY, FONT_SECONDARY, FONT_LABEL, FONT_TEMP, FONT_TEMP_UNIT,
    FONT_TINY, FONT_CAPTION, FONT_BUTTON, FONT_TITLE, FONT_TITLE_L, FONT_HEADLINE, FONT_HEADLINE_L,
    FONT_DISPLAY, FONT_DISPLAY_L, FONT_GAUGE, FONT_HERO, FONT_MAP_CITY, FONT_MAP_TOWN,
    FONT_SIG_PREFIX, FONT_SIG_BRAND, FONT_SPLASH_PREFIX, FONT_SPLASH_BRAND, FONT_SPLASH_CREDIT,
    FONT_MV_TAB, FONT_MV_LABEL, FONT_MV_CAPS, FONT_MV_VALUE, FONT_MV_SVAL, FONT_MV_UNIT, FONT_MV_TICK,
    FONT_MV_SPEED, FONT_MV_GEAR,
    FONT_MEDIA_TITLE, FONT_MEDIA_ARTIST, FONT_MEDIA_ALBUM, FONT_MEDIA_TIME, FONT_MEDIA_SPEED, FONT_MEDIA_SKIP,
    FONT_SEARCH_HINT, FONT_SEARCH_HEAD, FONT_MENU_TAB, FONT_MENU_LABEL, FONT_PH_META, FONT_PH_TAB, FONT_PH_EMPTY,
    FONT_CALL_HERO, FONT_CALL_TIMER, FONT_CALL_NAME, FONT_CALL_CAP, FONT_CALL_BTN,
    FONT_VA_LABEL, FONT_VA_WORDS,
    FONT_COUNT
};
static const TextStyle text_styles[FONT_COUNT] = {
    [FONT_MENU_TAB]    = {FACE_REGULAR, 0, MENU_TAB_TEXT_PX,   MENU_TAB_TEXT_COL,   0.0f},   /* menu: "All apps" tab pills, empty states */
    [FONT_MENU_LABEL]  = {FACE_REGULAR, 0, MENU_LABEL_PX, MENU_LABEL_COL, 0.0f}, /* menu: app names under the tiles */
    [FONT_SEARCH_HINT] = {FACE_REGULAR, 0,  18.0f, COL_TXT_PRIMARY, BODY_TRACK}, /* map search: field placeholder */
    [FONT_SEARCH_HEAD] = {FACE_REGULAR, 0,  15.0f, 0xFF5AB0F0, 0.0f},        /* map search: "Recent searches" */
    [FONT_STATUS]      = {FACE_REGULAR, 1,  14.5f, COL_TXT_PRIMARY, 0.0f},   /* status bar: app title, outside temp, clock */
    [FONT_STATUS_UNIT] = {FACE_REGULAR, 0,   9.0f, COL_TXT_PRIMARY, 0.0f},   /* raised "°c" after the outside temp */
    [FONT_BODY]        = {FACE_REGULAR, 0,  18.0f, COL_TXT_PRIMARY, BODY_TRACK}, /* list / menu items: "Calls", "Smith John" */
    [FONT_PH_META]     = {FACE_REGULAR, 0,  13.0f, 0xFF9AA4B2, BODY_TRACK},      /* phone: "Private", "Today, 8:54" */
    [FONT_PH_TAB]      = {FACE_REGULAR, 0,  13.5f, COL_TXT_PRIMARY, BODY_TRACK}, /* phone: "All" / "Missed" */
    [FONT_PH_EMPTY]    = {FACE_REGULAR, 0,  18.0f, COL_TXT_PRIMARY, BODY_TRACK}, /* phone: "Phone not connected" */
    [FONT_CALL_HERO]   = {FACE_LIGHT,   0,  44.0f, COL_TXT_PRIMARY, 2.5f},   /* call screen: "INCOMING CALL" */
    [FONT_CALL_TIMER]  = {FACE_LIGHT,   1,  58.0f, COL_TXT_PRIMARY, 1.0f},   /* call screen: live timer */
    [FONT_CALL_NAME]   = {FACE_REGULAR, 0,  20.0f, COL_TXT_PRIMARY, BODY_TRACK}, /* call screen: caller name */
    [FONT_CALL_CAP]    = {FACE_REGULAR, 0,  12.5f, COL_TXT_SECONDARY, 2.0f}, /* call screen: "MOBILE", "ON CALL" */
    [FONT_CALL_BTN]    = {FACE_REGULAR, 0,  14.0f, COL_TXT_SECONDARY, 0.0f}, /* call screen: button labels, number */
    [FONT_VA_LABEL]    = {FACE_LIGHT,   0,  20.0f, COL_TXT_PRIMARY, 0.0f},   /* voice assistant: "Listening…" (tracked when drawn) */
    [FONT_VA_WORDS]    = {FACE_LIGHT,   0,  18.0f, COL_TXT_PRIMARY, BODY_TRACK}, /* voice assistant: live transcript */
    [FONT_SECONDARY]   = {FACE_REGULAR, 0,  14.0f, COL_TXT_SECONDARY, 0.0f}, /* second lines: "Private", hints */
    [FONT_LABEL]       = {FACE_REGULAR, 0,  12.0f, COL_TXT_PRIMARY, 0.0f},   /* small labels, tabs "All / Missed" */
    [FONT_TEMP]        = {FACE_REGULAR, 1,  16.0f, COL_TXT_PRIMARY, 0.0f},   /* bottom-bar set-points "21.0" */
    [FONT_TEMP_UNIT]   = {FACE_REGULAR, 0,   9.0f, COL_TXT_PRIMARY, 0.0f},   /* raised "°" after a set-point */
    [FONT_TINY]        = {FACE_REGULAR, 0,   9.5f, COL_TXT_SECONDARY, 0.0f}, /* gauge ticks, map streets */
    [FONT_CAPTION]     = {FACE_REGULAR, 0,  10.5f, COL_TXT_SECONDARY, 0.0f}, /* badges, notification meta */
    [FONT_BUTTON]      = {FACE_REGULAR, 0,  13.0f, COL_TXT_PRIMARY, 0.0f},   /* buttons, tiles, section heads */
    [FONT_TITLE]       = {FACE_REGULAR, 0,  14.0f, COL_TXT_PRIMARY, 0.0f},   /* card / row titles, "My Phone" */
    [FONT_TITLE_L]     = {FACE_REGULAR, 0,  15.5f, COL_TXT_PRIMARY, 0.0f},   /* settings rows, app names */
    [FONT_HEADLINE]    = {FACE_REGULAR, 0,  20.0f, COL_TXT_PRIMARY, BODY_TRACK},   /* card titles, search field, empty states */
    [FONT_HEADLINE_L]  = {FACE_REGULAR, 0,  22.0f, COL_TXT_PRIMARY, BODY_TRACK},   /* caller name, keypad, next-turn distance */
    [FONT_DISPLAY]     = {FACE_LIGHT,   1,  29.0f, COL_TXT_PRIMARY, 0.0f},   /* dialled number, gear, nav distance */
    [FONT_DISPLAY_L]   = {FACE_LIGHT,   0,  34.0f, COL_TXT_PRIMARY, 0.0f},   /* now-playing title */
    [FONT_GAUGE]       = {FACE_LIGHT,   1,  51.0f, COL_TXT_PRIMARY, 0.0f},   /* speed / rpm readouts */
    [FONT_HERO]        = {FACE_LIGHT,   1, 113.0f, COL_TXT_PRIMARY, 0.0f},   /* charging percentage */
    [FONT_MAP_CITY]    = {FACE_MEDIUM,  0,  13.0f, COL_TXT_PRIMARY, 0.0f},   /* map: city name (the one Medium) */
    [FONT_MAP_TOWN]    = {FACE_REGULAR, 0,  11.0f, 0xFFE2E6F0, 0.0f},        /* map: town name */
    [FONT_SIG_PREFIX]  = {FACE_LIGHT,   0, SIG_PREFIX_PX, SIG_COLOR_PREFIX, 0.0f}, /* left-rail "Inspired by" */
    [FONT_SIG_BRAND]   = {FACE_MEDIUM,  0, SIG_BRAND_PX,  SIG_COLOR_BRAND, 0.0f},  /* left-rail "BMW" wordmark */
    [FONT_SPLASH_PREFIX] = {FACE_LIGHT,  0, 32.0f, COL_TXT_SECONDARY, 0.0f}, /* boot splash "Inspired by" */
    [FONT_SPLASH_BRAND]  = {FACE_MEDIUM, 0, 38.0f, COL_TXT_PRIMARY, 0.0f},   /* boot splash "BMW" */
    [FONT_SPLASH_CREDIT] = {FACE_LIGHT,  0, 19.0f, COL_TXT_SECONDARY, 0.0f}, /* boot splash credit line */
    [FONT_MV_TAB]      = {FACE_MEDIUM,  0,  11.0f, COL_TXT_PRIMARY, 0.0f},   /* Sport: tabs, bottom strip */
    [FONT_MV_LABEL]    = {FACE_MEDIUM,  0,  15.5f, COL_TXT_PRIMARY, 0.0f},   /* Sport: gauge labels */
    [FONT_MV_CAPS]     = {FACE_MEDIUM,  0,  12.5f, COL_TXT_PRIMARY, 0.0f},   /* Sport: "POWER", "TORQUE" */
    [FONT_MV_VALUE]    = {FACE_REGULAR, 1,  34.0f, COL_TXT_PRIMARY, 0.0f},   /* Sport: "3062" */
    [FONT_MV_SVAL]     = {FACE_REGULAR, 1,  27.0f, COL_TXT_PRIMARY, 0.0f},   /* Sport: "178" */
    [FONT_MV_UNIT]     = {FACE_REGULAR, 0,  15.0f, COL_TXT_SECONDARY, 0.0f}, /* Sport: "rpm", "kW" */
    [FONT_MV_TICK]     = {FACE_REGULAR, 1,  13.0f, COL_TXT_PRIMARY, 0.0f},   /* Sport: scale numbers */
    [FONT_MV_SPEED]    = {FACE_REGULAR, 1,  54.0f, COL_TXT_PRIMARY, 0.0f},   /* Sport: road speed */
    [FONT_MV_GEAR]     = {FACE_MEDIUM,  0,  68.0f, COL_TXT_PRIMARY, 0.0f},   /* Sport: "D1" */
    [FONT_MEDIA_TITLE] = {FACE_LIGHT,   0, MEDIA_TITLE_PX,  COL_TXT_PRIMARY, 0.0f},  /* now playing: title */
    [FONT_MEDIA_ARTIST]= {FACE_REGULAR, 0, MEDIA_ARTIST_PX, MEDIA_COL_ARTIST, 0.0f}, /* now playing: artist */
    [FONT_MEDIA_ALBUM] = {FACE_REGULAR, 0, MEDIA_ALBUM_PX,  MEDIA_COL_ALBUM, 0.0f},  /* now playing: album */
    [FONT_MEDIA_TIME]  = {FACE_REGULAR, 1, MEDIA_TIME_PX,   MEDIA_COL_TIME, 0.0f},   /* now playing: 28:26 / -12:47 */
    [FONT_MEDIA_SPEED] = {FACE_REGULAR, 0, MEDIA_SPEED_PX,  COL_TXT_PRIMARY, 0.0f},  /* now playing: "1x" */
    [FONT_MEDIA_SKIP]  = {FACE_REGULAR, 1, MEDIA_SKIP_PX,   COL_TXT_PRIMARY, 0.0f},  /* now playing: "15" in the skip arrows */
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
static int text_clip_x0 = -(1 << 30); /* hard left clip (marquee) */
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


static void fill_poly_aa(const float (*p)[2], int n, uint32_t col, uint8_t alpha) {
    float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
    for (int i = 0; i < n; i++) {
        minx = fminf(minx, p[i][0]); maxx = fmaxf(maxx, p[i][0]);
        miny = fminf(miny, p[i][1]); maxy = fmaxf(maxy, p[i][1]);
    }
    int x0 = (int)floorf(minx * SS) - 1, x1 = (int)ceilf(maxx * SS) + 1;
    int y0 = (int)floorf(miny * SS) - 1, y1 = (int)ceilf(maxy * SS) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= cv_w) x1 = cv_w - 1;
    if (y1 >= cv_h) y1 = cv_h - 1;
    for (int py = y0; py <= y1; py++) {
        float fy = ((float)py + 0.5f) / SS;
        for (int px = x0; px <= x1; px++) {
            float fx = ((float)px + 0.5f) / SS, d2 = 1e9f;
            int inside = 0;
            for (int i = 0, j = n - 1; i < n; j = i++) {
                float ax = p[j][0], ay = p[j][1], bx = p[i][0], by = p[i][1];
                if ((ay > fy) != (by > fy) && fx < ax + (fy - ay) * (bx - ax) / (by - ay)) inside = !inside;
                float vx = bx - ax, vy = by - ay, l2 = vx * vx + vy * vy;
                float t = l2 > 1e-6f ? ((fx - ax) * vx + (fy - ay) * vy) / l2 : 0.0f;
                if (t < 0.0f) t = 0.0f; else if (t > 1.0f) t = 1.0f;
                float dx = fx - ax - t * vx, dy = fy - ay - t * vy;
                d2 = fminf(d2, dx * dx + dy * dy);
            }
            float d = sqrtf(d2) * SS, cov = inside ? 0.5f + d : 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blend_px(px, py, col, (uint8_t)(cov * alpha));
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

static void text_draw_xf(int st, float x, int y, const char *s, uint32_t col, uint8_t alpha) {
    if (!font_ready || !s) return;
    int baseline = (int)lroundf(((float)y + text_styles[st].px * TEXT_ASCENT_EM) * SS);
    float cx = x * SS;
    int clip_x1 = text_clip_x1 >= (1 << 29) ? (1 << 30) : text_clip_x1 * SS;
    int clip_x0 = text_clip_x0 <= -(1 << 29) ? -(1 << 30) : text_clip_x0 * SS;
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
                    if ((unsigned)px >= (unsigned)cv_w || px >= clip_x1 || px < clip_x0) continue;
                    uint32_t ga = gamma_lut[g->bmp[row * g->w + col_i]];
                    if (ga <= 2) continue;
                    uint32_t a = (ga * alpha) >> 8;
                    if (fade_w > 0 && px > fade_x0) a = (a * (uint32_t)(clip_x1 - px)) / (uint32_t)fade_w;
                    blend_px(px, py, col, (uint8_t)a);
                }
            }
        }
        cx += g->advance + text_styles[st].track * SS;
        prev = cp;
    }
}

static void text_draw_ca(int st, int x, int y, const char *s, uint32_t col, uint8_t alpha) { text_draw_xf(st, (float)x, y, s, col, alpha); }
static void text_draw_c(int st, int x, int y, const char *s, uint32_t col) { text_draw_ca(st, x, y, s, col, 255); }
static void text_draw(int st, int x, int y, const char *s) { text_draw_ca(st, x, y, s, text_styles[st].col, 255); }

static float text_wf(int st, const char *s) {
    if (!font_ready || !s) return 0.0f;
    float w = 0.0f;
    int prev = 0;
    while (*s) {
        int cp = utf8_next(&s);
        w += text_kern(st, prev, cp) + get_glyph(st, style_cp(st, cp), 0)->advance + (prev ? text_styles[st].track * SS : 0.0f);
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

/* The MTK fuel gauge reports capacity -1 (Android computes it in userspace). Voltage alone is useless
 * while charging (the charger lifts the terminal voltage far above the resting level), so the level is
 * anchored once from voltage and then tracked by counting charge in and out of the 3500 mAh cell. */
#define BATT_CAP_MAH 3500.0f
static float batt_ocv_pct(float v) {
    static const float ocv[11] = {3.40f, 3.68f, 3.74f, 3.77f, 3.79f, 3.82f, 3.87f, 3.92f, 3.98f, 4.06f, 4.18f};
    if (v >= ocv[10]) return 100.0f;
    for (int k = 0; k < 10; k++)
        if (v >= ocv[k] && v < ocv[k + 1]) return (k + (v - ocv[k]) / (ocv[k + 1] - ocv[k])) * 10.0f;
    return 0.0f;
}

static int batt_estimate(int volt_uv, int curr_ua, int charging, int full) {
    static float soc = -1.0f;
    static uint64_t last_ms = 0;
    uint64_t now = mono_ms();
    float amps = fabsf((float)curr_ua) / 1e6f;
    if (amps > 6.0f) amps = 0.0f;
    float vpct = batt_ocv_pct((float)volt_uv / 1e6f + (charging ? -amps * 0.30f : amps * 0.12f));
    if (soc < 0.0f) {
        soc = vpct;
        last_ms = now;
    }
    float dt_h = (float)(now - last_ms) / 3.6e6f;
    last_ms = now;
    if (dt_h > 0.01f) {
        if (!charging) soc = fminf(soc, vpct);
    } else {
        float d = amps * 1000.0f * dt_h / BATT_CAP_MAH * 100.0f;
        soc += charging ? d * 0.95f : -d;
        if (!charging && amps < 0.6f) soc += (vpct - soc) * fminf(1.0f, dt_h * 2.0f);
    }
    if (full) soc = 100.0f;
    else if (charging && soc > 99.0f) soc = 99.0f;
    if (soc < 0.0f) soc = 0.0f;
    if (soc > 100.0f) soc = 100.0f;
    return (int)(soc + 0.5f);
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
    if (mac_power_dn) { mac_power_dn = 0; power_key_event(1); }
    if (mac_power_up) { mac_power_up = 0; power_key_event(0); }
    if (touch_down && !prev_touch_down) touch_just_pressed = 1;
    touch_up_event = (!touch_down && prev_touch_down);
}
static void present_raw(const uint32_t *src, int x0, int y0, int x1, int y1) { (void)x0; (void)y0; (void)x1; (void)y1; mac_present_fb(src, PW, PH); }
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
            if (ev.type == EV_KEY && ev.code == KEY_POWER && ev.value != 2) power_key_event(ev.value);
    }
    if (kpd_fd >= 0) {
        while (read(kpd_fd, &ev, sizeof(ev)) == sizeof(ev)) {
            if (ev.type == EV_KEY && ev.code == KEY_POWER && ev.value != 2) power_key_event(ev.value);
            else if (ev.type == EV_KEY && ev.value == 1) {
                if (ev.code == KEY_VOLUMEUP) write_brightness(brightness_level + 35);
                if (ev.code == KEY_VOLUMEDOWN) write_brightness(brightness_level - 35);
            }
        }
    }
}

/* Copies backbuf[x0..x1) x [y0..y1) to the framebuffer. With page flipping, a partial copy is only
 * valid once both pages hold the same full frame, so the first present after a full one is widened. */
static int fb_other_page_stale = 0;

/* Rotate in tiles so each framebuffer row is written front to back: the panel memory is
 * write-combined, and a column-at-a-time loop scatters every write 2.4 KB apart. */
typedef struct { uint32_t *dst; const uint32_t *src; uint32_t stride32; int x0, y0, y1, swap_rb; } rot_job;
static void rotate_cols(int i0, int i1, void *ctx) {
    const rot_job *r = (const rot_job *)ctx;
    for (int ty = r->y0; ty < r->y1; ty += 64) {
        int ty1 = ty + 64 < r->y1 ? ty + 64 : r->y1;
        for (int lx = r->x0 + i0; lx < r->x0 + i1; lx++) {
            uint32_t *drow = &r->dst[lx * r->stride32];
            const uint32_t *src = &r->src[lx];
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

static void present_raw(const uint32_t *src, int x0, int y0, int x1, int y1) {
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
            rot_job rj = {dst, src, stride32, x0, y0, y1, swap_rb};
            if ((x1 - x0) * (y1 - y0) > 40000) par_for(x1 - x0, rotate_cols, &rj);
            else rotate_cols(0, x1 - x0, &rj);
        } else {
            for (int ly = y0; ly < y1 && ly < (int)vinfo.yres; ly++) {
                memcpy(&dst[ly * stride32 + x0], &src[ly * W + x0], (size_t)(x1 - x0) * 4);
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

/* Every present goes through the screen-lock layer, which draws its button (and, while locked, the
 * frosted veil) on the way out without touching backbuf. */
static void tl_present(int x0, int y0, int x1, int y1);
static void present_fb_region(int x0, int y0, int x1, int y1) { tl_present(x0, y0, x1, y1); }
static void present_fb(void) { present_fb_region(0, 0, W, H); }
static void tl_present(int x0, int y0, int x1, int y1) { present_raw(backbuf, x0, y0, x1, y1); }

/* Idle wait: sleeps up to ms but returns as soon as touch or a key has input, so idle screens
 * cost nothing between events and still react at once. */
#ifdef __APPLE__
static void wait_input(int ms) { usleep((useconds_t)ms * 1000); }
#else
static void wait_input(int ms) {
    struct pollfd p[3];
    int n = 0;
    if (touch_fd >= 0) p[n++] = (struct pollfd){touch_fd, POLLIN, 0};
    if (kpd_fd >= 0 && kpd_fd != touch_fd) p[n++] = (struct pollfd){kpd_fd, POLLIN, 0};
    if (pwr_fd >= 0) p[n++] = (struct pollfd){pwr_fd, POLLIN, 0};
    if (poll(p, (nfds_t)n, ms) < 0) {}
}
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

static void render_map(void) {
    if (mirror_live()) { render_mirror(); return; }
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
 * keeps it readable. Left: the open app's name over its content column.
 * Right, edge-to-edge evenly spaced on one centre line: outside temp, [bell], speaker, Bluetooth,
 * battery with percentage, phone link, profile, 12-hour clock. A pull-down handle sits centred at the very top. ---- */
#define STATUS_CY        18    /* shared centre line of every item */
#define STATUS_MARGIN    18    /* clock to the screen edge */
#define STATUS_GAP       16    /* edge-to-edge spacing between right-hand items */
#define STATUS_ICON_A    230   /* ~90% white */
#define STATUS_STROKE    1.5f
#define STATUS_AVATAR_R  9.0f
#define STATUS_LAMP_COL  0xFF3DDC84
#define SHOW_BATTERY_PCT 0          /* iDrive X shows the battery glyph only */
#define MEDIA_DOT_GAP    40.0f      /* app name end to the "playing" dot centre (BMW reference) */
#define HANDLE_W         36
#define HANDLE_H         3
#define HANDLE_Y         3
#define HANDLE_ALPHA     64    /* white at 25% */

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

#define MS_X0 68 /* map search left column = status-bar title x */
static int map_search_open, ms_contacts;
static const char *app_title(int view, int *x) {
    if (map_search_open) { *x = MS_X0; return ms_contacts ? "Telephone" : "Maps"; }
    switch (view) {
    case VIEW_PHONE:   *x = 124; return "Telephone";
    case VIEW_MEDIA:   *x = 124; return (link_up() && media_app[0]) ? media_app : "Media";
    case VIEW_SYSTEM:  *x = 68;  return "Settings";
    case VIEW_VEHICLE: *x = 68;  return "Vehicle";
    case VIEW_NOTIFS:  *x = 68;  return "Notifications";
    case VIEW_APPS:    *x = 80;  return "Menu";
    case VIEW_SPORT:   *x = 64;  return "M Vitals";
    default:           return NULL;
    }
}

static void draw_status_bar(int bat_pct, float temp_c) {
    const int cy = STATUS_CY;
    char s[32];
    fill_rounded_pill(W / 2 - HANDLE_W / 2, HANDLE_Y, HANDLE_W, HANDLE_H, HANDLE_H / 2, COL_WHITE, HANDLE_ALPHA);

    int tx = 0;
    const char *title = app_title(current_view, &tx);
    if (title) {
        text_draw(FONT_STATUS, tx, text_top(FONT_STATUS, cy), title);
        if (current_view == VIEW_MEDIA && link_up() && media_title[0] && media_playing)
            draw_circle_f(tx + text_wf(FONT_STATUS, title) + MEDIA_DOT_GAP, cy, MEDIA_DOT_D * 0.5f, STATUS_LAMP_COL, 255);
    }

    /* Right group, laid out from the clock leftwards */
    const uint32_t ic = COL_WHITE;
    int up = link_up();
    float x = (float)(W - STATUS_MARGIN);
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    snprintf(s, sizeof(s), "%d:%02d", tm ? tm->tm_hour : 13, tm ? tm->tm_min : 41);
    x -= text_wf(FONT_STATUS, s);
    text_draw(FONT_STATUS, (int)lroundf(x), text_top(FONT_STATUS, cy), s);

    x -= STATUS_GAP + STATUS_AVATAR_R;
    st_avatar(x, cy, STATUS_AVATAR_R);
    x -= STATUS_AVATAR_R + STATUS_GAP + 4.0f;
    st_phone(x, cy, ic, up ? STATUS_ICON_A : 100);
    if (hit_box((int)x - 14, 0, 28, 38)) current_view = VIEW_PHONE;
    x -= 4.0f + STATUS_GAP + 24.0f;
    ico_battery_h((int)lroundf(x), cy - 5, bat_pct, ic, STATUS_ICON_A);
    float bw = 0.0f;
    if (SHOW_BATTERY_PCT) {
        snprintf(s, sizeof(s), "%d%%", bat_pct < 0 ? 0 : (bat_pct > 100 ? 100 : bat_pct));
        bw = text_wf(FONT_STATUS, s) + 6.0f;
        text_draw(FONT_STATUS, (int)lroundf(x - bw), text_top(FONT_STATUS, cy), s);
    }
    if (hit_box((int)(x - bw) - 4, 0, (int)bw + 44, 38)) open_charging();
    x -= bw + STATUS_GAP + 3.5f;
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
#if SS > 1
    /* Bilinear upsample of the 1x mask so thin strokes stay smooth on the 2x preview */
    for (int y = 0; y < px * SS; y++) {
        float v = (y + 0.5f) / SS - 0.5f;
        int iy = (int)floorf(v);
        float ty = v - iy;
        for (int x = 0; x < px * SS; x++) {
            float u = (x + 0.5f) / SS - 0.5f;
            int ix = (int)floorf(u);
            float tx = u - ix, a = 0.0f;
            for (int k = 0; k < 4; k++) {
                int sx = ix + (k & 1), sy = iy + (k >> 1);
                if (sx < 0 || sy < 0 || sx >= px || sy >= px) continue;
                a += m[sy * px + sx] * ((k & 1) ? tx : 1.0f - tx) * ((k >> 1) ? ty : 1.0f - ty);
            }
            if (a >= 1.0f) blend_px(x0 + x, y0 + y, col, (uint8_t)((a * alpha + 127.0f) / 255.0f));
        }
    }
#else
    for (int y = 0; y < px; y++) {
        const uint8_t *row = &m[y * px];
        for (int x = 0; x < px; x++) {
            uint32_t a = row[x];
            if (a) blend_px(x0 + x, y0 + y, col, (uint8_t)((a * alpha + 127) / 255));
        }
    }
#endif
}

/* Liquid glass: frosted backdrop, BMW-blue tinted body, curved sheen, lit rim (active = BMW blue). */
static void liquid_glass(int x, int y, int w, int h, int r, int active) {
    if (active) glass_body(x, y, w, h, r, COL_BMW_SKY, COL_BMW_DEEP, 205, COL_BMW_ICE, 235, 130, 1);
    else glass_body(x, y, w, h, r, 0xFF1C3566, 0xFF081430, 160, COL_BMW_ICE, 150, 34, 1);
}

/* ---- Album art: the phone's JPEG (or raw RGB) decoded once per change into art_rgb, then resampled
 * once per slot size into a cache the media view and the Home card draw from. Never per frame. ---- */
static uint8_t *art_rgb = NULL; /* square RGB888, art_n x art_n */
static int art_n = 0;
static uint32_t art_key = 0;    /* link + art_seq the cache was built from */
static uint32_t art_gen = 0;    /* bumps on every change, including "no art" */
static uint64_t art_t0 = 0;     /* fade-in start */
typedef struct { int s; uint32_t gen; uint32_t *px; } art_slot_t;
static art_slot_t art_slots[2];

static void art_sync(void) {
    uint32_t key = link_up() ? link_shm->art_seq * 2u + 1u : 0u;
    if (key == art_key) return;
    art_key = key;
    art_gen++;
    free(art_rgb);
    art_rgb = NULL;
    art_n = 0;
    if (!key) return;
    uint32_t fmt = link_shm->art_fmt, len = link_shm->art_len;
    int w = (int)link_shm->art_w, h = (int)link_shm->art_h;
    if (len == 0 || len > LINK_ART_BYTES) return;
    uint8_t *raw = malloc(len), *px = NULL;
    if (!raw) return;
    memcpy(raw, link_shm->art_data, len);
    if (fmt == LINK_ART_JPEG) {
        int n;
        px = stbi_load_from_memory(raw, (int)len, &w, &h, &n, 3);
    } else if (fmt == LINK_ART_RGB && w > 0 && h > 0 && (uint32_t)(w * h * 3) <= len) {
        px = malloc((size_t)w * h * 3);
        if (px) memcpy(px, raw, (size_t)w * h * 3);
    }
    free(raw);
    if (link_shm->art_seq * 2u + 1u != key) art_key = 0; /* replaced mid-copy: decode again next frame */
    if (!px || w < 8 || h < 8) { free(px); return; }
    int n = w < h ? w : h, ox = (w - n) / 2, oy = (h - n) / 2;
    art_rgb = malloc((size_t)n * n * 3);
    if (art_rgb) {
        for (int y = 0; y < n; y++) memcpy(&art_rgb[(size_t)y * n * 3], &px[((size_t)(y + oy) * w + ox) * 3], (size_t)n * 3);
        art_n = n;
        art_t0 = frame_ms;
    }
    if (fmt == LINK_ART_JPEG) stbi_image_free(px);
    else free(px);
}

/* The art resampled to an s x s logical slot (s*SS device px): area average when shrinking,
 * bilinear when growing. NULL when there is no art. */
static const uint32_t *art_scaled(int s) {
    if (!art_rgb) return NULL;
    art_slot_t *slot = art_slots[0].s == s || !art_slots[0].px ? &art_slots[0] : &art_slots[1];
    if (slot->s == s && slot->gen == art_gen && slot->px) return slot->px;
    int D = s * SS, n = art_n;
    if (slot->s != s) { free(slot->px); slot->px = NULL; }
    if (!slot->px) slot->px = malloc((size_t)D * D * 4);
    if (!slot->px) return NULL;
    slot->s = s;
    slot->gen = art_gen;
    float r = (float)n / (float)D;
    for (int dy = 0; dy < D; dy++) {
        for (int dx = 0; dx < D; dx++) {
            float acc[3] = {0, 0, 0};
            if (r > 1.0f) {
                float x0 = dx * r, x1 = x0 + r, y0 = dy * r, y1 = y0 + r, wsum = 0.0f;
                for (int sy = (int)y0; sy < n && sy < y1; sy++) {
                    float wy = fminf(y1, sy + 1.0f) - fmaxf(y0, (float)sy);
                    for (int sx = (int)x0; sx < n && sx < x1; sx++) {
                        float wgt = wy * (fminf(x1, sx + 1.0f) - fmaxf(x0, (float)sx));
                        const uint8_t *p = &art_rgb[((size_t)sy * n + sx) * 3];
                        acc[0] += p[0] * wgt; acc[1] += p[1] * wgt; acc[2] += p[2] * wgt;
                        wsum += wgt;
                    }
                }
                for (int k = 0; k < 3; k++) acc[k] /= wsum;
            } else {
                float fx = (dx + 0.5f) * r - 0.5f, fy = (dy + 0.5f) * r - 0.5f;
                if (fx < 0) fx = 0;
                if (fy < 0) fy = 0;
                int ix = (int)fx, iy = (int)fy, jx = ix + 1 < n ? ix + 1 : ix, jy = iy + 1 < n ? iy + 1 : iy;
                float tx = fx - ix, ty = fy - iy;
                const uint8_t *a = &art_rgb[((size_t)iy * n + ix) * 3], *b = &art_rgb[((size_t)iy * n + jx) * 3];
                const uint8_t *c = &art_rgb[((size_t)jy * n + ix) * 3], *d = &art_rgb[((size_t)jy * n + jx) * 3];
                for (int k = 0; k < 3; k++)
                    acc[k] = (a[k] + (b[k] - a[k]) * tx) * (1 - ty) + (c[k] + (d[k] - c[k]) * tx) * ty;
            }
            slot->px[(size_t)dy * D + dx] = 0xFF000000u | ((uint32_t)(acc[0] + 0.5f) << 16) |
                                           ((uint32_t)(acc[1] + 0.5f) << 8) | (uint32_t)(acc[2] + 0.5f);
        }
    }
    return slot->px;
}

static float art_fade(void) {
    float f = (float)(frame_ms - art_t0) / (float)MEDIA_ART_FADE_MS;
    return f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
}

/* Full-screen backdrop for Media / Telephone: deep black-blue with a soft glow; on Media the glow
 * is tinted from the album art (4x4 colour grid, bilinear), like iDrive's blurred cover background. */
static uint32_t view_bg[PW * PH];
static uint32_t view_bg_key = 0;

static uint32_t menu_bg_px(float fx, float fy) {
    float t = fy * fy * (3.0f - 2.0f * fy);
    uint32_t c = lerp_col(MENU_BG_TOP, MENU_BG_BOT, t);
    float gx = (fx - MENU_BG_GLOW_X) / MENU_BG_GLOW_RX, gy = (fy - MENU_BG_GLOW_Y) / MENU_BG_GLOW_RY;
    float g = expf(-(gx * gx + gy * gy) * 1.6f) * MENU_BG_GLOW_A;
    c = mix_px(c, MENU_BG_GLOW, (uint32_t)(g * 255.0f));
    float ex = 1.0f - fminf(fx, 1.0f - fx) / MENU_BG_EDGE_X, eb = 1.0f - (1.0f - fy) / MENU_BG_EDGE_B;
    ex = ex > 0.0f ? ex * ex * MENU_BG_EDGE_A : 0.0f;
    eb = eb > 0.0f ? eb * eb * MENU_BG_EDGE_BA : 0.0f;
    float e = 1.0f - (1.0f - ex) * (1.0f - eb);
    return mix_px(c, MENU_BG_EDGE, (uint32_t)(e * 255.0f));
}

static void build_view_bg(int media) {
    uint32_t key = media == 3 ? 4u : media == 2 ? 3u : media ? (0x80000000u | (art_rgb ? art_gen * 2u + 1u : 2u)) : 1u;
    if (key == view_bg_key) return;
    view_bg_key = key;
    float grid[4][4][3], avg[3] = {0, 0, 0};
    int have = 0;
    if (media == 1 && art_rgb) {
        int n = art_n;
        for (int gy = 0; gy < 4; gy++) {
            for (int gx = 0; gx < 4; gx++) {
                float sum[3] = {0, 0, 0};
                int cnt = 0;
                for (int y = gy * n / 4; y < (gy + 1) * n / 4; y += 2) {
                    for (int x = gx * n / 4; x < (gx + 1) * n / 4; x += 2) {
                        const uint8_t *p = &art_rgb[((size_t)y * n + x) * 3];
                        sum[0] += p[0]; sum[1] += p[1]; sum[2] += p[2]; cnt++;
                    }
                }
                /* Low saturation, dark: keep the hue, pull the luminance into MEDIA_BG_LUM_* */
                float r = sum[0] / cnt, g = sum[1] / cnt, bl = sum[2] / cnt, l = 0.3f * r + 0.59f * g + 0.11f * bl;
                float c[3] = {l + (r - l) * MEDIA_BG_SAT, l + (g - l) * MEDIA_BG_SAT, l + (bl - l) * MEDIA_BG_SAT};
                float lt = MEDIA_BG_LUM_MIN + (MEDIA_BG_LUM_MAX - MEDIA_BG_LUM_MIN) * (l / 255.0f);
                float k = lt / (l > 4.0f ? l : 4.0f);
                if (k > 3.0f) k = 3.0f;
                for (int q = 0; q < 3; q++) { grid[gy][gx][q] = c[q] * k; avg[q] += c[q] * k / 16.0f; }
            }
        }
        have = 1;
    }
    for (int y = 0; y < PH; y++) {
        float fy = (float)y / (float)(PH - 1);
        uint32_t base = media == 3 ? lerp_col(PHONE_BG_TOP, PHONE_BG_BOT, fy)
                      : media == 2 ? lerp_col(0xFF061226, 0xFF040B19, fy)
                      : have ? lerp_col(MEDIA_BG_NAVY_TOP, MEDIA_BG_NAVY_BOT, fy) : lerp_col(0xFF04060B, 0xFF0A0F1D, fy);
        for (int x = 0; x < PW; x++) {
            float fx = (float)x / (float)(PW - 1);
            uint32_t c = base;
            if (have) {
                /* Very blurred cover wash: the 4x4 grid, smoothstep-interpolated, heavier to the right */
                float gx = fx * 3.0f, gy = fy * 3.0f;
                int ix = (int)gx, iy = (int)gy;
                if (ix > 2) ix = 2;
                if (iy > 2) iy = 2;
                float tx = gx - ix, ty = gy - iy, rgb[3];
                tx = tx * tx * (3.0f - 2.0f * tx);
                ty = ty * ty * (3.0f - 2.0f * ty);
                for (int k = 0; k < 3; k++) {
                    float a = grid[iy][ix][k] + (grid[iy][ix + 1][k] - grid[iy][ix][k]) * tx;
                    float b = grid[iy + 1][ix][k] + (grid[iy + 1][ix + 1][k] - grid[iy + 1][ix][k]) * tx;
                    rgb[k] = a + (b - a) * ty;
                }
                float vy = (fy - 0.45f) / 0.35f;
                float w = (MEDIA_BG_WASH_L + (MEDIA_BG_WASH_R - MEDIA_BG_WASH_L) * fx) * (0.55f + 0.45f * expf(-vy * vy));
                /* Soft diagonal light streak from the upper left towards the centre */
                float px = fx * ((float)W / (float)H), sx0 = 0.30f * ((float)W / (float)H), sy0 = -0.12f;
                float dx = 0.62f, dy = 0.52f, len = sqrtf(dx * dx + dy * dy);
                float t = ((px - sx0) * dx + (fy - sy0) * dy) / (len * len);
                float ex = px - (sx0 + dx * t), ey = fy - (sy0 + dy * t), d2 = ex * ex + ey * ey;
                float along = t < 0.0f ? 0.0f : (t > 1.0f ? 0.0f : sinf(t * 3.14159f) * (1.15f - t));
                float st = along * expf(-d2 / (MEDIA_BG_STREAK_W * MEDIA_BG_STREAK_W)) * MEDIA_BG_STREAK_A;
                float bc[3] = {(float)((base >> 16) & 255), (float)((base >> 8) & 255), (float)(base & 255)}, o[3];
                for (int k = 0; k < 3; k++) {
                    float lit = avg[k] * 2.2f + 26.0f;
                    o[k] = bc[k] + (rgb[k] - bc[k]) * w;
                    o[k] += (lit - o[k]) * st;
                }
                float l = 0.3f * o[0] + 0.59f * o[1] + 0.11f * o[2];
                if (l > MEDIA_BG_KNEE) {
                    float nl = MEDIA_BG_KNEE + (l - MEDIA_BG_KNEE) * 0.35f;
                    for (int k = 0; k < 3; k++) o[k] *= nl / l;
                }
                for (int k = 0; k < 3; k++) o[k] = o[k] < 0 ? 0 : (o[k] > 255 ? 255 : o[k]);
                c = 0xFF000000u | ((uint32_t)o[0] << 16) | ((uint32_t)o[1] << 8) | (uint32_t)o[2];
            } else if (media == 3) {
                float ax = fx * ((float)W / (float)H), gx = (fx - 0.60f) * 1.3f, gy = fy - 0.45f;
                float g = expf(-(gx * gx + gy * gy) / 0.10f);
                c = mix_px(c, PHONE_BG_GLOW, (uint32_t)(g * PHONE_BG_GLOW_A * 255.0f));
                /* Streak: from the screen centre up towards the upper right */
                float sx0 = 0.50f * ((float)W / (float)H), sy0 = 0.62f, dx = 0.62f, dy = -0.50f, ll = dx * dx + dy * dy;
                float t = ((ax - sx0) * dx + (fy - sy0) * dy) / ll;
                float ex = ax - (sx0 + dx * t), ey = fy - (sy0 + dy * t);
                float along = t < -0.12f || t > 1.0f ? 0.0f : (t < 0.0f ? 1.0f + t / 0.12f : 1.0f - t * t);
                float st = along * expf(-(ex * ex + ey * ey) / (0.11f * 0.11f));
                c = mix_px(c, PHONE_BG_STREAK, (uint32_t)(st * PHONE_BG_STREAK_A * 255.0f));
                float e = 1.0f;
                e *= 1.0f - PHONE_BG_EDGE_L * expf(-fx / 0.08f);
                e *= 1.0f - PHONE_BG_EDGE_R * expf(-(1.0f - fx) / 0.06f);
                e *= 1.0f - PHONE_BG_EDGE_T * expf(-fy / 0.08f);
                e *= 1.0f - PHONE_BG_EDGE_B * expf(-(1.0f - fy) / 0.10f);
                c = mix_px(0xFF000000, c, (uint32_t)(e * 255.0f));
            } else if (media == 2) {
                c = menu_bg_px(fx, fy);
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
#define UNDERLINE_DY         15    /* underline centre below BAR_CY */
#define DOCK_SHOW_INDICATOR  0     /* iDrive X shows no underline under the active dock icon */
#define DOCK_TINT_ACTIVE     0     /* iDrive X keeps the active dock icon white */
#define UNDERLINE_THICKNESS  2.0f
#define UNDERLINE_GAP        2.0f
#define UNDERLINE_SPLIT_DX   72    /* blue/red split, from the "–" */

/* The volume controls drive the linked phone's media stream: the phone reports its level as
 * media_vol_pct, and a local change wins for VOL_HOLD_MS so a slow echo can't snap the slider back. */
#define VOL_HOLD_MS 1500u
static uint64_t vol_set_ms = 0;

static void volume_sync(void) {
    if (!link_up() || link_shm->media_vol_pct < 0) return;
    if (vol_set_ms && mono_ms() - vol_set_ms < VOL_HOLD_MS) return;
    volume_pct = link_shm->media_vol_pct;
}

static void volume_set(int pct) {
    volume_pct = pct;
    vol_set_ms = mono_ms();
    link_cmd("volume %d", pct);
}

/* 5 % steps, 0–100 */
static void volume_hits(int x0) {
    int d = 0;
    if (hit_box(x0 - CLIM_HIT_W / 2, BAR_HIT_Y, CLIM_HIT_W, BAR_HIT_H)) d = -5;
    if (hit_box(x0 + CLIM_PLUS_DX - CLIM_HIT_W / 2, BAR_HIT_Y, CLIM_HIT_W, BAR_HIT_H)) d = 5;
    if (!d) return;
    volume_sync();
    int pct = ((volume_pct + 2) / 5) * 5 + d;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    volume_set(pct);
}

/* Speaker: cone plus one or two sound waves by level, a cross when muted */
static void bar_speaker(float cx, float cy, int pct, uint32_t col, uint8_t a) {
    static const float p[][2] = {{-7.0f, -2.6f}, {-4.0f, -2.6f}, {0.0f, -6.6f}, {0.0f, 6.6f}, {-4.0f, 2.6f}, {-7.0f, 2.6f}, {-7.0f, -2.6f}};
    ico_polyline(cx, cy, p, 7, ICON_STROKE, col, a);
    if (pct <= 0) {
        draw_line_f(cx + 3.0f, cy - 3.0f, cx + 8.0f, cy + 3.0f, ICON_STROKE, col, a);
        draw_line_f(cx + 3.0f, cy + 3.0f, cx + 8.0f, cy - 3.0f, ICON_STROKE, col, a);
        return;
    }
    draw_ring_arc(cx + 0.5f, cy, 3.8f, ICON_STROKE, -45.0f, 90.0f, col, a);
    if (pct > 50) draw_ring_arc(cx + 0.5f, cy, 7.4f, ICON_STROKE, -50.0f, 100.0f, col, a);
}

/* Sun: ring with eight short rays */
static void bar_sun(float cx, float cy, uint32_t col, uint8_t a) {
    draw_ring_arc(cx, cy, 3.4f, ICON_STROKE, 0.0f, 360.0f, col, a);
    for (int i = 0; i < 8; i++) {
        float ang = (float)i * 0.785398f, c = cosf(ang), s = sinf(ang);
        draw_line_f(cx + c * 6.0f, cy + s * 6.0f, cx + c * 8.2f, cy + s * 8.2f, ICON_STROKE * 0.85f, col, a);
    }
}

static int brightness_pct(void) { return (brightness_level * 100 + 127) / 255; }

/* Passenger-side group repurposed as the display brightness control, in 10 % steps */
static void brightness_hits(int x0) {
    int pct = ((brightness_pct() + 5) / 10) * 10, d = 0;
    if (hit_box(x0 - CLIM_HIT_W / 2, BAR_HIT_Y, CLIM_HIT_W, BAR_HIT_H)) d = -10;
    if (hit_box(x0 + CLIM_PLUS_DX - CLIM_HIT_W / 2, BAR_HIT_Y, CLIM_HIT_W, BAR_HIT_H)) d = 10;
    if (!d) return;
    pct += d;
    if (pct < 10) pct = 10;
    if (pct > 100) pct = 100;
    write_brightness((pct * 255) / 100);
}

static void draw_climate_group(int x0, float temp, int right_side) {
    const float cy = (float)BAR_CY, sl = SIGN_LEN * 0.5f;
    draw_line_f(x0 - sl, cy, x0 + sl, cy, ICON_STROKE * 0.85f, COL_WHITE, ICON_ALPHA);
    char t[16];
    if (right_side) {
        snprintf(t, sizeof(t), "%d%%", brightness_pct());
        int tw = text_w(FONT_TEMP, t);
        text_draw_ca(FONT_TEMP, x0 + CLIM_TEMP_DX - tw / 2, text_top(FONT_TEMP, BAR_CY), t, text_styles[FONT_TEMP].col, TEMP_ALPHA);
        bar_sun((float)(x0 + CLIM_SEAT_DX), cy, COL_WHITE, ICON_ALPHA);
    } else {
        snprintf(t, sizeof(t), "%d%%", (int)temp);
        int tw = text_w(FONT_TEMP, t);
        text_draw_ca(FONT_TEMP, x0 + CLIM_TEMP_DX - tw / 2, text_top(FONT_TEMP, BAR_CY), t, text_styles[FONT_TEMP].col, TEMP_ALPHA);
        bar_speaker((float)(x0 + CLIM_SEAT_DX), cy, (int)temp, COL_WHITE, ICON_ALPHA);
    }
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

static void bar_settings(float cx, float cy, uint32_t col, uint8_t a) {
    /* outline gear: 8 teeth around a hub ring */
    const float k = BAR_K, ro = 8.0f * k, rr = 5.9f * k, d = 0.0174533f;
    float p[33][2];
    for (int i = 0; i < 8; i++) {
        float c = (i * 45.0f + 22.5f) * d;
        const float off[4] = {-15.0f * d, -8.5f * d, 8.5f * d, 15.0f * d}, rad[4] = {rr, ro, ro, rr};
        for (int j = 0; j < 4; j++) {
            p[i * 4 + j][0] = rad[j] * cosf(c + off[j]);
            p[i * 4 + j][1] = rad[j] * sinf(c + off[j]);
        }
    }
    p[32][0] = p[0][0]; p[32][1] = p[0][1];
    ico_polyline(cx, cy, p, 33, ICON_STROKE, col, a);
    draw_circle_f(cx + p[0][0], cy + p[0][1], ICON_STROKE * 0.5f, col, a);
    draw_ring_arc(cx, cy, 2.7f * k, ICON_STROKE, 0, 360, col, a);
}

static void bar_bike(float cx, float cy, uint32_t col, uint8_t a) {
    /* naked sports bike, side view, facing right: muscular tank into a sharp raised tail, exposed
     * engine below, upright bars, round headlight, no fairing */
    const float k = BAR_K, ox = cx - 0.4f * k, oy = cy - 1.3f * k;
    static const float tank[][2] = {{-8.8f, -2.8f}, {-3.4f, -1.2f}, {-1.2f, -3.0f}, {2.4f, -3.2f},
                                    {3.6f, -1.4f}, {1.2f, -0.2f}, {-4.4f, 0.0f}};
    static const float engine[][2] = {{-1.6f, 0.8f}, {2.4f, 0.6f}, {1.8f, 3.2f}, {-1.0f, 3.2f}};
    float pts[7][2];
    for (int i = 0; i < 7; i++) { pts[i][0] = ox + tank[i][0] * k; pts[i][1] = oy + tank[i][1] * k; }
    fill_poly_aa(pts, 7, col, a);
    for (int i = 0; i < 4; i++) { pts[i][0] = ox + engine[i][0] * k; pts[i][1] = oy + engine[i][1] * k; }
    fill_poly_aa(pts, 4, col, a);
    const float wy = oy + 4.2f * k, wr = 3.0f * k;
    draw_ring_arc(ox - 5.4f * k, wy, wr, ICON_STROKE, 0, 360, col, a);
    draw_ring_arc(ox + 5.8f * k, wy, wr, ICON_STROKE, 0, 360, col, a);
    draw_circle_f(ox - 5.4f * k, wy, 0.9f * k, col, a);
    draw_circle_f(ox + 5.8f * k, wy, 0.9f * k, col, a);
    draw_line_f(ox - 5.4f * k, wy, ox - 1.0f * k, oy + 2.4f * k, ICON_STROKE, col, a);
    draw_line_f(ox + 5.8f * k, wy, ox + 3.6f * k, oy - 2.8f * k, ICON_STROKE, col, a);
    draw_line_f(ox + 3.6f * k, oy - 2.8f * k, ox + 3.0f * k, oy - 4.6f * k, ICON_STROKE, col, a);
    draw_line_f(ox + 1.6f * k, oy - 4.8f * k, ox + 3.4f * k, oy - 4.6f * k, ICON_STROKE, col, a);
    draw_circle_f(ox + 5.2f * k, oy - 1.8f * k, 1.3f * k, col, a);
}

static void bar_more(float cx, float cy, uint32_t col, uint8_t a) {
    const float k = BAR_K;
    for (int b = -1; b <= 1; b++) draw_line_f(cx + (b * 8.6f - 1.6f) * k, cy, cx + (b * 8.6f + 1.6f) * k, cy, 3.8f * k, col, a);
}

/* Voice assistant mic button (voice_assist.h): 56 px circle, 24 px in from the right edge on the dock's
 * centre line, clear of the brightness stepper (its "+" ends at x 901) */
#define VA_BTN_R   28
#define VA_BTN_CX  (W - 24 - VA_BTN_R)
#define VA_BTN_CY  BAR_CY
#define VA_BTN_PAD 14 /* glow room around the circle */
static void va_button_paint(void);
static void va_button_hits(void);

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
/* No active state on Media: iDrive X shows the dock there without an indicator */
static int dock_active(int i) { return current_view != VIEW_MEDIA && current_view == dock_target(i) && i != 1 && i != 3; }
#define DOCK_ICON_X(i) (DOCK_CX + ((i) - DOCK_COUNT / 2) * DOCK_SPACING)

/* Dock layer, drawn onto whatever canvas is current (see dock_bake): the climate groups and dock
 * glyphs straight on the content; the screen-edge vignette darkens the background behind them. */
static void dock_render(void) {
    const float cy = (float)BAR_CY;
    volume_sync();
    draw_climate_group(CLIM_L_X, (float)volume_pct, 0);
    for (int i = 0; i < DOCK_COUNT; i++) {
        float cx = (float)DOCK_ICON_X(i);
        uint32_t col = dock_active(i) && DOCK_TINT_ACTIVE ? COL_BMW_ICE : COL_WHITE;
        uint8_t a = dock_active(i) ? 255 : ICON_ALPHA;
        switch (i) {
            case 0: bar_music(cx, cy, col, a); break;
            case 1: bar_nav(cx, cy, col, a); break;
            case 2: bar_phone(cx, cy, col, a); break;
            case 3: bar_home(cx, cy, col, a); break;
            case 4: bar_settings(cx, cy, col, a); break;
            case 5: bar_bike(cx, cy, col, a); break;
            default: bar_more(cx, cy, col, a); break;
        }
    }
    draw_climate_group(CLIM_R_X, 0.0f, 1);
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
    volume_sync();
    int k[4] = {current_view, volume_pct, brightness_level, current_view == VIEW_HOME};
    for (int i = 0; i < 4; i++) key = (key ^ (uint32_t)k[i]) * 16777619u;
    if (key != dock_key) { dock_bake(); dock_key = key; }
    if (fresh) memcpy(&dock_bd[BAR_TOP * SS * PW], &backbuf[BAR_TOP * SS * PW], (size_t)PW * DOCK_H * SS * 4);
    for (int k2 = 0; k2 < PW * DOCK_H * SS; k2++) {
        int o = BAR_TOP * SS * PW + k2;
        backbuf[o] = premul_over(dock_cache[k2], dock_bd[o]) | 0xFF000000u;
    }
    va_button_paint();
    float target = -1.0f;
    for (int i = 0; i < DOCK_COUNT; i++) if (dock_active(i)) target = (float)DOCK_ICON_X(i);
    float dt = dock_ind_ms ? (float)(frame_ms - dock_ind_ms) / 1000.0f : 0.016f;
    if (dt > 0.1f) dt = 0.1f;
    dock_ind_ms = frame_ms;
    if (target < 0.0f || !DOCK_SHOW_INDICATOR) { dock_ind_x = -1.0f; return; }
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
    if (!DOCK_SHOW_INDICATOR) return 0;
    for (int i = 0; i < DOCK_COUNT; i++) if (dock_active(i)) return fabsf((float)DOCK_ICON_X(i) - dock_ind_x) > 0.3f;
    return 0;
}

static void dock_hits(void) {
    volume_hits(CLIM_L_X);
    brightness_hits(CLIM_R_X);
    for (int i = 0; i < DOCK_COUNT; i++) {
        if (hit_box(DOCK_ICON_X(i) - DOCK_HIT_W / 2, BAR_HIT_Y, DOCK_HIT_W, BAR_HIT_H)) {
            current_view = dock_target(i);
            if (i == 1) map_full = 0;
        }
    }
    va_button_hits();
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

/* Cover art: a plain square, no shadow, sheen or border (as iDrive X). Without art: a flat dark
 * square with a thin grey note. fade: fade new art in after a track change. */
static void draw_album_art(int x, int y, int sz, int fade) {
    const uint32_t *px = art_scaled(sz);
    float a = px && fade ? art_fade() : 1.0f;
    if (!px || a < 1.0f) {
        fill_rounded_pill(x, y, sz, sz, MEDIA_ART_R, MEDIA_ART_EMPTY, 255);
        ico_note_thin(x + sz * 0.5f, y + sz * 0.5f, sz / 90.0f, MEDIA_NOTE_COL, 255);
    }
    if (!px) return;
    int X = x * SS, Y = y * SS, D = sz * SS;
    uint8_t al = (uint8_t)(a * 255.0f);
    for (int yy = 0; yy < D; yy++)
        for (int xx = 0; xx < D; xx++) blend_px(X + xx, Y + yy, px[yy * D + xx], al);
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

/* ---- Map search, as iDrive's "Address, location, point of interest": bare field row and keyboard on
 * the left, recent searches on the right, over a blurred blue wash of the map. The query goes to the
 * phone as "search <text>"; the phone resolves it and flies its map there. Landscape phone map only. ---- */
#define MS_MAX 60
#define MS_RECENT 6
#define MS_KW 41                 /* 10 keys + 9 gaps fill the left column (~42% of W) */
#define MS_KH 44
#define MS_GAP 2
#define MS_X1 (MS_X0 + 10 * MS_KW + 9 * MS_GAP)
#define MS_RX0 (MS_X1 + 24)      /* right column */
#define MS_RX1 870
#define MS_RH 46                 /* recent-search row pitch */
#define MS_KB_BOT 476            /* keyboard bottom, clear of the dock */
#define MS_KB_TOP (MS_KB_BOT - 6 * MS_KH - 5 * MS_GAP) /* backspace row */
#define MS_FIELD_CY (MS_KB_TOP - 48)
#define MS_LANG "EN"
#define MS_COL_HEAD 0xFF5AB0F0
#define MS_WASH_HI 0xFF2B4E78    /* upper right */
#define MS_WASH_LO 0xFF12233D    /* lower left */
#define MS_WASH_A 0.85f
#define MS_A_KEY 18              /* white 7% */
#define MS_A_DARK 51             /* black 20% */
#define MS_A_SPACE 31            /* white 12% */
#define MS_A_HELD 56             /* white 22% */
#define MS_A_LABEL 242
#define MS_REPEAT_DELAY 400
#define MS_REPEAT_MS 60
#define MS_DOUBLE_TAP_MS 400
enum { MS_K_SHIFT = 40, MS_K_SYM, MS_K_LANG, MS_K_SPACE, MS_K_OK, MS_K_BS };

static int map_search_open = 0;
static int ms_contacts = 0; /* the same overlay searching the phone's contacts */
static int ms_hits[LINK_MAX_CONTACTS];
static float ms_scroll = 0;
static char ms_query[MS_MAX + 1];
static int ms_len = 0;
static char ms_recent[MS_RECENT][MS_MAX + 1];
static int ms_recent_n = 0;
static int ms_shift = 0; /* 0 off, 1 one-shot, 2 caps lock */
static int ms_sym = 0;
static uint64_t ms_shift_ms = 0, ms_edit_ms = 0;
/* Keys fire on release inside the key they were pressed on. ms_press: that key (-2 = a press still
 * to be matched to a key this frame); ms_fire: the key released this frame; ms_tap: press and release
 * arrived in one input batch. */
static int ms_press = -1, ms_fire = -1, ms_tap = 0, ms_relx = 0, ms_rely = 0;
static uint64_t ms_press_ms = 0, ms_rep_ms = 0;
static int ms_repeated = 0, ms_fire_repeated = 0;
static uint32_t ms_bg[PW * PH];
static int ms_bg_valid = 0;
static int ms_demo = 0; /* APACHEOS_SEARCH: open without a phone (frame dumps) */

static void ico_search(float cx, float cy, float s, uint32_t col, uint8_t a) {
    draw_ring_arc(cx - s * 0.18f, cy - s * 0.18f, s * 0.52f, 2.2f, 0, 360, col, a);
    draw_line_f(cx + s * 0.20f, cy + s * 0.20f, cx + s * 0.72f, cy + s * 0.72f, 2.6f, col, a);
}

static void map_search_open_ui(void) {
    map_search_open = 1;
    ms_contacts = 0;
    ms_scroll = 0;
    ms_len = 0;
    ms_query[0] = '\0';
    ms_shift = ms_sym = 0;
    ms_press = -1;
    ms_bg_valid = 0;
    ms_edit_ms = frame_ms;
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
    force_full = 1;
}

/* Capitalise the first letter of the query and the one after ", " */
static int ms_autocap(void) {
    return ms_len == 0 || (ms_len >= 2 && ms_query[ms_len - 1] == ' ' && ms_query[ms_len - 2] == ',');
}

static void ms_type(char c) {
    if (ms_len >= MS_MAX || (c == ' ' && (ms_len == 0 || ms_query[ms_len - 1] == ' '))) return;
    if (c >= 'a' && c <= 'z' && (ms_shift || ms_autocap())) c = (char)(c - 32);
    ms_query[ms_len++] = c;
    ms_query[ms_len] = '\0';
    if (ms_shift == 1 && c != ' ') ms_shift = 0;
    ms_edit_ms = frame_ms;
}

static void ms_backspace(void) {
    if (!ms_len) return;
    ms_query[--ms_len] = '\0';
    ms_edit_ms = frame_ms;
}

static int ms_contains(const char *s, const char *q) {
    size_t n = strlen(q);
    for (; *s; s++)
        if (!strncasecmp(s, q, n)) return 1;
    return !n;
}

/* Blurred, blue-washed copy of the map, built once when search opens: 1/8 box-average, two box-blur
 * passes, bilinear back up, then the diagonal tint at MS_WASH_A. */
#define MS_SD 8
#define MS_SW (PW / MS_SD)
#define MS_SH (PH / MS_SD)
static float ms_small[2][MS_SW * MS_SH][3];

static void ms_build_bg(void) {
    for (int sy = 0; sy < MS_SH; sy++) {
        for (int sx = 0; sx < MS_SW; sx++) {
            float r = 0, g = 0, b = 0;
            for (int y = 0; y < MS_SD; y += 2) {
                const uint32_t *row = &backbuf[(sy * MS_SD + y) * PW + sx * MS_SD];
                for (int x = 0; x < MS_SD; x += 2) {
                    r += (row[x] >> 16) & 255; g += (row[x] >> 8) & 255; b += row[x] & 255;
                }
            }
            float *o = ms_small[0][sy * MS_SW + sx];
            const float k = 1.0f / ((MS_SD / 2) * (MS_SD / 2));
            o[0] = r * k; o[1] = g * k; o[2] = b * k;
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int axis = 0; axis < 2; axis++) {
            float (*src)[3] = ms_small[axis], (*dst)[3] = ms_small[!axis];
            for (int sy = 0; sy < MS_SH; sy++) {
                for (int sx = 0; sx < MS_SW; sx++) {
                    float acc[3] = {0, 0, 0};
                    for (int d = -2; d <= 2; d++) {
                        int x = axis ? sx : sx + d, y = axis ? sy + d : sy;
                        if (x < 0) x = 0; else if (x >= MS_SW) x = MS_SW - 1;
                        if (y < 0) y = 0; else if (y >= MS_SH) y = MS_SH - 1;
                        for (int c = 0; c < 3; c++) acc[c] += src[y * MS_SW + x][c];
                    }
                    for (int c = 0; c < 3; c++) dst[sy * MS_SW + sx][c] = acc[c] * 0.2f;
                }
            }
        }
    }
    const float hi[3] = {(MS_WASH_HI >> 16) & 255, (MS_WASH_HI >> 8) & 255, MS_WASH_HI & 255};
    const float lo[3] = {(MS_WASH_LO >> 16) & 255, (MS_WASH_LO >> 8) & 255, MS_WASH_LO & 255};
    for (int y = 0; y < PH; y++) {
        float v = ((float)y + 0.5f) / MS_SD - 0.5f;
        if (v < 0) v = 0; else if (v > MS_SH - 1) v = MS_SH - 1;
        int y0 = (int)v, y1 = y0 + 1 < MS_SH ? y0 + 1 : y0;
        float fy = v - y0;
        for (int x = 0; x < PW; x++) {
            float u = ((float)x + 0.5f) / MS_SD - 0.5f;
            if (u < 0) u = 0; else if (u > MS_SW - 1) u = MS_SW - 1;
            int x0 = (int)u, x1 = x0 + 1 < MS_SW ? x0 + 1 : x0;
            float fx = u - x0;
            float t = (1.0f - (float)x / PW + (float)y / PH) * 0.5f;
            uint32_t px = 0xFF000000u;
            for (int c = 0; c < 3; c++) {
                float a = ms_small[0][y0 * MS_SW + x0][c] + (ms_small[0][y0 * MS_SW + x1][c] - ms_small[0][y0 * MS_SW + x0][c]) * fx;
                float b = ms_small[0][y1 * MS_SW + x0][c] + (ms_small[0][y1 * MS_SW + x1][c] - ms_small[0][y1 * MS_SW + x0][c]) * fx;
                float m = a + (b - a) * fy, tint = hi[c] + (lo[c] - hi[c]) * t;
                int o = (int)(m * (1.0f - MS_WASH_A) + tint * MS_WASH_A + 0.5f);
                px |= (uint32_t)(o > 255 ? 255 : o) << (16 - 8 * c);
            }
            ms_bg[y * PW + x] = px;
        }
    }
}

static void ms_input_begin(void) {
    ms_fire = -1;
    ms_tap = 0;
    ms_fire_repeated = ms_repeated;
    if (touch_up_event) {
        if (touch_just_pressed && !touch_down) {
            ms_tap = 1;
            ms_relx = touch_x; ms_rely = touch_y;
        } else {
            /* A release batched with the next press reports the new point; the release was at the old one */
            ms_relx = touch_down ? prev_touch_x : touch_x;
            ms_rely = touch_down ? prev_touch_y : touch_y;
            ms_fire = ms_press;
        }
        ms_press = -1;
    }
    if (touch_just_pressed && touch_down) {
        ms_press = -2;
        ms_press_ms = ms_rep_ms = frame_ms;
        ms_repeated = 0;
    }
}

static int ms_in(int x, int y, int w, int h, int px, int py, int slop) {
    return px >= x - slop && px <= x + w + slop && py >= y - slop && py <= y + h + slop;
}

/* One flat key tile, lit while held. Returns 1 when it fires (on release inside it). */
static int ms_key(int id, int x, int y, int w, int h, uint32_t col, uint8_t a) {
    if (ms_press == -2 && ms_in(x, y, w, h, touch_x, touch_y, 0)) ms_press = id;
    int held = ms_press == id && touch_down && ms_in(x, y, w, h, touch_x, touch_y, 8);
    fill_rounded_pill(x, y, w, h, 2, held ? COL_WHITE : col, held ? MS_A_HELD : a);
    return (ms_fire == id && ms_in(x, y, w, h, ms_relx, ms_rely, 8)) || (ms_tap && ms_in(x, y, w, h, ms_relx, ms_rely, 0));
}

static void ms_label(int cx, int cy, const char *s) {
    text_draw_ca(FONT_BODY, cx - text_w(FONT_BODY, s) / 2, text_top(FONT_BODY, cy), s, COL_WHITE, MS_A_LABEL);
}

static void ms_ico_back(float cx, float cy) {
    draw_line_f(cx + 4.0f, cy - 8.0f, cx - 4.0f, cy, 1.5f, COL_WHITE, 242);
    draw_line_f(cx - 4.0f, cy, cx + 4.0f, cy + 8.0f, 1.5f, COL_WHITE, 242);
}

static void ms_ico_mic(float cx, float cy) {
    stroke_rounded(cx - 3.5f, cy - 9.0f, 7.0f, 11.0f, 3.5f, 1.5f, COL_WHITE, 230);
    draw_ring_arc(cx, cy - 1.5f, 6.0f, 1.5f, 0, 180, COL_WHITE, 230);
    draw_line_f(cx, cy + 4.5f, cx, cy + 8.0f, 1.5f, COL_WHITE, 230);
    draw_line_f(cx - 3.5f, cy + 8.0f, cx + 3.5f, cy + 8.0f, 1.5f, COL_WHITE, 230);
}

static void ms_ico_bs(float cx, float cy) {
    const float p[5][2] = {{cx - 10, cy}, {cx - 5, cy - 6}, {cx + 9, cy - 6}, {cx + 9, cy + 6}, {cx - 5, cy + 6}};
    for (int i = 0; i < 5; i++) draw_line_f(p[i][0], p[i][1], p[(i + 1) % 5][0], p[(i + 1) % 5][1], 1.5f, COL_WHITE, MS_A_LABEL);
    draw_line_f(cx - 1.0f, cy - 2.5f, cx + 4.0f, cy + 2.5f, 1.5f, COL_WHITE, MS_A_LABEL);
    draw_line_f(cx - 1.0f, cy + 2.5f, cx + 4.0f, cy - 2.5f, 1.5f, COL_WHITE, MS_A_LABEL);
}

static void ms_ico_shift(float cx, float cy, int filled, int lock, uint8_t a) {
    const float p[7][2] = {{cx, cy - 8}, {cx + 7, cy - 1}, {cx + 3.5f, cy - 1}, {cx + 3.5f, cy + 6},
                           {cx - 3.5f, cy + 6}, {cx - 3.5f, cy - 1}, {cx - 7, cy - 1}};
    if (filled) {
        fill_tri_aa(p[0][0], p[0][1], p[1][0], p[1][1], p[6][0], p[6][1], COL_WHITE, a);
        const float stem[4][2] = {{p[5][0], p[5][1] - 0.5f}, {p[2][0], p[2][1] - 0.5f}, {p[3][0], p[3][1]}, {p[4][0], p[4][1]}};
        fill_poly_aa(stem, 4, COL_WHITE, a);
    } else {
        for (int i = 0; i < 7; i++) draw_line_f(p[i][0], p[i][1], p[(i + 1) % 7][0], p[(i + 1) % 7][1], 1.5f, COL_WHITE, a);
    }
    if (lock) draw_line_f(cx - 3.5f, cy + 9.5f, cx + 3.5f, cy + 9.5f, 1.5f, COL_WHITE, a);
}

static void ms_ico_space(float cx, float cy) {
    draw_line_f(cx - 8, cy + 3, cx + 8, cy + 3, 1.5f, COL_WHITE, MS_A_LABEL);
    draw_line_f(cx - 8, cy + 3, cx - 8, cy - 1, 1.5f, COL_WHITE, MS_A_LABEL);
    draw_line_f(cx + 8, cy + 3, cx + 8, cy - 1, 1.5f, COL_WHITE, MS_A_LABEL);
}

static void ms_ico_clock(float cx, float cy) {
    draw_ring_arc(cx, cy, 7.5f, 1.5f, 0, 360, COL_WHITE, 230);
    draw_line_f(cx, cy, cx, cy - 4.5f, 1.5f, COL_WHITE, 230);
    draw_line_f(cx, cy, cx + 3.5f, cy, 1.5f, COL_WHITE, 230);
}

static void contact_search_open(void) {
    map_search_open_ui();
    ms_contacts = 1;
    force_full = 1;
}

static void contact_search_pick(int ci);

/* Contacts whose name holds the query, or whose number holds its digits */
static int ms_contact_hits(void) {
    char qd[MS_MAX + 1];
    int ql = 0, n = 0;
    for (const char *p = ms_query; *p; p++) if (*p >= '0' && *p <= '9') qd[ql++] = *p;
    qd[ql] = 0;
    int numq = ql && (int)strspn(ms_query, "0123456789+ -") == ms_len;
    for (uint32_t i = 0; i < link_shm->contact_count && i < LINK_MAX_CONTACTS; i++) {
        const link_contact_t *c = &link_shm->contacts[i];
        char name[48], d[24];
        LINK_TEXT(c->name, name);
        int dl = 0;
        for (const char *p = c->number; p < c->number + sizeof(c->number) && *p && dl < 23; p++)
            if (*p >= '0' && *p <= '9') d[dl++] = *p;
        d[dl] = 0;
        if (ms_contains(name, ms_query) || (numq && strstr(d, qd)))
            ms_hits[n++] = (int)i;
    }
    return n;
}

/* Right column while searching contacts: matches with their numbers, drag to scroll, tap to call */
static void render_contact_hits(int cy) {
    int n = ms_contact_hits();
    char hdr[32];
    if (ms_len) snprintf(hdr, sizeof(hdr), n == 1 ? "1 contact" : "%d contacts", n);
    else snprintf(hdr, sizeof(hdr), "All contacts");
    text_draw(FONT_SEARCH_HEAD, MS_RX0, text_top(FONT_SEARCH_HEAD, cy), hdr);
    const int ly0 = cy + 18, ly1 = MS_KB_BOT;
    if (!n) {
        text_draw_ca(FONT_BODY, MS_RX0, text_top(FONT_BODY, ly0 + MS_RH / 2), link_shm->contact_count ? "No matches" : "No contacts synced", COL_WHITE, 140);
        return;
    }
    float mx = (float)(n * MS_RH - (ly1 - ly0));
    if (mx < 0) mx = 0;
    if (touch_down && prev_touch_down && press_moved && press_x0 >= MS_RX0 && press_y0 >= ly0 && press_y0 < ly1)
        ms_scroll -= (float)(touch_y - prev_touch_y);
    static char last_q[MS_MAX + 1];
    if (strcmp(last_q, ms_query)) { ms_scroll = 0; snprintf(last_q, sizeof(last_q), "%s", ms_query); }
    if (ms_scroll < 0) ms_scroll = 0;
    if (ms_scroll > mx) ms_scroll = mx;
    clip_y0 = ly0 * SS; clip_y1 = ly1 * SS;
    int first = (int)ms_scroll / MS_RH;
    for (int k = first; k < n && k < first + (ly1 - ly0) / MS_RH + 2; k++) {
        const link_contact_t *c = &link_shm->contacts[ms_hits[k]];
        int ry = ly0 + k * MS_RH - (int)ms_scroll, rcy = ry + MS_RH / 2;
        char name[48], num[24];
        LINK_TEXT(c->name, name);
        LINK_TEXT(c->number, num);
        draw_icon(c->fav ? ICON_PH_FAV : ICON_PH_CARD, MS_RX0 + 9, rcy, c->fav ? 0xFF4FA3FF : COL_WHITE, 230);
        int nw = num[0] && name[0] ? text_w(FONT_PH_META, num) : 0;
        text_clip_x1 = MS_RX1 - (nw ? nw + 16 : 0); text_fade_w = 16;
        text_draw_c(FONT_BODY, MS_RX0 + 34, text_top(FONT_BODY, rcy), name[0] ? name : num, COL_WHITE);
        text_clip_x1 = 1 << 30; text_fade_w = 0;
        if (nw) text_draw_ca(FONT_PH_META, MS_RX1 - nw, text_top(FONT_PH_META, rcy), num, COL_WHITE, 150);
        fill_rect_alpha(MS_RX0 + 34, ry + MS_RH - 1, MS_RX1 - MS_RX0 - 34, 1, COL_WHITE, 20);
        if (press_y0 >= ly0 && press_y0 < ly1 && tap_box(MS_RX0, ry, MS_RX1 - MS_RX0, MS_RH - 1) && num[0]) {
            link_cmd("dial %s", num);
            map_search_open = 0;
            force_full = 1;
            break;
        }
    }
    clip_y0 = 0; clip_y1 = PH;
}

static void render_map_search(void) {
    if (ms_contacts ? !link_up() : (!mirror_live() && !ms_demo)) { map_search_open = 0; force_full = 1; }
    if (!ms_bg_valid) { ms_build_bg(); ms_bg_valid = 1; }
    memcpy(backbuf, ms_bg, sizeof(ms_bg));
    ms_input_begin();
    const int cy = MS_FIELD_CY;

    /* Field row: back chevron, bare text, mic */
    ms_ico_back(MS_X0 + 6, cy);
    if (tap_box(MS_X0 - 16, cy - 24, 48, 48)) { map_search_open = 0; force_full = 1; return; }
    const int tx = MS_X0 + 34, tmax = MS_X1 - 40 - tx;
    if (ms_len) {
        /* Keep the caret end in view for long queries */
        const char *shown = ms_query;
        while (*shown && text_w(FONT_BODY, shown) > tmax) shown++;
        text_draw_c(FONT_BODY, tx, text_top(FONT_BODY, cy), shown, COL_WHITE);
        if ((frame_ms - ms_edit_ms) / 500 % 2 == 0) {
            float cx = tx + text_wf(FONT_BODY, shown) + 2.0f;
            draw_line_f(cx, cy - 10, cx, cy + 10, 1.5f, COL_WHITE, 255);
        }
    } else {
        text_draw_ca(FONT_SEARCH_HINT, tx, text_top(FONT_SEARCH_HINT, cy), ms_contacts ? "Name or number" : "Address, location, point of interest", COL_WHITE, 191);
    }
    ms_ico_mic(MS_X1 - 12, cy);
    if (tap_box(MS_X1 - 34, cy - 24, 44, 48)) {
        snprintf(toast_app, sizeof(toast_app), ms_contacts ? "Telephone" : "Maps");
        snprintf(toast_title, sizeof(toast_title), "Voice search coming soon");
        toast_text[0] = '\0';
        toast_start = frame_ms;
        toast_until = frame_ms + 3000;
    }

    /* Keyboard: backspace above the "0" key, four character rows, then the function row */
    static const char *letters[4] = {"1234567890", "qwertyuiop", "asdfghjkl@", "zxcvbnm,.?"};
    static const char *symbols[4] = {"1234567890", "-/:;()&#+'", "\"!%*=_$~<>", "[]{}|\\^,.?"};
    const char **rows = ms_sym ? symbols : letters;
    const int pitch = MS_KW + MS_GAP, rp = MS_KH + MS_GAP;
    int y = MS_KB_TOP, bx = MS_X0 + 9 * pitch;
    int bs = ms_key(MS_K_BS, bx, y, MS_KW, MS_KH, 0xFF000000, MS_A_DARK);
    ms_ico_bs(bx + MS_KW * 0.5f, y + MS_KH * 0.5f);
    if (ms_press == MS_K_BS && touch_down && ms_in(bx, y, MS_KW, MS_KH, touch_x, touch_y, 8) &&
        frame_ms - ms_press_ms >= MS_REPEAT_DELAY && frame_ms - ms_rep_ms >= MS_REPEAT_MS) {
        ms_backspace();
        ms_rep_ms = frame_ms;
        ms_repeated = 1;
    }
    if (bs && !(ms_fire == MS_K_BS && ms_fire_repeated)) ms_backspace();

    char lab[2] = {0, 0};
    for (int r = 0; r < 4; r++) {
        int ky = y + (r + 1) * rp;
        for (int i = 0; i < 10; i++) {
            int kx = MS_X0 + i * pitch;
            char c = rows[r][i];
            int f = ms_key(r * 10 + i, kx, ky, MS_KW, MS_KH, COL_WHITE, MS_A_KEY);
            lab[0] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
            ms_label(kx + MS_KW / 2, ky + MS_KH / 2, lab);
            if (f) ms_type(c);
        }
    }

    int ky = y + 5 * rp, kcy = ky + MS_KH / 2;
    if (ms_key(MS_K_SHIFT, MS_X0, ky, MS_KW, MS_KH, 0xFF000000, MS_A_DARK) && !ms_sym) {
        if (ms_shift == 2) ms_shift = 0;
        else if (ms_shift == 1 && frame_ms - ms_shift_ms < MS_DOUBLE_TAP_MS) ms_shift = 2;
        else ms_shift = !ms_shift;
        ms_shift_ms = frame_ms;
    }
    ms_ico_shift(MS_X0 + MS_KW * 0.5f, kcy, !ms_sym && (ms_shift || ms_autocap()), !ms_sym && ms_shift == 2, ms_sym ? 90 : MS_A_LABEL);
    if (ms_key(MS_K_SYM, MS_X0 + pitch, ky, MS_KW, MS_KH, 0xFF000000, MS_A_DARK)) ms_sym = !ms_sym;
    ms_label(MS_X0 + pitch + MS_KW / 2, kcy, ms_sym ? "ABC" : "!?%");
    ms_key(MS_K_LANG, MS_X0 + 2 * pitch, ky, MS_KW, MS_KH, 0xFF000000, MS_A_DARK);
    ms_label(MS_X0 + 2 * pitch + MS_KW / 2, kcy, MS_LANG);
    const int sx = MS_X0 + 3 * pitch, sw = 5 * MS_KW + 4 * MS_GAP;
    if (ms_key(MS_K_SPACE, sx, ky, sw, MS_KH, COL_WHITE, MS_A_SPACE)) ms_type(' ');
    ms_ico_space(sx + sw * 0.5f, kcy);
    const int ox = MS_X0 + 8 * pitch, ow = 2 * MS_KW + MS_GAP;
    int ok = ms_key(MS_K_OK, ox, ky, ow, MS_KH, 0xFF000000, MS_A_DARK);
    ms_label(ox + ow / 2, kcy, "OK");
    if (ms_press == -2) ms_press = -1;
    if (ok && ms_contacts) {
        int n = ms_contact_hits();
        if (n) contact_search_pick(ms_hits[0]);
        return;
    }
    if (ok) { map_search_submit(ms_query); return; }
    if (ms_contacts) { render_contact_hits(cy); return; }

    /* Recent searches (filtered by the query while typing) */
    text_draw(FONT_SEARCH_HEAD, MS_RX0, text_top(FONT_SEARCH_HEAD, cy), "Recent searches");
    int n = 0;
    for (int i = 0; i < ms_recent_n; i++) {
        if (!ms_contains(ms_recent[i], ms_query)) continue;
        int ry = cy + 18 + n++ * MS_RH, rcy = ry + MS_RH / 2;
        ms_ico_clock(MS_RX0 + 9, rcy);
        text_clip_x1 = MS_RX1; text_fade_w = 16;
        text_draw_c(FONT_BODY, MS_RX0 + 34, text_top(FONT_BODY, rcy), ms_recent[i], COL_WHITE);
        text_clip_x1 = 1 << 30; text_fade_w = 0;
        fill_rect_alpha(MS_RX0 + 34, ry + MS_RH - 1, MS_RX1 - MS_RX0 - 34, 1, COL_WHITE, 20);
        if (tap_box(MS_RX0, ry, MS_RX1 - MS_RX0, MS_RH)) { map_search_submit(ms_recent[i]); return; }
    }
    if (!n) text_draw_ca(FONT_BODY, MS_RX0, text_top(FONT_BODY, cy + 18 + MS_RH / 2), ms_recent_n ? "No matches" : "No recent searches", COL_WHITE, 140);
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
        map_recentre_button(672, 416);
        glass_button(888, 416, 48, 40, 10);
        ico_search(890 + 22, 434, 9.0f, COL_WHITE, 245);
        if (hit_box(888, 416, 48, 40)) map_search_open_ui();
    } else {
        glass_button(672, 416, 168, 40, 10);
        ico_nav_arrow(696, 436, 7.0f, 0.785f, COL_WHITE, 245);
        text_draw(FONT_BUTTON, 712, text_top(FONT_BUTTON, 436), live_map ? "Centre map" : "Centre vehicle");
        if (hit_box(672, 416, 168, 40)) {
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
    ico_fullscreen(968, 436, 0, COL_WHITE);
    if (hit_box(944, 416, 48, 40)) { map_full = 1; map_last_layout = -1; }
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
                 (map_recentre_shown() && press_y0 >= 528 && press_x0 >= 420 && press_x0 <= 604) ||
                 (press_x0 >= VA_BTN_CX - VA_BTN_R - 4 && press_y0 >= VA_BTN_CY - VA_BTN_R - 4);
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
    va_button_paint();
    va_button_hits();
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
    draw_album_art(384, y + 16, 88, 0);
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
        h = fnv(h, &art_gen, sizeof(art_gen));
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
#define HOME_LIQUID_MS 40 /* idle Home redraws only the cards' liquid, at 25 fps */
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

static void render_home(void) {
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

/* SPORT VIEW: M Vitals telemetry pages (Engine / Thermals), live from RTR Dash */
#define MV_BG       0xFF030509
#define MV_PANEL    0xFF101216
#define MV_EMPTY    0xFF19202C
#define MV_REDZONE  0xFF58222D
#define MV_PEAK     0xFFD6303B
#define MV_TRACK    0xFF4B4E54
#define MV_TRACK_LO 0xFF34373D
#define MV_RULE     0xFF818286
#define MV_SEP      0xFF07090D
#define MV_TICKTXT  0xFFC9CDD4
#define MV_CAPSTXT  0xFFB7BBC3
#define MV_STRIP    0xFF121619
#define MV_TAB_RED  0xFFC3252B
#define MV_HDR_ICE  0xFF87BCF3
#define MV_HDR_BLUE 0xFF3D5A99
#define MV_HDR_RED  0xFFE43235

typedef struct {
    const char *label, *unit, *vfmt;
    float lo, hi, red, disp;
    int segs, majors, dec;
} mv_gauge;

typedef uint32_t (*mv_shade_fn)(float t);

static int mv_tab = 0;
static float mv_peak[2], mv_pk_kw, mv_pk_nm;

static uint32_t mv_shade_big(float t) {
    if (t < 0.4f) return lerp_col(0xFF2366DB, 0xFF3C9BFF, t / 0.4f);
    if (t < 0.85f) return lerp_col(0xFF3C9BFF, 0xFF4893FB, (t - 0.4f) / 0.45f);
    return lerp_col(0xFF4893FB, 0xFF6F7FF2, (t - 0.85f) / 0.15f);
}

static uint32_t mv_shade_small(float t) {
    if (t < 0.6f) return lerp_col(0xFF1F5FD0, 0xFF4F86F2, t / 0.6f);
    return lerp_col(0xFF4F86F2, 0xFF9A8EF0, (t - 0.6f) / 0.4f);
}

/* Parallelogram x0..x1 at the bottom edge, leaning right by sk at the top; shade() spans x0..x1 */
static void mv_skew(float x0, float x1, float y, float h, float sk, uint32_t col, mv_shade_fn shade, uint8_t a) {
    if (x1 - x0 < 0.05f) return;
    int Y0 = (int)floorf(y * SS), Y1 = (int)ceilf((y + h) * SS);
    for (int yy = Y0; yy < Y1; yy++) {
        float fy = ((float)yy + 0.5f) / SS;
        float vy = fminf(fminf(fy - y, y + h - fy) * SS + 0.5f, 1.0f);
        if (vy <= 0.0f) continue;
        float off = sk * (y + h - fy) / h;
        float L = (x0 + off) * SS, R = (x1 + off) * SS;
        for (int xx = (int)floorf(L); xx < (int)ceilf(R); xx++) {
            float cov = (fminf((float)xx + 1.0f, R) - fmaxf((float)xx, L)) * vy;
            if (cov <= 0.0f) continue;
            uint32_t c = col;
            if (shade) {
                float t = ((float)xx + 0.5f - L) / (R - L);
                c = shade(t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t));
            }
            blend_px(xx, yy, c, (uint8_t)(fminf(cov, 1.0f) * a));
        }
    }
}

static int mv_caps(int st, int x, int y, const char *s, uint32_t col, float track, int draw) {
    float cx = (float)x;
    char ch[2] = {0, 0};
    for (const char *p = s; *p; p++) {
        ch[0] = *p;
        if (draw) text_draw_c(st, (int)lroundf(cx), y, ch, col);
        cx += text_wf(st, ch) + (p[1] ? track : 0.0f);
    }
    return (int)lroundf(cx - (float)x);
}

static void mv_caps_center(int st, int cx, int cy, const char *s, uint32_t col, float track) {
    int w = mv_caps(st, 0, 0, s, col, track, 0);
    mv_caps(st, cx - w / 2, text_top(st, cy), s, col, track, 1);
}

/* Value + unit sharing a baseline, right-aligned to rx */
static void mv_value_unit(int stv, int stu, int rx, int cy, const char *v, const char *u) {
    int uw = text_w(stu, u), vw = text_w(stv, v), gap = 5;
    int vy = text_top(stv, cy);
    float base = (float)vy + text_styles[stv].px * TEXT_ASCENT_EM;
    int uy = (int)lroundf(base - text_styles[stu].px * TEXT_ASCENT_EM);
    text_draw_c(stv, rx - uw - gap - vw, vy, v, COL_WHITE);
    text_draw_c(stu, rx - uw, uy, u, text_styles[stu].col);
}

/* Panel top edge: ice / blue / red key and a thin rule */
static void mv_header(int x, int y, int w) {
    fill_rect(x, y, 14, 3, MV_HDR_ICE);
    fill_rect(x + 16, y, 14, 3, MV_HDR_BLUE);
    fill_rect(x + 32, y, 8, 3, MV_HDR_RED);
    fill_tri_aa((float)(x + 40), (float)y, (float)(x + 44), (float)y, (float)(x + 40), (float)(y + 3), MV_HDR_RED, 255);
    fill_rect(x + 48, y + 1, w - 48, 1, MV_RULE);
}

static float mv_clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static void mv_big(int px, int py, int pw, const mv_gauge *g, float v, float peak) {
    fill_rect(px, py, pw, 180, MV_PANEL);
    mv_header(px, py - 4, pw);
    text_draw_c(FONT_MV_LABEL, px + 14, text_top(FONT_MV_LABEL, py + 28), g->label, COL_WHITE);
    char vb[24];
    snprintf(vb, sizeof(vb), g->vfmt, (double)(v * g->disp));
    mv_value_unit(FONT_MV_VALUE, FONT_MV_UNIT, px + pw - 14, py + 32, vb, g->unit);

    const float bx0 = (float)(px + 14), bx1 = (float)(px + pw - 24), by = (float)(py + 62), bh = 52.0f, sk = 11.0f;
    const float span = bx1 - bx0;
#define MV_X(val) (bx0 + (mv_clampf((val), g->lo, g->hi) - g->lo) / (g->hi - g->lo) * span)
    float xv = MV_X(v), xr = MV_X(g->red), xp = MV_X(peak);
    mv_skew(bx0, bx1, by, bh, sk, MV_EMPTY, NULL, 255);
    mv_skew(xr, bx1, by, bh, sk, MV_REDZONE, NULL, 255);
    mv_skew(bx0, xv, by, bh, sk, 0, mv_shade_big, 255);
    for (int i = 1; i < g->segs; i++) {
        float xs = bx0 + span * (float)i / (float)g->segs;
        draw_line_f(xs, by + bh, xs + sk, by, 1.6f, MV_SEP, 255);
    }
    /* Peak hold: a red trace along the top that drops at the highest value seen */
    draw_line_f(bx0 + sk + 2.0f, by + 1.5f, xp + sk, by + 1.5f, 3.0f, MV_PEAK, 255);
    draw_line_f(xp + sk, by + 1.5f, xp + sk * 0.55f, by + bh * 0.45f, 3.0f, MV_PEAK, 255);
    draw_line_f(xr + sk, by - 11.0f, xr + sk, by - 4.0f, 2.0f, MV_PEAK, 255);
    /* Needle */
    float ext = 5.0f, ex = sk * ext / bh;
    draw_line_f(xv - ex, by + bh + ext, xv + sk + ex, by - ext, 3.5f, COL_WHITE, 255);

    /* Scale */
    for (int k = 0; k <= g->majors; k++) {
        float xt = bx0 + span * (float)k / (float)g->majors;
        fill_rect((int)lroundf(xt) - 1, (int)(by + bh) + 6, 2, 8, COL_WHITE);
        if (k < g->majors) fill_rect((int)lroundf(xt + span / (float)g->majors * 0.5f), (int)(by + bh) + 6, 1, 4, 0xFF8A8F99);
        float val = g->lo + (g->hi - g->lo) * (float)k / (float)g->majors;
        char lb[16];
        snprintf(lb, sizeof(lb), "%.*f", g->dec, (double)val);
        uint32_t lc = (k > 0 && val >= g->red - 1e-4f) || k == g->majors ? MV_PEAK : MV_TICKTXT;
        if (k == g->majors && g->red >= g->hi) lc = MV_TICKTXT;
        text_center_c(FONT_MV_TICK, (int)lroundf(xt), text_top(FONT_MV_TICK, (int)(by + bh) + 28), lb, lc);
    }
#undef MV_X
}

static void mv_small(int x, int y, int w, const char *label, const char *unit, float lo, float hi, int majors,
                     float v, float peak) {
    mv_caps(FONT_MV_CAPS, x, text_top(FONT_MV_CAPS, y), label, MV_CAPSTXT, 2.2f, 1);
    char vb[16];
    if (hi - lo <= 20.0f) snprintf(vb, sizeof(vb), "%.1f", (double)v); /* kW and Nm on a 160 cc engine */
    else snprintf(vb, sizeof(vb), "%d", (int)lroundf(v));
    mv_value_unit(FONT_MV_SVAL, FONT_MV_UNIT, x + w, y - 2, vb, unit);

    const float bx0 = (float)x, bx1 = (float)(x + w - 12), by = (float)(y + 16), bh = 20.0f, sk = 12.0f;
    const float span = bx1 - bx0;
    float xv = bx0 + (mv_clampf(v, lo, hi) - lo) / (hi - lo) * span;
    float xp = bx0 + (mv_clampf(peak, lo, hi) - lo) / (hi - lo) * span;
    mv_skew(bx0, bx1, by, bh, sk, MV_TRACK, NULL, 255);
    mv_skew(bx0, xp, by, bh, sk, MV_TRACK_LO, NULL, 255);
    mv_skew(bx0, xv - 7.0f, by, bh, sk, 0, mv_shade_small, 255);
    mv_skew(xv - 4.0f, xv, by, bh, sk, COL_WHITE, NULL, 255);
    draw_line_f(bx0 + sk, by + 1.0f, xp + sk, by + 1.0f, 2.5f, MV_PEAK, 255);
    draw_line_f(xp + sk, by + 1.0f, xp + 1.0f, by + bh, 2.5f, MV_PEAK, 255);
    fill_rect(x, (int)(by + bh) + 1, w, 2, COL_WHITE);
    for (int k = 0; k <= majors; k++) {
        float xt = k == majors ? (float)(x + w - 1) : bx0 + (float)(w - 1) * (float)k / (float)majors;
        fill_rect((int)lroundf(xt), (int)(by + bh) + 3, 1, 4, COL_WHITE);
        char lb[16];
        snprintf(lb, sizeof(lb), "%d", (int)lroundf(lo + (hi - lo) * (float)k / (float)majors));
        int tw = text_w(FONT_MV_TICK, lb);
        int lx = k == 0 ? x : (k == majors ? x + w - tw : (int)lroundf(xt) - tw / 2);
        text_draw_c(FONT_MV_TICK, lx, text_top(FONT_MV_TICK, (int)(by + bh) + 16), lb, COL_WHITE);
    }
}

static void mv_speed_card(int x, int y, int w, int h, float spd, const char *gear) {
    fill_rect(x, y, w, h, MV_PANEL);
    mv_header(x, y - 4, w);
    text_draw_c(FONT_MV_LABEL, x + 14, text_top(FONT_MV_LABEL, y + 28), "Speed", COL_WHITE);
    char sb[8];
    snprintf(sb, sizeof(sb), "%d", (int)lroundf(spd));
    int cy = y + 92;
    int vy = text_top(FONT_MV_SPEED, cy);
    text_draw_c(FONT_MV_SPEED, x + 16, vy, sb, COL_WHITE);
    float base = (float)vy + text_styles[FONT_MV_SPEED].px * TEXT_ASCENT_EM;
    text_draw(FONT_MV_UNIT, x + 22 + text_w(FONT_MV_SPEED, sb),
              (int)lroundf(base - text_styles[FONT_MV_UNIT].px * TEXT_ASCENT_EM), "km/h");
    int gw = text_w(FONT_MV_GEAR, gear);
    text_draw_c(FONT_MV_GEAR, x + w - 14 - gw, text_top(FONT_MV_GEAR, cy - 4), gear, 0xFFCBCFD8);
}

static void render_sport(float temp_c) {
    (void)temp_c;
#define MV_TABS 2
    static const char *tabs[MV_TABS] = {"ENGINE", "THERMALS"};
    static const int tab_w[MV_TABS] = {118, 124};
    /* Ranges from the owner's manual: 114 km/h top speed, the rpm band turns red at 9000 */
    static const mv_gauge pages[MV_TABS][2] = {
        {{"Speed", "km/h", "%.0f", 0.0f, 140.0f, 120.0f, 1.0f, 14, 7, 0},
         {"RPM", "rpm", "%.0f", 0.0f, 12.0f, 9.0f, 1000.0f, 24, 12, 0}},
        {{"Engine temperature", "\xC2\xB0" "C", "%.0f", 40.0f, 130.0f, 115.0f, 1.0f, 18, 9, 0},
         {"Battery voltage", "V", "%.1f", 10.0f, 16.0f, 15.0f, 1.0f, 18, 6, 0}},
    };

    /* Live from RTR Dash; zeros while there is no bike link */
    const link_shm_t *b = bike_live();
    float spd = b ? (float)b->bike_speed_kmh : 0.0f;
    float rpm = b ? (float)b->bike_rpm / 1000.0f : 0.0f;
    float kw = b ? b->bike_kw : 0.0f;
    float nm = b ? b->bike_nm : 0.0f;
    char gb[8];
    if (!b || b->bike_gear < 0) snprintf(gb, sizeof(gb), "-");
    else if (b->bike_gear == 0) snprintf(gb, sizeof(gb), "N");
    else snprintf(gb, sizeof(gb), "%d", b->bike_gear);
    float vals[MV_TABS][2] = {
        {spd, rpm},
        {b ? (float)b->bike_temp_c : 0.0f, b ? b->bike_batt_v : 0.0f},
    };

    int prev_tab = mv_tab;

    /* Frame */
    fill_rounded_pill(24, 48, 976, 458, 16, MV_BG, 248);

    /* Tabs */
    int tx = 80;
    for (int i = 0; i < MV_TABS; i++) {
        int w = tab_w[i];
        if (i == mv_tab) {
            fill_rounded_grad(tx, 50, w, 40, 0, MV_BG, 0xFF3A1216, 255);
            fill_rect(tx, 87, w, 3, MV_TAB_RED);
        }
        mv_caps_center(FONT_MV_TAB, tx + w / 2, 70, tabs[i], i == mv_tab ? COL_WHITE : MV_TICKTXT, 1.4f);
        if (i > 0 && i != mv_tab && i - 1 != mv_tab) fill_rect(tx, 60, 1, 20, 0xFF2A2E36);
        if (hit_box(tx, 46, w, 48)) mv_tab = i;
        tx += w;
    }
    fill_rect(24, 90, 976, 1, 0xFF1C2027);
    {
        const char *st = b ? "LIVE FROM RTR DASH" : "NO BIKE DATA";
        int w = mv_caps(FONT_MV_TAB, 0, 0, st, MV_TICKTXT, 1.4f, 0);
        if (b) fill_rounded_pill(984 - w - 16, 66, 8, 8, 4, 0xFF2EE87A, 255);
        mv_caps(FONT_MV_TAB, 984 - w, text_top(FONT_MV_TAB, 70), st, b ? COL_WHITE : MV_TICKTXT, 1.4f, 1);
    }

    /* Left rail: previous page */
    draw_line_f(57.0f, 268.0f, 49.0f, 278.0f, 2.6f, MV_PEAK, 255);
    draw_line_f(49.0f, 278.0f, 57.0f, 288.0f, 2.6f, MV_PEAK, 255);
    if (hit_box(28, 240, 48, 76)) mv_tab = (mv_tab + MV_TABS - 1) % MV_TABS;

    /* Main gauges */
    const mv_gauge *pg = pages[mv_tab];
    for (int i = 0; i < 2; i++) {
        float v = vals[mv_tab][i];
        if (v > mv_peak[i]) mv_peak[i] = v;
        int py = i == 0 ? 102 : 290;
        mv_big(80, py, 620, &pg[i], v, mv_peak[i]);
        if (hit_box(80, py, 620, 176)) mv_peak[i] = v;
    }

    /* Right column */
    mv_speed_card(712, 102, 278, 148, spd, gb);
    if (kw > mv_pk_kw) mv_pk_kw = kw;
    if (nm > mv_pk_nm) mv_pk_nm = nm;
    mv_small(712, 286, 276, "POWER", "kW", 0.0f, 15.0f, 3, kw, mv_pk_kw);
    mv_small(712, 386, 276, "TORQUE", "Nm", 0.0f, 16.0f, 4, nm, mv_pk_nm);
    if (hit_box(712, 266, 278, 190)) { mv_pk_kw = kw; mv_pk_nm = nm; }

    /* Bottom strip */
    fill_rounded_pill(24, 474, 976, 32, 14, MV_STRIP, 255);
    fill_rect(24, 474, 976, 16, MV_STRIP);
    fill_rect(24, 474, 976, 1, 0xFF262B33);
    static const char *strip[3] = {"NEXT PAGE", "PREVIOUS PAGE", "SETTINGS"};
    for (int i = 0; i < 3; i++) {
        int sx = 24 + i * 325;
        if (i > 0) fill_rect(sx, 481, 1, 18, 0xFF2A2F36);
        mv_caps_center(FONT_MV_TAB, sx + 162, 490, strip[i], MV_TICKTXT, 1.6f);
    }
    if (hit_box(24, 474, 325, 32)) mv_tab = (mv_tab + 1) % MV_TABS;
    if (hit_box(349, 474, 325, 32)) mv_tab = (mv_tab + MV_TABS - 1) % MV_TABS;
    if (hit_box(674, 474, 326, 32)) current_view = VIEW_SYSTEM;

    if (mv_tab != prev_tab) {
        mv_peak[0] = vals[mv_tab][0];
        mv_peak[1] = vals[mv_tab][1];
    }
}

/* MEDIA VIEW */
static void fmt_mss(uint32_t ms, char *out, size_t n) {
    uint32_t sec = ms / 1000;
    if (sec >= 3600) snprintf(out, n, "%u:%02u:%02u", sec / 3600, (sec / 60) % 60, sec % 60);
    else snprintf(out, n, "%u:%02u", sec / 60, sec % 60);
}

static void draw_skip15(int icon, float cx, float cy, uint8_t a) {
    draw_icon(icon, cx, cy, COL_WHITE, a);
    text_draw_ca(FONT_MEDIA_SKIP, (int)lroundf(cx - text_wf(FONT_MEDIA_SKIP, "15") * 0.5f), text_top(FONT_MEDIA_SKIP, (int)cy + 1),
                 "15", COL_WHITE, a);
}

static int text_top_base(int st, int base) { return (int)lroundf((float)base - text_styles[st].px * TEXT_ASCENT_EM); }

/* Title marquee: parked for MEDIA_MARQUEE_HOLD, then scrolls one text width + gap and starts over. */
static char mq_title[96] = "";
static uint64_t mq_t0 = 0;
static int media_anim = 0; /* the media view needs frames: marquee running or art fading in */

static float media_marquee(const char *title, float tw, float colw) {
    if (strcmp(title, mq_title)) { snprintf(mq_title, sizeof(mq_title), "%s", title); mq_t0 = frame_ms; }
    if (tw <= colw) return 0.0f;
    uint64_t el = frame_ms - mq_t0;
    if (el + 600 >= MEDIA_MARQUEE_HOLD) media_anim = 1;
    if (el < MEDIA_MARQUEE_HOLD) return 0.0f;
    float off = (float)(el - MEDIA_MARQUEE_HOLD) * MEDIA_MARQUEE_PXS / 1000.0f;
    if (off >= tw + MEDIA_MARQUEE_GAP) { mq_t0 = frame_ms; return 0.0f; }
    return off;
}

/* Media: iDrive X "now playing" - light title, artist, album, progress, transport row, cover on the right */
static void render_media(void) {
    int has = link_up() && media_title[0];
    media_anim = art_rgb && art_fade() < 1.0f;
    draw_icon(ICON_MEDIA_BACK, MEDIA_BACK_X, MEDIA_BACK_Y, COL_WHITE, 235);
    if (hit_box(MEDIA_BACK_X - 30, MEDIA_BACK_Y - 30, 60, 60)) current_view = VIEW_HOME;
    draw_icon(ICON_MEDIA_GEAR, MEDIA_GEAR_X, MEDIA_GEAR_Y, COL_WHITE, 215);
    if (hit_box(MEDIA_GEAR_X - 30, MEDIA_GEAR_Y - 30, 60, 60)) current_view = VIEW_SYSTEM;
    ico_car_top(40, 300, COL_WHITE, 200);

    char album[96];
    album[0] = 0;
    if (has) LINK_TEXT(link_shm->media_album, album);
    const int lx = MEDIA_COL_X, rx = MEDIA_COL_R, pw = rx - lx;

    /* Title: one line, hard-clipped at the column, marquee when it does not fit */
    const char *title = has ? media_title : "Nothing playing";
    float tw = text_wf(FONT_MEDIA_TITLE, title), off = media_marquee(title, tw, (float)pw);
    text_clip_x0 = lx; text_clip_x1 = rx; text_fade_w = 0;
    int ty = text_top_base(FONT_MEDIA_TITLE, MEDIA_TITLE_BASE);
    text_draw_xf(FONT_MEDIA_TITLE, (float)lx - off, ty, title, COL_TXT_PRIMARY, 255);
    if (off > 0.0f) text_draw_xf(FONT_MEDIA_TITLE, (float)lx - off + tw + MEDIA_MARQUEE_GAP, ty, title, COL_TXT_PRIMARY, 255);
    text_clip_x0 = -(1 << 30);
    text_draw(FONT_MEDIA_ARTIST, lx, text_top_base(FONT_MEDIA_ARTIST, MEDIA_ARTIST_BASE),
              has ? media_artist : (link_up() ? "Play music on your phone" : "Connect phone: ApacheOS Link"));
    if (album[0]) text_draw(FONT_MEDIA_ALBUM, lx, text_top_base(FONT_MEDIA_ALBUM, MEDIA_ALBUM_BASE), album);
    text_clip_x1 = 1 << 30;

    /* Progress: times above a hairline bar, small thumb */
    uint32_t pos = media_pos_base + (media_playing ? (uint32_t)(frame_ms - media_pos_t0) : 0);
    if (media_dur && pos > media_dur) pos = media_dur;
    float f = (has && media_dur) ? (float)pos / (float)media_dur : 0.0f;
    char t0[16], t1[18];
    fmt_mss(has ? pos : 0, t0, sizeof(t0));
    t1[0] = '-';
    fmt_mss(has && media_dur > pos ? media_dur - pos : 0, t1 + 1, sizeof(t1) - 1);
    int tt = text_top_base(FONT_MEDIA_TIME, MEDIA_TIME_BASE);
    text_draw(FONT_MEDIA_TIME, lx, tt, t0);
    text_draw_xf(FONT_MEDIA_TIME, (float)rx - text_wf(FONT_MEDIA_TIME, t1), tt, t1, MEDIA_COL_TIME, 255);
    const float by = (float)MEDIA_BAR_Y, fx = (float)lx + (float)pw * f;
    if (fx < (float)rx) draw_line_f(fx, by, (float)rx, by, MEDIA_PROGRESS_H, COL_WHITE, MEDIA_PROGRESS_BG_A);
    if (f > 0.0f) draw_line_f((float)lx, by, fx, by, MEDIA_PROGRESS_H, COL_WHITE, MEDIA_PROGRESS_A);
    draw_circle_f(fx, by, MEDIA_THUMB_D * 0.5f, COL_WHITE, 255);
    if (has && media_dur && tap_box(lx - 8, (int)by - 22, pw + 16, 44)) {
        float nf = (float)(press_x0 - lx) / (float)pw;
        if (nf < 0) nf = 0;
        if (nf > 1) nf = 1;
        link_cmd("media seek %d", (int)(nf * media_dur) - (int)pos);
    }

    /* Transport row centred under the bar: like, -15, play/pause, +15 */
    const int cy = MEDIA_CTRL_Y, h2 = MEDIA_CTRL_HIT / 2;
    const float c0 = (float)(lx + rx) * 0.5f - 1.5f * MEDIA_CTRL_DX;
    uint8_t ca = has ? MEDIA_CTRL_A : 90;
    draw_icon(ICON_MEDIA_ADD, c0, cy, COL_WHITE, ca);
    draw_skip15(ICON_MEDIA_RW15, c0 + MEDIA_CTRL_DX, cy, ca);
    if (media_playing) {
        const float px2 = c0 + 2 * MEDIA_CTRL_DX;
        draw_line_f(px2 - 3.5f, cy - 7.0f, px2 - 3.5f, cy + 7.0f, MEDIA_STROKE, COL_WHITE, ca);
        draw_line_f(px2 + 3.5f, cy - 7.0f, px2 + 3.5f, cy + 7.0f, MEDIA_STROKE, COL_WHITE, ca);
    } else {
        draw_icon(ICON_MEDIA_PLAY, c0 + 2 * MEDIA_CTRL_DX, cy, COL_WHITE, ca);
    }
    draw_skip15(ICON_MEDIA_FW15, c0 + 3 * MEDIA_CTRL_DX, cy, ca);
    static const char *const ctl_cmd[4] = {"media like", "media seek -15000", "media toggle", "media seek 15000"};
    for (int i = 0; i < 4; i++)
        if (has && tap_box((int)c0 + i * MEDIA_CTRL_DX - h2, cy - h2, MEDIA_CTRL_HIT, MEDIA_CTRL_HIT)) link_cmd("%s", ctl_cmd[i]);

    /* Cover with previous / speed / next beneath it */
    draw_album_art(MEDIA_ART_X, MEDIA_ART_Y, MEDIA_ART_SIZE, 1);
    const int ax = MEDIA_ART_X + MEDIA_ART_SIZE / 2;
    draw_icon(ICON_MEDIA_PREV, ax - MEDIA_SIDE_DX, cy, COL_WHITE, ca);
    char sp[8];
    int spd = link_up() && link_shm->media_speed_x100 > 0 ? link_shm->media_speed_x100 : 100;
    if (spd % 100 == 0) snprintf(sp, sizeof(sp), "%dx", spd / 100);
    else snprintf(sp, sizeof(sp), "%d.%dx", spd / 100, (spd % 100) / 10);
    text_draw_xf(FONT_MEDIA_SPEED, (float)ax - text_wf(FONT_MEDIA_SPEED, sp) * 0.5f, text_top(FONT_MEDIA_SPEED, cy), sp, COL_WHITE, ca);
    draw_icon(ICON_MEDIA_NEXT, ax + MEDIA_SIDE_DX, cy, COL_WHITE, ca);
    if (has && tap_box(ax - MEDIA_SIDE_DX - 24, cy - h2, 48, MEDIA_CTRL_HIT)) link_cmd("media prev");
    if (has && tap_box(ax - 24, cy - h2, 48, MEDIA_CTRL_HIT)) link_cmd("media speed");
    if (has && tap_box(ax + MEDIA_SIDE_DX - 24, cy - h2, 48, MEDIA_CTRL_HIT)) link_cmd("media next");
}

/* ---- Menu (iDrive X app drawer): back + search, "All apps" / "Recently used" / "Favourites" tabs and
 * a 5x2 paged grid of gradient app tiles straight on the blue backdrop. Measured off the iDrive X
 * reference: sizes as fractions of the screen width (1024 / 1320 photo px), vertical positions mapped
 * between the status bar and dock lines. Only apps that exist here. ---- */
#define MENU_TOP_CY        97    /* back, search and tab pills */
#define MENU_BACK_X        43
#define MENU_SEARCH_X      106
#define MENU_CX            (W / 2)
#define MENU_COLS          5
#define MENU_ROWS          2
#define MENU_PER_PAGE      (MENU_COLS * MENU_ROWS)
#define MENU_COL_PITCH     122
#define MENU_ROW_PITCH     160
#define MENU_GRID_Y        202   /* first row's icon centre */
#define MENU_ICON_SIZE     52
#define MENU_ICON_RADIUS   11
#define MENU_SHADOW_A      64    /* black 25 % */
#define MENU_SHADOW_DY     4
#define MENU_SHADOW_BLUR   8.0f
#define MENU_HILITE_A      64    /* 1 px top inner highlight, white 25 % */
#define MENU_PRESS_SCALE   0.94f
#define MENU_PRESS_LIGHT   34
#define MENU_BADGE_SIZE    13
#define MENU_BADGE_COL     0xFFF5C542
#define MENU_BADGE_FOLD    0xFFC9952A
#define MENU_LABEL_DY      70    /* icon centre to the label's first baseline */
#define MENU_LABEL_W       112
#define MENU_LABEL_LH      1.2f
#define MENU_HOLD_MS       500   /* long-press to pin / unpin a favourite */
#define MENU_PAGE_W        W
#define MENU_SWIPE_MIN     60    /* drag that flips the page */
#define MENU_SNAP_MS       90.0f /* page snap time constant */
#define MENU_DOT_Y         474
#define MENU_DOT_D         4.5f
#define MENU_DOT_PITCH     10
#define MENU_DOT_OFF_A     89    /* inactive dots: white 35 % */
#define MENU_EMPTY_Y       282
#define MENU_MAX           40
#define MENU_TAB_H              30
#define MENU_TAB_PAD_X          18
#define MENU_TAB_ICON           14
#define MENU_TAB_ICON_GAP       8
#define MENU_TAB_GAP            16
#define MENU_TAB_BORDER_W       1.5f
#define MENU_TAB_SEL_BORDER     0xFF4FA3FF
#define MENU_TAB_SEL_FILL_A     51    /* black 20 % */
#define MENU_TAB_FILL_A         20    /* white 8 % */
#define MENU_TAB_HIT_H          44
#define MENU_FAV_PATH_DEV  "/mnt/openauto/apacheos/favourites"

enum { APP_NAVI, APP_MEDIA_A, APP_TEL, APP_NOTIF, APP_VEH, APP_SPORT_A, APP_CHG, APP_SET, APP_N };
static const struct { const char *name; uint32_t top, bot; } app_def[APP_N] = {
    [APP_NAVI]    = {"Navigation",    0xFFB79CF5, 0xFF7B6CF0},
    [APP_MEDIA_A] = {"Media",         0xFF4FA8FF, 0xFF2F6BEA},
    [APP_TEL]     = {"Telephone",     0xFF5ED3B5, 0xFF2E9C9A},
    [APP_NOTIF]   = {"Notifications", 0xFFF29BD2, 0xFF7C6CF0},
    [APP_VEH]     = {"My vehicle",    0xFFB9C8E6, 0xFF7F93BE},
    [APP_SPORT_A] = {"Sport",         0xFF6FA0FF, 0xFF3557D6},
    [APP_CHG]     = {"Charging",      0xFF5FD6E8, 0xFF2B9CC4},
    [APP_SET]     = {"Settings",      0xFF9AA6B8, 0xFF5F6B80},
};
enum { MENU_TAB_ALL, MENU_TAB_RECENT, MENU_TAB_FAV, MENU_TAB_N };
static int apps_tab = MENU_TAB_ALL;
static int apps_recent[APP_N], apps_recent_n = 0;
static int menu_fav[APP_N], menu_fav_n = 0, menu_fav_loaded = 0;
static int menu_page = 0, menu_dragging = 0, menu_drawn_tab = -1;
static float menu_scroll = 0.0f;
static uint64_t menu_scroll_ms = 0;
static int menu_hold_id = -1, menu_hold_fired = 0;
static uint64_t menu_hold_t0 = 0;
static int menu_dummy = 0; /* APACHEOS_MENU_DUMMY=n (macOS preview): n extra tiles to check wrapping and paging */
static const char *const menu_dummy_names[] = {"My Modes and My Moments", "ConnectedDrive Store", "Front passenger airbag",
                                               "Journey data", "Personal Assistant", "Climate comfort"};

static int menu_app_n(void) { return APP_N + menu_dummy; }

static const char *menu_name(int id, char *buf, size_t n) {
    if (id < APP_N) return app_def[id].name;
    int k = id - APP_N, nd = (int)(sizeof(menu_dummy_names) / sizeof(menu_dummy_names[0]));
    if (k < nd) return menu_dummy_names[k];
    snprintf(buf, n, "Demo app %d", k + 1);
    return buf;
}

static void apps_touch_recent(int id) {
    if (id < 0 || id >= APP_N) return;
    int k = 0;
    while (k < apps_recent_n && apps_recent[k] != id) k++;
    if (k == apps_recent_n && apps_recent_n < APP_N) apps_recent_n++;
    if (k >= apps_recent_n) k = apps_recent_n - 1;
    for (; k > 0; k--) apps_recent[k] = apps_recent[k - 1];
    apps_recent[0] = id;
}

/* Favourites persist as app names, one per line, so reordering the enum keeps them */
static const char *menu_fav_path(void) {
    static char path[512];
    const char *env = getenv("APACHEOS_FAVOURITES");
    if (env) return env;
#ifdef __APPLE__
    const char *home = getenv("HOME");
    snprintf(path, sizeof(path), "%s/.apacheos_favourites", home ? home : "/tmp");
    return path;
#else
    (void)path;
    return MENU_FAV_PATH_DEV;
#endif
}

static void menu_fav_load(void) {
    menu_fav_loaded = 1;
    menu_fav_n = 0;
    FILE *f = fopen(menu_fav_path(), "r");
    if (!f) return;
    char line[96];
    while (fgets(line, sizeof(line), f) && menu_fav_n < APP_N) {
        line[strcspn(line, "\r\n")] = 0;
        for (int i = 0; i < APP_N; i++) {
            int dup = 0;
            for (int k = 0; k < menu_fav_n; k++) dup |= menu_fav[k] == i;
            if (!dup && !strcmp(line, app_def[i].name)) { menu_fav[menu_fav_n++] = i; break; }
        }
    }
    fclose(f);
}

static void menu_fav_save(void) {
    const char *path = menu_fav_path();
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash && slash != dir) { *slash = 0; mkdir(dir, 0755); }
    char tmp[540];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (int k = 0; k < menu_fav_n; k++) fprintf(f, "%s\n", app_def[menu_fav[k]].name);
    fclose(f);
    rename(tmp, path);
}

static void menu_fav_toggle(int id) {
    if (id < 0 || id >= APP_N) return;
    int k = 0, added;
    while (k < menu_fav_n && menu_fav[k] != id) k++;
    if (k < menu_fav_n) {
        for (; k + 1 < menu_fav_n; k++) menu_fav[k] = menu_fav[k + 1];
        menu_fav_n--;
        added = 0;
    } else {
        menu_fav[menu_fav_n++] = id;
        added = 1;
    }
    menu_fav_save();
    snprintf(toast_app, sizeof(toast_app), "Favourites");
    snprintf(toast_title, sizeof(toast_title), "%s", added ? "Added to Favourites" : "Removed from Favourites");
    snprintf(toast_text, sizeof(toast_text), "%s", app_def[id].name);
    toast_start = frame_ms;
    toast_until = frame_ms + 2200;
}

static void apps_launch(int id) {
    if (id >= APP_N) return;
    apps_touch_recent(id);
    switch (id) {
    case APP_NAVI:    current_view = VIEW_HOME; map_full = 1; map_last_layout = -1; break;
    case APP_MEDIA_A: current_view = VIEW_MEDIA; break;
    case APP_TEL:     current_view = VIEW_PHONE; break;
    case APP_NOTIF:   current_view = VIEW_NOTIFS; break;
    case APP_VEH:     current_view = VIEW_VEHICLE; break;
    case APP_SPORT_A: current_view = VIEW_SPORT; break;
    case APP_CHG:     open_charging(); break;
    case APP_SET:     current_view = VIEW_SYSTEM; break;
    }
}

/* Rounded square with a diagonal gradient: c0 at the top-left corner, c1 at the bottom-right */
static void fill_rounded_diag(float x, float y, float s, float r, uint32_t c0, uint32_t c1) {
    float X = x * SS, Y = y * SS, S = s * SS, R = r * SS, cx = X + S * 0.5f, cy = Y + S * 0.5f;
    for (int yy = (int)floorf(Y); yy <= (int)ceilf(Y + S); yy++) {
        for (int xx = (int)floorf(X); xx <= (int)ceilf(X + S); xx++) {
            float d = rrect_sdf((float)xx + 0.5f, (float)yy + 0.5f, cx, cy, S * 0.5f, S * 0.5f, R);
            float cov = 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            float t = ((float)xx + 0.5f - X + (float)yy + 0.5f - Y) / (2.0f * S);
            blend_px(xx, yy, lerp_col(c0, c1, t), (uint8_t)(cov * 255.0f));
        }
    }
}

/* Soft blurred shadow of a rounded square (blur = full falloff width, logical px) */
static void soft_shadow_rounded(float x, float y, float s, float r, float blur, uint8_t alpha) {
    float X = x * SS, Y = y * SS, S = s * SS, R = r * SS, B = blur * SS, cx = X + S * 0.5f, cy = Y + S * 0.5f;
    for (int yy = (int)floorf(Y - B); yy <= (int)ceilf(Y + S + B); yy++) {
        for (int xx = (int)floorf(X - B); xx <= (int)ceilf(X + S + B); xx++) {
            float d = rrect_sdf((float)xx + 0.5f, (float)yy + 0.5f, cx, cy, S * 0.5f, S * 0.5f, R);
            float t = 0.5f - d / B;
            if (t <= 0.0f) continue;
            if (t > 1.0f) t = 1.0f;
            blend_px(xx, yy, 0xFF000000u, (uint8_t)(t * t * (3.0f - 2.0f * t) * alpha));
        }
    }
}

/* Yellow folded corner at the top-right ("has updates"), clipped to the tile's rounded edge */
static void tile_badge(float x, float y, float s, float r) {
    float X = x * SS, Y = y * SS, S = s * SS, R = r * SS, B = MENU_BADGE_SIZE * SS, cx = X + S * 0.5f, cy = Y + S * 0.5f;
    for (int yy = (int)floorf(Y); yy <= (int)ceilf(Y + B); yy++) {
        for (int xx = (int)floorf(X + S - B); xx <= (int)ceilf(X + S); xx++) {
            float px = (float)xx + 0.5f, py = (float)yy + 0.5f;
            float in = 0.5f - rrect_sdf(px, py, cx, cy, S * 0.5f, S * 0.5f, R);
            float diag = (B - ((X + S - px) + (py - Y))) / 1.414f; /* distance inside the corner triangle */
            float cov = fminf(in, diag + 0.5f);
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            uint32_t col = diag < 2.2f * SS ? MENU_BADGE_FOLD : MENU_BADGE_COL;
            blend_px(xx, yy, col, (uint8_t)(cov * 255.0f));
        }
    }
}

static int menu_badge(int id) {
    if (id == APP_NOTIF) return link_up() && link_shm->notif_count;
    return id == APP_N; /* first demo tile, to preview the badge */
}

static void draw_app_tile(int id, int cx, int cy, int pressed) {
    float k = pressed ? MENU_PRESS_SCALE : 1.0f, s = MENU_ICON_SIZE * k, r = MENU_ICON_RADIUS * k;
    float x = cx - s * 0.5f, y = cy - s * 0.5f;
    uint32_t top = id < APP_N ? app_def[id].top : 0xFF8FB4F0, bot = id < APP_N ? app_def[id].bot : 0xFF4A6FD0;
    soft_shadow_rounded(x, y + MENU_SHADOW_DY, s, r, MENU_SHADOW_BLUR, MENU_SHADOW_A);
    fill_rounded_diag(x, y, s, r, top, bot);
    int c0 = clip_y0, c1 = clip_y1;
    clip_y0 = (int)floorf(y * SS);
    clip_y1 = (int)ceilf((y + r * 0.7f) * SS);
    stroke_rounded(x + 0.5f, y + 0.5f, s - 1.0f, s - 1.0f, r - 0.5f, 1.0f, COL_WHITE, MENU_HILITE_A);
    clip_y0 = c0;
    clip_y1 = c1;
    if (menu_badge(id)) tile_badge(x, y, s, r);
    float gx = (float)cx, gy = (float)cy;
    switch (id) {
    case APP_NAVI:    draw_icon(ICON_APP_NAV, gx, gy, COL_WHITE, 255); break;
    case APP_MEDIA_A: draw_icon(ICON_APP_MUSIC, gx, gy, COL_WHITE, 255); break;
    case APP_TEL:     draw_icon(ICON_APP_PHONE, gx, gy, COL_WHITE, 255); break;
    case APP_NOTIF:   draw_icon(ICON_APP_BELL, gx, gy, COL_WHITE, 255); break;
    case APP_VEH:     draw_icon(ICON_APP_CAR, gx, gy, COL_WHITE, 255); break;
    case APP_SPORT_A: draw_icon(ICON_APP_GAUGE, gx, gy, COL_WHITE, 255); break;
    case APP_CHG:     draw_icon(ICON_APP_CHARGE, gx, gy, COL_WHITE, 255); break;
    case APP_SET:     draw_icon(ICON_APP_SETTINGS, gx, gy, COL_WHITE, 255); break;
    default:          draw_icon(ICON_TAB_GRID, gx, gy, COL_WHITE, 255); break;
    }
    if (pressed) fill_rounded_pill((int)lroundf(x), (int)lroundf(y), (int)lroundf(s), (int)lroundf(s), (int)lroundf(r), COL_WHITE, MENU_PRESS_LIGHT);
}

/* Trim s with "…" until it fits w */
static void menu_ellipsize(char *s, float w) {
    char t[128];
    size_t n = strlen(s);
    for (;;) {
        snprintf(t, sizeof(t), "%.*s\xE2\x80\xA6", (int)n, s);
        if (n == 0 || text_wf(FONT_MENU_LABEL, t) <= w) break;
        n--;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
        while (n > 0 && s[n - 1] == ' ') n--;
    }
    snprintf(s, 128, "%s", t);
}

/* Word-wrap a label into at most two centred lines within MENU_LABEL_W */
static int menu_wrap(const char *name, char l1[128], char l2[128]) {
    const float w = (float)MENU_LABEL_W;
    snprintf(l1, 128, "%s", name);
    l2[0] = 0;
    if (text_wf(FONT_MENU_LABEL, l1) <= w) return 1;
    int brk = -1;
    for (int i = 0; name[i]; i++) {
        if (name[i] != ' ') continue;
        snprintf(l1, 128, "%.*s", i, name);
        if (text_wf(FONT_MENU_LABEL, l1) <= w) brk = i;
        else break;
    }
    if (brk < 0) { snprintf(l1, 128, "%s", name); menu_ellipsize(l1, w); return 1; }
    snprintf(l1, 128, "%.*s", brk, name);
    snprintf(l2, 128, "%s", name + brk + 1);
    if (text_wf(FONT_MENU_LABEL, l2) > w) menu_ellipsize(l2, w);
    return 2;
}

static void draw_app_label(int cx, int cy, const char *name) {
    char l1[128], l2[128];
    int n = menu_wrap(name, l1, l2), base = cy + MENU_LABEL_DY;
    text_center(FONT_MENU_LABEL, cx, text_top_base(FONT_MENU_LABEL, base), l1);
    if (n > 1) text_center(FONT_MENU_LABEL, cx, text_top_base(FONT_MENU_LABEL, base + (int)lroundf(MENU_LABEL_PX * MENU_LABEL_LH)), l2);
}

static const char *const menu_tab_label[MENU_TAB_N] = {"All apps", "Recently used", "Favourites"};
static const int menu_tab_icon[MENU_TAB_N] = {ICON_TAB_GRID, ICON_TAB_CLOCK, ICON_TAB_STAR};

static int menu_tab_w(int i) { return MENU_TAB_PAD_X * 2 + MENU_TAB_ICON + MENU_TAB_ICON_GAP + text_w(FONT_MENU_TAB, menu_tab_label[i]); }

static int menu_tab(int x, int i, int active) {
    const int w = menu_tab_w(i), y = MENU_TOP_CY - MENU_TAB_H / 2, r = MENU_TAB_H / 2;
    if (active) {
        fill_rounded_pill(x, y, w, MENU_TAB_H, r, 0xFF000000u, MENU_TAB_SEL_FILL_A);
        stroke_rounded((float)x + MENU_TAB_BORDER_W * 0.5f, (float)y + MENU_TAB_BORDER_W * 0.5f, w - MENU_TAB_BORDER_W, MENU_TAB_H - MENU_TAB_BORDER_W,
                       r - MENU_TAB_BORDER_W * 0.5f, MENU_TAB_BORDER_W, MENU_TAB_SEL_BORDER, 255);
    } else {
        fill_rounded_pill(x, y, w, MENU_TAB_H, r, COL_WHITE, MENU_TAB_FILL_A);
    }
    uint32_t col = active ? COL_WHITE : MENU_TAB_TEXT_COL;
    draw_icon(menu_tab_icon[i], x + MENU_TAB_PAD_X + MENU_TAB_ICON * 0.5f, (float)MENU_TOP_CY, col, 255);
    text_draw_c(FONT_MENU_TAB, x + MENU_TAB_PAD_X + MENU_TAB_ICON + MENU_TAB_ICON_GAP, text_top(FONT_MENU_TAB, MENU_TOP_CY), menu_tab_label[i], col);
    return tap_box(x, MENU_TOP_CY - MENU_TAB_HIT_H / 2, w, MENU_TAB_HIT_H);
}

static int menu_cell_cx(int k) { return MENU_CX + ((k % MENU_PER_PAGE) % MENU_COLS - MENU_COLS / 2) * MENU_COL_PITCH; }
static int menu_cell_cy(int k) { return MENU_GRID_Y + ((k % MENU_PER_PAGE) / MENU_COLS) * MENU_ROW_PITCH; }

static void render_apps(void) {
    if (!menu_fav_loaded) {
        menu_fav_load();
#ifdef __APPLE__
        if (getenv("APACHEOS_MENU_DUMMY")) menu_dummy = atoi(getenv("APACHEOS_MENU_DUMMY"));
        if (menu_dummy < 0) menu_dummy = 0;
        if (menu_dummy > MENU_MAX - APP_N) menu_dummy = MENU_MAX - APP_N;
        if (getenv("APACHEOS_MENU_TAB")) apps_tab = atoi(getenv("APACHEOS_MENU_TAB")) % MENU_TAB_N;
        if (getenv("APACHEOS_MENU_RECENT")) for (const char *p = getenv("APACHEOS_MENU_RECENT"); *p; p++) apps_touch_recent(*p - '0');
        if (getenv("APACHEOS_MENU_PAGE")) { menu_page = atoi(getenv("APACHEOS_MENU_PAGE")); menu_scroll = (float)menu_page; menu_drawn_tab = apps_tab; }
#endif
    }
    /* back to Home, search (places) */
    draw_icon(ICON_MENU_BACK, (float)MENU_BACK_X, (float)MENU_TOP_CY, COL_WHITE, 240);
    if (tap_box(MENU_BACK_X - 24, MENU_TOP_CY - 24, 48, 48)) current_view = VIEW_HOME;
    draw_icon(ICON_MENU_SEARCH, (float)MENU_SEARCH_X, (float)MENU_TOP_CY, COL_WHITE, 240);
    if (tap_box(MENU_SEARCH_X - 24, MENU_TOP_CY - 24, 48, 48)) map_search_open_ui();

    int tw = MENU_TAB_GAP * (MENU_TAB_N - 1);
    for (int i = 0; i < MENU_TAB_N; i++) tw += menu_tab_w(i);
    for (int i = 0, x = MENU_CX - tw / 2; i < MENU_TAB_N; x += menu_tab_w(i) + MENU_TAB_GAP, i++)
        if (menu_tab(x, i, apps_tab == i)) apps_tab = i;

    int list[MENU_MAX], n = 0;
    if (apps_tab == MENU_TAB_ALL) for (int i = 0; i < menu_app_n(); i++) list[n++] = i;
    else if (apps_tab == MENU_TAB_RECENT) for (int i = 0; i < apps_recent_n; i++) list[n++] = apps_recent[i];
    else for (int i = 0; i < menu_fav_n; i++) list[n++] = menu_fav[i];
    int pages = n ? (n + MENU_PER_PAGE - 1) / MENU_PER_PAGE : 1;
    if (apps_tab != menu_drawn_tab) { menu_drawn_tab = apps_tab; menu_page = 0; menu_scroll = 0.0f; menu_dragging = 0; }
    if (menu_page > pages - 1) menu_page = pages - 1;

    /* horizontal swipe paging with snap */
    const int grid_y0 = MENU_TOP_CY + MENU_TAB_HIT_H / 2, grid_y1 = BAR_TOP;
    int dx = touch_x - press_x0, dy = touch_y - press_y0;
    if (pages > 1 && touch_down && press_moved && !menu_dragging && press_y0 >= grid_y0 && press_y0 < grid_y1 && abs(dx) > abs(dy))
        menu_dragging = 1;
    if (menu_dragging && touch_down) {
        float f = menu_page - (float)dx / MENU_PAGE_W;
        if (f < 0.0f) f *= 0.35f;
        if (f > pages - 1) f = (pages - 1) + (f - (pages - 1)) * 0.35f;
        menu_scroll = f;
        menu_hold_id = -1;
    } else if (menu_dragging) {
        if (dx <= -MENU_SWIPE_MIN && menu_page < pages - 1) menu_page++;
        else if (dx >= MENU_SWIPE_MIN && menu_page > 0) menu_page--;
        menu_dragging = 0;
    } else {
        float dt = menu_scroll_ms ? (float)(frame_ms - menu_scroll_ms) : 16.0f;
        menu_scroll += (menu_page - menu_scroll) * (1.0f - expf(-dt / MENU_SNAP_MS));
        if (fabsf(menu_page - menu_scroll) < 0.002f) menu_scroll = (float)menu_page;
    }
    menu_scroll_ms = frame_ms;

    if (!n) {
        const char *msg = apps_tab == MENU_TAB_RECENT ? "No recently used apps" : "Long-press an app to add it to Favourites";
        text_center_c(FONT_MENU_TAB, MENU_CX, text_top(FONT_MENU_TAB, MENU_EMPTY_Y), msg, MENU_EMPTY_COL);
        return;
    }

    if (touch_just_pressed) { menu_hold_id = -1; menu_hold_fired = 0; }
    int launch = -1;
    for (int k = 0; k < n; k++) {
        int ox = (int)lroundf((k / MENU_PER_PAGE - menu_scroll) * MENU_PAGE_W);
        int cx = menu_cell_cx(k) + ox, cy = menu_cell_cy(k);
        if (cx < -MENU_COL_PITCH || cx > W + MENU_COL_PITCH) continue;
        int bx = cx - MENU_COL_PITCH / 2 + 4, bw = MENU_COL_PITCH - 8;
        int by = cy - MENU_ICON_SIZE / 2 - 6, bh = MENU_ICON_SIZE + MENU_LABEL_DY;
        int inside = press_x0 >= bx && press_x0 < bx + bw && press_y0 >= by && press_y0 < by + bh;
        int still = ox == 0 && !menu_dragging;
        if (still && touch_just_pressed && inside) { menu_hold_id = list[k]; menu_hold_t0 = frame_ms; }
        if (menu_hold_id == list[k] && (press_moved || menu_dragging)) menu_hold_id = -1;
        if (menu_hold_id == list[k] && touch_down && !menu_hold_fired && frame_ms - menu_hold_t0 >= MENU_HOLD_MS && list[k] < APP_N) {
            menu_fav_toggle(list[k]);
            menu_hold_fired = 1;
        }
        int pressed = still && touch_down && !press_moved && inside && !menu_hold_fired;
        char nb[32];
        draw_app_tile(list[k], cx, cy, pressed);
        draw_app_label(cx, cy, menu_name(list[k], nb, sizeof(nb)));
        if (still && !menu_hold_fired && tap_box(bx, by, bw, bh)) launch = list[k];
    }
    if (touch_up_event) menu_hold_id = -1;

    if (pages > 1) {
        float x0 = MENU_CX - (pages - 1) * MENU_DOT_PITCH * 0.5f;
        int cur = (int)lroundf(menu_scroll);
        for (int p = 0; p < pages; p++)
            draw_circle_f(x0 + p * MENU_DOT_PITCH, (float)MENU_DOT_Y, MENU_DOT_D * 0.5f, COL_WHITE, p == cur ? 255 : MENU_DOT_OFF_A);
    }
    if (launch >= 0) apps_launch(launch);
}

/* VEHICLE TELEMETRY VIEW */
/* GPU car stage (logical coords) */
#define CAR_SX 380
#define CAR_SY 92
#define CAR_SW 620
#define CAR_SH 340

static float car_yaw = -38.0f, car_pitch = 13.0f, car_vyaw = 0.0f;
static int car_dragging = 0, car_last_x = 0, car_last_y = 0;
static int car_gpu = -2;
static uint32_t car_bg[CAR_SW * SS * CAR_SH * SS];
/* Black panel behind the bike, feathered into the call-tab backdrop around it */
#define VEH_STAGE_FEATHER 56.0f
static void veh_black_stage(void) {
    const float x0 = CAR_SX + 30.0f, x1 = CAR_SX + CAR_SW - 30.0f, y0 = CAR_SY + 20.0f, y1 = CAR_SY + CAR_SH;
    const float r = 60.0f, f = VEH_STAGE_FEATHER;
    int px0 = (int)((x0 - f) * SS), px1 = (int)((x1 + f) * SS), py0 = (int)((y0 - f) * SS), py1 = (int)((y1 + f) * SS);
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > PW) px1 = PW;
    if (py1 > PH) py1 = PH;
    for (int y = py0; y < py1; y++) {
        float ly = (y + 0.5f) / SS, qy = fmaxf(fmaxf(y0 + r - ly, ly - (y1 - r)), 0.0f);
        for (int x = px0; x < px1; x++) {
            float lx = (x + 0.5f) / SS, qx = fmaxf(fmaxf(x0 + r - lx, lx - (x1 - r)), 0.0f);
            float d = sqrtf(qx * qx + qy * qy) - r;
            float a = d <= 0.0f ? 1.0f : (d >= f ? 0.0f : 1.0f - d / f);
            if (a <= 0.0f) continue;
            a = a * a * (3.0f - 2.0f * a);
            backbuf[y * PW + x] = mix_px(backbuf[y * PW + x], 0xFF000000, (uint32_t)(a * 255.0f));
        }
    }
}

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

#define CAR_AUTO_DPS     60.0f   /* idle turntable speed, degrees per second */
#define CAR_AUTO_DELAY   2500u   /* ms after a drag before it resumes */
#define CAR_AUTO_RAMP    1200.0f /* ms to ease back up to full speed */

#define HELMET_YAW      -65.0f  /* front three-quarter, visor to the left */
static int car_auto_spin = 1;      /* the bike idles on a turntable; the helmet holds its pose */

static void update_car_controls(void) {
    static uint64_t last_ms = 0, release_ms = 0;
    static float auto_dir = 1.0f;
    uint64_t now = mono_ms();
    float dt = last_ms ? (float)(now - last_ms) / 1000.0f : 0.0f;
    if (dt > 0.05f) dt = 0.05f;
    last_ms = now;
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
        release_ms = now;
        if (car_vyaw > 0.3f) auto_dir = 1.0f;
        if (car_vyaw < -0.3f) auto_dir = -1.0f;
        return;
    }
    car_dragging = 0;
    if (car_auto_spin && car_vyaw == 0.0f && now - release_ms > CAR_AUTO_DELAY) {
        float ramp = (float)(now - release_ms - CAR_AUTO_DELAY) / CAR_AUTO_RAMP;
        if (ramp > 1.0f) ramp = 1.0f;
        car_yaw += auto_dir * CAR_AUTO_DPS * ramp * ramp * dt;
    }
    static int bench = -1;
    if (bench < 0) bench = getenv("APACHEOS_CAR_BENCH") != NULL;
    if (bench) car_vyaw = 2.0f;
    car_yaw += car_vyaw;
    car_vyaw *= 0.94f;
    if (fabsf(car_vyaw) < 0.02f) car_vyaw = 0.0f;
    if (car_yaw > 360.0f) car_yaw -= 360.0f;
    if (car_yaw < -360.0f) car_yaw += 360.0f;
}

static void draw_car_stage(int model) {
    if (car_gpu == -2) {
        car_gpu = car3d_init(CAR_SW * SS, CAR_SH * SS);
        if (getenv("APACHEOS_CAR_YAW")) car_yaw = (float)atof(getenv("APACHEOS_CAR_YAW"));
        if (getenv("APACHEOS_CAR_PITCH")) car_pitch = (float)atof(getenv("APACHEOS_CAR_PITCH"));
    }
    if (car3d_set_model(model)) {
        static float bike_yaw = -38.0f;
        if (model == CAR3D_HELMET) {
            bike_yaw = car_yaw;
            car_yaw = HELMET_YAW;
        } else {
            car_yaw = bike_yaw;
        }
        car_vyaw = 0.0f;
        car_auto_spin = model != CAR3D_HELMET;
        car_drawn_yaw = 1e9f;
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

/* Elliptical glow, strongest at the centre (logical coords). With ring > 0 only a soft band at the rim is lit. */
static void veh_glow(float cx, float cy, float rx, float ry, uint32_t col, float amax, float ring) {
    cx *= SS; cy *= SS; rx *= SS; ry *= SS;
    int x0 = (int)(cx - rx), x1 = (int)(cx + rx), y0 = (int)(cy - ry), y1 = (int)(cy + ry);
    for (int y = y0; y <= y1; y++) {
        float dy = (y - cy) / ry;
        for (int x = x0; x <= x1; x++) {
            float dx = (x - cx) / rx, d2 = dx * dx + dy * dy;
            if (d2 >= 1.0f) continue;
            float f;
            if (ring > 0.0f) {
                f = 1.0f - fabsf(sqrtf(d2) - (1.0f - ring)) / ring;
                if (f <= 0.0f) continue;
                f *= f;
            } else {
                f = 1.0f - d2;
                f *= f;
            }
            blend_px(x, y, col, (uint8_t)(amax * f));
        }
    }
}

/* Vehicle: iDrive "My vehicle" layout - settings rail on the left, the bike on a lit stage, mode
 * buttons beneath it. Choices other than ride mode and display brightness are kept in the UI only. */
enum { VP_ORCH, VP_INFO, VP_RIDES, VP_SERVICE, VP_CONN, VP_COUNT };

typedef struct {
    const char *menu, *title, *sub;
    int icon, power, nseg;
    const char *seg[4];
} VehPage;

static const VehPage veh_pages[VP_COUNT] = {
    [VP_ORCH]    = {"Home", "TVS Apache RTR 160 4V TFT", "", ICON_VEH_ORCH, 0, 3, {"Urban", "Sports", "Rain"}},
    [VP_INFO]    = {"Info", "Info", "Engine, fuel and trip", ICON_VEH_INFO, 0, 0, {0}},
    [VP_RIDES]   = {"Ride statistics", "Ride statistics", "", ICON_VEH_RIDES, 0, 0, {0}},
    [VP_SERVICE] = {"Service", "Service", "Maintenance, repairs and fuel", -1, 0, 0, {0}},
    [VP_CONN]    = {"Connectivity", "Connectivity", "SMK Typhoon helmet", ICON_VEH_CONNECT, 0, 0, {0}},
};

static void svc_wrench(float cx, float cy, float k, uint32_t col, uint8_t a);
static int veh_sel = VP_ORCH;
static int veh_seg[VP_COUNT];
static int veh_on[VP_COUNT] = {[VP_ORCH] = 1};
static float veh_scroll = 0.0f;

/* Pages drawn without the bike stage */
static int veh_flat_page(void) { return veh_sel == VP_INFO || veh_sel == VP_RIDES || veh_sel == VP_SERVICE; }

#define VEH_MENU_X   100
#define VEH_MENU_W   200
#define VEH_MENU_Y0  104
#define VEH_MENU_Y1  522
#define VEH_ROW_H    42
#define VEH_CX       668  /* centre of the content column */

/* Left rail shared by Vehicle and Settings: heading, icon rows with a lit selection, drag to scroll.
 * An icon of -1 draws the service wrench. */
typedef struct { const char *label; int icon; } RailItem;

static void side_rail(const char *head, const RailItem *it, int n, int *sel, float *scroll) {
    float max_scroll = (float)(n * VEH_ROW_H - (VEH_MENU_Y1 - VEH_MENU_Y0));
    if (max_scroll < 0.0f) max_scroll = 0.0f;
    if (touch_down && !touch_just_pressed && press_x0 >= VEH_MENU_X - 40 && press_x0 < VEH_MENU_X + VEH_MENU_W &&
        press_y0 >= VEH_MENU_Y0 && press_y0 < VEH_MENU_Y1)
        *scroll -= (float)(touch_y - prev_touch_y);
    if (*scroll < 0.0f) *scroll = 0.0f;
    if (*scroll > max_scroll) *scroll = max_scroll;

    text_draw(FONT_SECONDARY, VEH_MENU_X + 4, 70, head);
    for (int i = 0; i < n; i++) {
        float top = VEH_MENU_Y0 + i * VEH_ROW_H - *scroll, cy = top + VEH_ROW_H / 2.0f;
        if (top + VEH_ROW_H <= VEH_MENU_Y0 - 4 || top >= VEH_MENU_Y1) continue;
        /* rows fade out where the rail ends, like the cut-off last entry on iDrive */
        float a = 1.0f;
        if (cy > VEH_MENU_Y1 - 36) a = (VEH_MENU_Y1 - cy) / 36.0f;
        if (cy < VEH_MENU_Y0 + 8) a = (cy - (VEH_MENU_Y0 - 14)) / 22.0f;
        if (a <= 0.02f) continue;
        if (a > 1.0f) a = 1.0f;
        int on = i == *sel;
        if (on) {
            fill_rounded_grad(VEH_MENU_X - 6, (int)top + 4, VEH_MENU_W, VEH_ROW_H - 8, 8, 0xFF16386E, 0xFF0D2348, (uint8_t)(200 * a));
            fill_rounded_pill(VEH_MENU_X - 6, (int)top + 12, 3, VEH_ROW_H - 24, 1, COL_TXT_ACTIVE, (uint8_t)(255 * a));
        }
        uint32_t c = on ? COL_SEL : COL_TXT_PRIMARY;
        if (it[i].icon < 0) svc_wrench(VEH_MENU_X + 16, cy, 0.78f, c, (uint8_t)(235 * a));
        else draw_icon(it[i].icon, VEH_MENU_X + 16, cy, c, (uint8_t)(235 * a));
        text_draw_ca(FONT_BODY, VEH_MENU_X + 38, text_top(FONT_BODY, (int)cy), it[i].label, c, (uint8_t)(255 * a));
        if (tap_box(VEH_MENU_X - 6, (int)top, VEH_MENU_W, VEH_ROW_H) && cy > VEH_MENU_Y0 && cy < VEH_MENU_Y1) *sel = i;
    }

    if (max_scroll <= 0.0f) return;
    /* scroll track between the rail and the stage */
    const int tx = 322, ty = 116, th = 360;
    fill_rounded_pill(tx, ty, 2, th, 1, COL_WHITE, 34);
    int thumb = th * (VEH_MENU_Y1 - VEH_MENU_Y0) / (n * VEH_ROW_H);
    int off = (int)((th - thumb) * *scroll / max_scroll);
    fill_rounded_pill(tx, ty + off, 2, thumb, 1, COL_WHITE, 150);
}

static void veh_menu(void) {
    RailItem it[VP_COUNT];
    for (int i = 0; i < VP_COUNT; i++) it[i] = (RailItem){veh_pages[i].menu, veh_pages[i].icon};
    side_rail("My vehicle", it, VP_COUNT, &veh_sel, &veh_scroll);
}

static void veh_stage_light(void) {
    uint32_t tint = COL_BMW_GLOW;
    float k = 1.0f;
    if (veh_sel == VP_ORCH) k = veh_on[VP_ORCH] ? 0.75f + 0.25f * veh_seg[VP_ORCH] : 0.45f;
    const float fx = CAR_SX + CAR_SW / 2.0f, fy = CAR_SY + 289.0f;
    veh_glow(fx, fy + 4, 290, 40, tint, 70 * k, 0);
    veh_glow(fx, fy + 4, 290, 40, COL_BMW_ICE, 120 * k, 0.12f);
    veh_glow(fx, fy + 6, 200, 16, 0xFF000000, 150, 0);
}

static void veh_segments(const VehPage *pg) {
    const int bh = 48, by = 446, gap = 10;
    int bw = pg->nseg == 4 ? 118 : 138;
    int total = pg->nseg * bw + (pg->nseg - 1) * gap + (pg->power ? bh + 18 : 0);
    int x = CAR_SX + CAR_SW / 2 - total / 2;
    if (pg->power) {
        int on = veh_on[veh_sel];
        liquid_glass(x, by, bh, bh, 10, on);
        draw_icon(ICON_VEH_POWER, x + bh / 2.0f, by + bh / 2.0f, on ? COL_WHITE : COL_TXT_SECONDARY, 240);
        if (tap_box(x, by, bh, bh)) veh_on[veh_sel] = !on;
        x += bh + 18;
    }
    int cur = veh_seg[veh_sel];
    int enabled = !pg->power || veh_on[veh_sel];
    for (int i = 0; i < pg->nseg; i++) {
        int act = enabled && i == cur;
        liquid_glass(x, by, bw, bh, 10, act);
        uint32_t c = act ? COL_WHITE : (enabled ? COL_TXT_PRIMARY : COL_TXT_SECONDARY);
        text_center_c(FONT_BUTTON, x + bw / 2, text_top(FONT_BUTTON, by + bh / 2), pg->seg[i], c);
        if (act) fill_rounded_pill(x + bw / 2 - 18, by + bh - 5, 36, 2, 1, COL_BMW_ICE, 230);
        if (enabled && tap_box(x, by, bw, bh)) {
            veh_seg[veh_sel] = i;
        }
        x += bw + gap;
    }
}

/* Bike readings: live from RTR Dash while it relays the bike (bike_live), otherwise from a key=value
 * file (odo_km=, avg_kmpl=, engine_c=, batt_v=, fuel_bars=0..8, trip_km=, trip_s=); anything missing
 * shows "--". */
#define VEH_TRIP_PATH_DEV "/mnt/openauto/apacheos/vehicle"

static const char *veh_trip_path(void) {
    static char path[512];
    const char *env = getenv("APACHEOS_VEHICLE");
    if (env) return env;
#ifdef __APPLE__
    const char *home = getenv("HOME");
    snprintf(path, sizeof(path), "%s/.apacheos_vehicle", home ? home : "/tmp");
    return path;
#else
    (void)path;
    return VEH_TRIP_PATH_DEV;
#endif
}

typedef struct {
    long odo_km, trip_s;
    float avg_kmpl, engine_c, batt_v, trip_km;
    int fuel_bars;
} VehData;

static const VehData *veh_data(void) {
    static uint64_t last_ms;
    static VehData d;
    const link_shm_t *b = bike_live();
    if (b) {
        static VehData lv;
        lv = (VehData){.odo_km = b->bike_odo_km > 0.0f ? (long)b->bike_odo_km : -1,
                       .trip_s = b->bike_trip_min >= 0 ? (long)b->bike_trip_min * 60 : -1,
                       .avg_kmpl = b->bike_avg_kmpl > 0 ? (float)b->bike_avg_kmpl : -1.0f,
                       .engine_c = (float)b->bike_temp_c,
                       .batt_v = b->bike_batt_v > 0.0f ? b->bike_batt_v : -1.0f,
                       .trip_km = b->bike_trip_km,
                       .fuel_bars = b->bike_fuel_bars > 8 ? 8 : b->bike_fuel_bars};
        last_ms = 0; /* reread the file as soon as the feed stops */
        return &lv;
    }
    if (!last_ms || frame_ms - last_ms >= 2000) {
        last_ms = frame_ms ? frame_ms : 1;
        d = (VehData){.odo_km = -1, .trip_s = -1, .avg_kmpl = -1.0f, .engine_c = -999.0f, .batt_v = -1.0f,
                      .trip_km = -1.0f, .fuel_bars = -1};
        FILE *f = fopen(veh_trip_path(), "r");
        if (f) {
            char line[96];
            while (fgets(line, sizeof(line), f)) {
                if (!strncmp(line, "odo_km=", 7)) d.odo_km = strtol(line + 7, NULL, 10);
                else if (!strncmp(line, "avg_kmpl=", 9)) d.avg_kmpl = strtof(line + 9, NULL);
                else if (!strncmp(line, "engine_c=", 9)) d.engine_c = strtof(line + 9, NULL);
                else if (!strncmp(line, "batt_v=", 7)) d.batt_v = strtof(line + 7, NULL);
                else if (!strncmp(line, "fuel_bars=", 10)) d.fuel_bars = (int)strtol(line + 10, NULL, 10);
                else if (!strncmp(line, "trip_km=", 8)) d.trip_km = strtof(line + 8, NULL);
                else if (!strncmp(line, "trip_s=", 7)) d.trip_s = strtol(line + 7, NULL, 10);
            }
            fclose(f);
        }
        if (d.fuel_bars > 8) d.fuel_bars = 8;
    }
    return &d;
}

static void veh_fmt_km(long km, char *out, size_t n) {
    if (km < 0) { snprintf(out, n, "--"); return; }
    char digits[24];
    int len = snprintf(digits, sizeof(digits), "%ld", km), o = 0;
    for (int i = 0; i < len && o + 2 < (int)n; i++) {
        if (i && (len - i) % 3 == 0) out[o++] = ',';
        out[o++] = digits[i];
    }
    out[o] = 0;
}

/* Left of the stage, under the title: value with its unit, caption beneath */
static void veh_home_stats(void) {
    const VehData *d = veh_data();
    char vb[2][32];
    veh_fmt_km(d->odo_km, vb[0], sizeof(vb[0]));
    if (d->avg_kmpl > 0.0f) snprintf(vb[1], sizeof(vb[1]), "%.1f", d->avg_kmpl);
    else snprintf(vb[1], sizeof(vb[1]), "--");
    static const char *unit[2] = {"km", "km/L"}, *cap[2] = {"ODO", "AVG KM/L"};
    for (int i = 0; i < 2; i++) {
        int x = 356, y = 134 + i * 76;
        text_draw(FONT_DISPLAY, x, y, vb[i]);
        if (strcmp(vb[i], "--")) {
            int w = text_w(FONT_DISPLAY, vb[i]);
            text_draw_c(FONT_SECONDARY, x + w + 6, y + 14, unit[i], COL_TXT_SECONDARY);
        }
        text_draw_c(FONT_CAPTION, x + 2, y + 40, cap[i], COL_TXT_SECONDARY);
    }
}

/* Info page (no bike): engine temperature and fuel as two hero panels, battery / trip / trip time as a
 * row of tiles. Everything is centred on the content column. */
#define INFO_X0      360
#define INFO_W       616
#define INFO_HERO_Y  124
#define INFO_HERO_H  200
#define INFO_HERO_W  300
#define INFO_TILE_Y  340
#define INFO_TILE_H  108
#define INFO_TILE_W  194
#define INFO_ENG_MIN 40.0f   /* gauge range, deg C */
#define INFO_ENG_MAX 130.0f
#define INFO_ENG_WARM 105.0f
#define INFO_ENG_HOT  115.0f
#define INFO_ARC_SEGS 27
#define INFO_FUEL_SEG_W 25
#define INFO_FUEL_SEG_H 24
#define INFO_FUEL_GAP   5

static void info_head(int x, int y, int icon, const char *cap) {
    draw_icon(icon, x + 26, y + 26, COL_BMW_ICE, 235);
    text_draw_c(FONT_MV_TAB, x + 44, text_top(FONT_MV_TAB, y + 26), cap, COL_TXT_SECONDARY);
}

/* Value and unit on one baseline, centred on cx (or left-aligned at cx when left) */
static void info_value(int st, int ust, int cx, int base, const char *v, const char *unit, uint32_t col, int left) {
    int has_u = unit && unit[0] && strcmp(v, "--");
    int wv = text_w(st, v), wu = has_u ? text_w(ust, unit) : 0, gap = has_u ? 5 : 0;
    int x = left ? cx : cx - (wv + gap + wu) / 2;
    text_draw_c(st, x, text_top_base(st, base), v, col);
    if (has_u) text_draw_c(ust, x + wv + gap, text_top_base(ust, base), unit, COL_TXT_SECONDARY);
}

static void info_engine(int x, int y, float c) {
    liquid_glass(x, y, INFO_HERO_W, INFO_HERO_H, 16, 0);
    info_head(x, y, ICON_INFO_TEMP, "ENGINE TEMPERATURE");
    const float cx = x + INFO_HERO_W / 2.0f, cy = y + 110.0f, r = 60.0f, a0 = 135.0f, span = 270.0f;
    int known = c > -100.0f;
    float f = known ? (c - INFO_ENG_MIN) / (INFO_ENG_MAX - INFO_ENG_MIN) : 0.0f;
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    uint32_t col = !known ? COL_TXT_SECONDARY : c >= INFO_ENG_HOT ? COL_M_RED : c >= INFO_ENG_WARM ? COL_AMBER : COL_BMW_ICE;
    int lit = (int)lroundf(f * INFO_ARC_SEGS);
    const float seg = span / INFO_ARC_SEGS;
    if (lit) draw_ring_arc(cx, cy, r, 18.0f, a0, seg * lit, col, 26);
    for (int i = 0; i < INFO_ARC_SEGS; i++)
        draw_ring_arc(cx, cy, r, 7.0f, a0 + i * seg + 1.2f, seg - 2.4f, i < lit ? col : COL_WHITE, i < lit ? 245 : 30);
    char v[16];
    if (known) snprintf(v, sizeof(v), "%.0f", c);
    else snprintf(v, sizeof(v), "--");
    info_value(strlen(v) > 2 ? FONT_DISPLAY_L : FONT_GAUGE, FONT_MV_UNIT, (int)cx, (int)cy + 16, v, "\xC2\xB0" "C", COL_TXT_PRIMARY, 0);
    const char *st = !known ? "No data" : c >= INFO_ENG_HOT ? "Overheating" : c >= INFO_ENG_WARM ? "Hot" : c < 60.0f ? "Warming up" : "Normal";
    text_center_c(FONT_CAPTION, (int)cx, (int)cy + 26, st, known ? col : COL_TXT_SECONDARY);
    const float ey = cy + r * 0.7071f + 12.0f, ex = r * 0.7071f;
    text_center_c(FONT_MV_TAB, (int)(cx - ex), (int)ey, "C", COL_TXT_SECONDARY);
    text_center_c(FONT_MV_TAB, (int)(cx + ex), (int)ey, "H", COL_TXT_SECONDARY);
}

static void info_fuel(int x, int y, int bars) {
    liquid_glass(x, y, INFO_HERO_W, INFO_HERO_H, 16, 0);
    info_head(x, y, ICON_INFO_FUEL, "FUEL");
    const int cx = x + INFO_HERO_W / 2;
    int known = bars >= 0;
    uint32_t col = !known ? COL_TXT_SECONDARY : bars <= 1 ? COL_M_RED : bars <= 2 ? COL_AMBER : COL_BMW_ICE;
    char v[8];
    if (known) snprintf(v, sizeof(v), "%d", bars);
    else snprintf(v, sizeof(v), "--");
    info_value(FONT_GAUGE, FONT_MV_UNIT, cx, y + 126, v, "/ 8", COL_TXT_PRIMARY, 0);
    const char *st = !known ? "No data" : bars <= 1 ? "Reserve" : bars <= 2 ? "Low fuel" : bars == 8 ? "Full" : "Fuel level";
    text_center_c(FONT_CAPTION, cx, y + 136, st, known && bars <= 2 ? col : COL_TXT_SECONDARY);
    const int tw = 8 * INFO_FUEL_SEG_W + 7 * INFO_FUEL_GAP, bx = cx - tw / 2, by = y + 158;
    for (int i = 0; i < 8; i++) {
        int sx = bx + i * (INFO_FUEL_SEG_W + INFO_FUEL_GAP);
        if (known && i < bars) {
            fill_rounded_pill(sx - 3, by - 3, INFO_FUEL_SEG_W + 6, INFO_FUEL_SEG_H + 6, 6, col, 24);
            fill_rounded_grad(sx, by, INFO_FUEL_SEG_W, INFO_FUEL_SEG_H, 4, col, col == COL_BMW_ICE ? COL_BMW_SKY : col, 240);
        } else {
            fill_rounded_pill(sx, by, INFO_FUEL_SEG_W, INFO_FUEL_SEG_H, 4, COL_WHITE, 30);
        }
    }
    const int ly = text_top(FONT_MV_TAB, by + INFO_FUEL_SEG_H / 2);
    text_center_c(FONT_MV_TAB, bx - 15, ly, "E", COL_TXT_SECONDARY);
    text_center_c(FONT_MV_TAB, bx + tw + 15, ly, "F", COL_TXT_SECONDARY);
}

static void info_tile(int x, int y, int icon, const char *cap, const char *v, const char *unit, uint32_t col) {
    liquid_glass(x, y, INFO_TILE_W, INFO_TILE_H, 14, 0);
    info_head(x, y, icon, cap);
    info_value(FONT_DISPLAY, FONT_SECONDARY, x + 22, y + 84, v, unit, col, 1);
}

static void render_info(long uptime_s) {
    const VehData *d = veh_data();
    info_engine(INFO_X0, INFO_HERO_Y, d->engine_c);
    info_fuel(INFO_X0 + INFO_W - INFO_HERO_W, INFO_HERO_Y, d->fuel_bars);

    const int gap = (INFO_W - 3 * INFO_TILE_W) / 2;
    char v[3][16];
    const char *u[3] = {"V", "km", "h"};
    uint32_t c[3] = {COL_TXT_PRIMARY, COL_TXT_PRIMARY, COL_TXT_PRIMARY};
    if (d->batt_v > 0.0f) {
        snprintf(v[0], 16, "%.1f", d->batt_v);
        if (d->batt_v < 11.8f) c[0] = COL_AMBER;
    } else snprintf(v[0], 16, "--");
    if (d->trip_km >= 0.0f) snprintf(v[1], 16, "%.1f", d->trip_km);
    else snprintf(v[1], 16, "--");
    long ts = d->trip_s >= 0 ? d->trip_s : uptime_s;
    if (ts >= 3600) snprintf(v[2], 16, "%ld:%02ld", ts / 3600, (ts / 60) % 60);
    else { snprintf(v[2], 16, "%ld", ts / 60); u[2] = "min"; }
    static const char *cap[3] = {"BATTERY", "TRIP", "TRIP TIME"};
    static const int ico[3] = {ICON_INFO_BATT, ICON_INFO_TRIP, ICON_INFO_TIME};
    for (int i = 0; i < 3; i++)
        info_tile(INFO_X0 + i * (INFO_TILE_W + gap), INFO_TILE_Y, ico[i], cap[i], v[i], u[i], c[i]);
}

/* Ride statistics: the RTR Dash "Rides" tab in iDrive form - cost per period, the distance trend and the
 * ride log. UI only for now: rs_rides is sample data until the phone link sends the real log. */
#define RS_X0         360
#define RS_W          616
#define RS_CARD_Y     118
#define RS_CARD_H     106
#define RS_CARD_W     196
#define RS_CHART_Y    234
#define RS_CHART_H    132
#define RS_BAR_TOP    54          /* bar area inside the chart card */
#define RS_BAR_BASE   106
#define RS_LIST_HY    382         /* "ALL RIDES" centre line */
#define RS_LIST_Y0    396
#define RS_LIST_Y1    522
#define RS_DAY_H      26
#define RS_ROW_H      62
#define RS_ROW_GAP    6
#define RS_STAT_X     176         /* first stat column, from the row's left edge */
#define RS_STAT_W     84
#define RS_FUEL_RATE  104.2f      /* rupees per litre */
#define RS_FAST_KMH   100
#define RS_TOP_CEIL   160.0f
#define RS_RUPEE      "\xE2\x82\xB9"
#define RS_DOT        "  \xC2\xB7  "

typedef struct {
    int day, hh, mm, top_kmh, dur_min, kmpl; /* day = days ago */
    float km;
} RsRide;

static const RsRide rs_rides[] = {
    {0, 18, 42, 112, 44, 38, 12.2f},
    {0, 9, 15, 61, 31, 41, 9.6f},
    {1, 19, 5, 54, 48, 43, 24.6f},
    {2, 8, 40, 72, 26, 40, 8.4f},
    {3, 17, 55, 92, 70, 37, 48.2f},
    {5, 10, 20, 68, 35, 42, 14.8f},
    {6, 20, 10, 58, 22, 44, 6.9f},
    {9, 7, 30, 104, 95, 36, 62.5f},
    {12, 18, 0, 66, 40, 41, 18.3f},
    {16, 9, 45, 81, 55, 39, 27.0f},
    {21, 16, 30, 118, 120, 35, 88.4f},
    {27, 11, 10, 63, 30, 42, 11.6f},
};
#define RS_N ((int)(sizeof(rs_rides) / sizeof(rs_rides[0])))

static int rs_period = 1; /* 0 daily, 1 weekly, 2 monthly */
static float rs_scroll = 0.0f;

static float rs_cost(const RsRide *r) { return r->kmpl > 0 ? r->km / (float)r->kmpl * RS_FUEL_RATE : 0.0f; }

/* The UI font has no U+20B9, so the rupee is stroked to the font's cap height (Lucide proportions) */
static float rs_rupee_w(float h) { return h * 0.667f; }

static void rs_rupee(float x, float top, float h, uint32_t col, uint8_t a) {
    float t = fmaxf(1.3f, h * 0.1f);
    x += t * 0.5f; top += t * 0.5f; h -= t;
    float w = rs_rupee_w(h), r = h * 0.278f, bx = x + w * 0.25f;
    draw_line_f(x, top, x + w, top, t, col, a);
    draw_line_f(x, top + r, x + w, top + r, t, col, a);
    draw_line_f(x, top + 2 * r, bx, top + 2 * r, t, col, a);
    draw_ring_arc(bx, top + r, r, t, -90.0f, 180.0f, col, a);
    draw_line_f(x, top + 2 * r, x + w * 0.708f, top + h, t, col, a);
}

/* Text with RS_RUPEE drawn as the stroked sign; returns the width (draw = 0 only measures) */
static int rs_text(int st, int x, int y, const char *s, uint32_t col, uint8_t a, int draw) {
    float cap = style_cap[st], cx = (float)x, top = y + text_styles[st].px * TEXT_ASCENT_EM - cap;
    char seg[96];
    while (*s) {
        const char *q = strstr(s, RS_RUPEE);
        size_t n = q ? (size_t)(q - s) : strlen(s);
        if (n >= sizeof(seg)) n = sizeof(seg) - 1;
        if (n) {
            memcpy(seg, s, n);
            seg[n] = 0;
            if (draw) text_draw_xf(st, cx, y, seg, col, a);
            cx += text_wf(st, seg);
        }
        if (!q) break;
        if (draw) rs_rupee(cx + cap * 0.04f, top, cap, col, a);
        cx += rs_rupee_w(cap) + cap * 0.16f;
        s = q + strlen(RS_RUPEE);
    }
    return (int)(cx - x + 0.5f);
}

static void rs_text_r(int st, int x1, int y, const char *s, uint32_t col) { rs_text(st, x1 - rs_text(st, 0, y, s, col, 0, 0), y, s, col, 255, 1); }

/* Value then a smaller unit on one baseline, left-aligned at x */
static void rs_value(int st, int ust, int x, int base, const char *v, const char *unit, uint32_t col) {
    int w = rs_text(st, x, text_top_base(st, base), v, col, 255, 1);
    if (unit && unit[0]) text_draw_c(ust, x + w + 4, text_top_base(ust, base), unit, COL_TXT_SECONDARY);
}

static void rs_day_label(int days_ago, int with_weekday, char *out, size_t n) {
    static const char *mon[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    static const char *wd[7] = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    tm.tm_mday -= days_ago;
    tm.tm_hour = 12;
    mktime(&tm);
    if (with_weekday) snprintf(out, n, "%s", wd[tm.tm_wday]);
    else snprintf(out, n, "%d %s", tm.tm_mday, mon[tm.tm_mon]);
}

/* Spend and distance in the period, and the average spend per day / week / month that had rides */
static void rs_metrics(int p, float *cost, float *km, float *avg) {
    static const int span[3] = {1, 7, 30}, per[3] = {1, 7, 30};
    float bucket[32] = {0};
    int used[32] = {0}, nb = 0;
    *cost = *km = *avg = 0.0f;
    for (int i = 0; i < RS_N; i++) {
        const RsRide *r = &rs_rides[i];
        if (r->day < span[p]) { *cost += rs_cost(r); *km += r->km; }
        int b = r->day / per[p];
        if (b < 32) { bucket[b] += rs_cost(r); used[b] = 1; }
    }
    for (int b = 0; b < 32; b++) if (used[b]) { *avg += bucket[b]; nb++; }
    if (nb) *avg /= (float)nb;
}

static void rs_period_card(int p, int x, int y) {
    static const char *name[3] = {"DAILY", "WEEKLY", "MONTHLY"}, *span[3] = {"Today", "7 days", "30 days"};
    static const char *per[3] = {"/d", "/w", "/m"};
    float cost, km, avg;
    rs_metrics(p, &cost, &km, &avg);
    int sel = p == rs_period;
    liquid_glass(x, y, RS_CARD_W, RS_CARD_H, 14, sel);
    uint32_t sub = sel ? COL_GLASS_ICE : COL_TXT_SECONDARY;
    text_draw_c(FONT_MV_TAB, x + 18, text_top(FONT_MV_TAB, y + 22), name[p], sel ? COL_WHITE : COL_BMW_ICE);
    int sw = text_w(FONT_CAPTION, span[p]);
    text_draw_c(FONT_CAPTION, x + RS_CARD_W - 18 - sw, text_top(FONT_CAPTION, y + 22), span[p], sub);

    char v[32];
    snprintf(v, sizeof(v), RS_RUPEE "%.0f", cost);
    rs_text(FONT_DISPLAY, x + 16, text_top_base(FONT_DISPLAY, y + 62), v, COL_TXT_PRIMARY, 255, 1);
    text_draw_c(FONT_CAPTION, x + 18, y + 66, "Fuel cost", sub);

    fill_rounded_pill(x + 18, y + 81, RS_CARD_W - 36, 1, 0, COL_WHITE, sel ? 60 : 26);
    snprintf(v, sizeof(v), "%.1f km", km);
    text_draw_c(FONT_BUTTON, x + 18, text_top(FONT_BUTTON, y + 94), v, COL_TXT_PRIMARY);
    snprintf(v, sizeof(v), RS_RUPEE "%.0f%s avg", avg, per[p]);
    rs_text_r(FONT_BUTTON, x + RS_CARD_W - 18, text_top(FONT_BUTTON, y + 94), v, COL_TXT_PRIMARY);
    if (tap_box(x, y, RS_CARD_W, RS_CARD_H)) rs_period = p;
}

static void rs_chart(int x, int y) {
    static const char *title[3] = {"TODAY'S DISTANCE & COST", "7-DAY DISTANCE & COST TREND", "30-DAY DISTANCE & COST TREND"};
    int n = rs_period == 2 ? 30 : 7, hi = 0;
    float km[30] = {0}, mx = 0.0f, cost, tot, avg;
    for (int i = 0; i < RS_N; i++)
        if (rs_rides[i].day < n) km[n - 1 - rs_rides[i].day] += rs_rides[i].km;
    for (int i = 0; i < n; i++) if (km[i] > mx) { mx = km[i]; hi = i; }
    if (rs_period == 0) hi = n - 1;
    rs_metrics(rs_period, &cost, &tot, &avg);

    liquid_glass(x, y, RS_W, RS_CHART_H, 16, 0);
    info_head(x, y, ICON_RS_CHART, title[rs_period]);
    char v[48];
    snprintf(v, sizeof(v), "%.1f km" RS_DOT RS_RUPEE "%.0f", tot, cost);
    rs_text_r(FONT_BUTTON, x + RS_W - 22, text_top(FONT_BUTTON, y + 26), v, COL_TXT_PRIMARY);

    const int bx0 = x + 22, bw_all = RS_W - 44, base = y + RS_BAR_BASE, hmax = RS_BAR_BASE - RS_BAR_TOP;
    const float slot = (float)bw_all / n;
    const int bw = n == 7 ? 40 : 12;
    for (int i = 0; i < n; i++) {
        int cx = bx0 + (int)(slot * i + slot / 2), bxl = cx - bw / 2;
        if (km[i] <= 0.0f) {
            fill_rounded_pill(bxl, base - 3, bw, 3, 1, COL_WHITE, 28);
        } else {
            int h = (int)(km[i] / mx * hmax);
            if (h < 4) h = 4;
            if (i == hi) {
                fill_rounded_pill(bxl - 4, base - h - 4, bw + 8, h + 4, 7, COL_BMW_ICE, 26);
                fill_rounded_grad(bxl, base - h, bw, h, n == 7 ? 6 : 3, COL_BMW_ICE, COL_BMW_SKY, 245);
                snprintf(v, sizeof(v), "%.1f", km[i]);
                text_center_c(FONT_CAPTION, cx, base - h - 16, v, COL_BMW_ICE);
            } else {
                fill_rounded_grad(bxl, base - h, bw, h, n == 7 ? 6 : 3, 0xFF5B7DB8, 0xFF2A4677, 220);
            }
        }
        if (n == 7 || i % 7 == 1 || i == n - 1) {
            int ago = n - 1 - i;
            if (n == 7 && ago == 0) snprintf(v, sizeof(v), "TODAY");
            else rs_day_label(ago, n == 7, v, sizeof(v));
            text_center_c(FONT_TINY, cx, base + 6, v, i == hi ? COL_BMW_ICE : COL_TXT_SECONDARY);
        }
    }
}

static void rs_row(const RsRide *r, int x, int y) {
    liquid_glass(x, y, RS_W, RS_ROW_H, 12, 0);
    char v[5][24];
    snprintf(v[0], 24, "%.1f", r->km);
    rs_value(FONT_HEADLINE, FONT_SECONDARY, x + 18, y + 30, v[0], "km", COL_TXT_PRIMARY);
    snprintf(v[0], 24, "%d:%02d %s", r->hh % 12 ? r->hh % 12 : 12, r->mm, r->hh < 12 ? "AM" : "PM");
    text_draw_c(FONT_CAPTION, x + 19, y + 36, v[0], COL_TXT_SECONDARY);

    float cost = rs_cost(r);
    int avg = r->dur_min > 0 ? (int)(r->km * 60.0f / r->dur_min) : 0;
    if (r->dur_min >= 60) snprintf(v[0], 24, "%dh %dm", r->dur_min / 60, r->dur_min % 60);
    else snprintf(v[0], 24, "%d min", r->dur_min);
    snprintf(v[1], 24, "%d", avg);
    snprintf(v[2], 24, "%d", r->top_kmh);
    if (r->kmpl > 0) snprintf(v[3], 24, "%d", r->kmpl); else snprintf(v[3], 24, "--");
    if (cost > 0.0f) snprintf(v[4], 24, RS_RUPEE "%.0f", cost); else snprintf(v[4], 24, "--");
    static const char *lab[5] = {"DURATION", "AVG KM/H", "TOP KM/H", "KM/L", "FUEL COST"};
    for (int i = 0; i < 5; i++) {
        int sx = x + RS_STAT_X + i * RS_STAT_W;
        uint32_t c = (i == 2 && r->top_kmh > RS_FAST_KMH) ? COL_BMW_ICE : COL_TXT_PRIMARY;
        if (i) fill_rounded_pill(sx - 14, y + 14, 1, 28, 0, COL_WHITE, 22);
        rs_text(FONT_TITLE_L, sx, text_top_base(FONT_TITLE_L, y + 28), v[i], c, 255, 1);
        text_draw_c(FONT_TINY, sx, y + 34, lab[i], COL_TXT_SECONDARY);
    }

    float f = r->top_kmh / RS_TOP_CEIL;
    if (f > 1.0f) f = 1.0f;
    int tx = x + 18, tw = RS_W - 36, ty = y + RS_ROW_H - 10;
    fill_rounded_pill(tx, ty, tw, 3, 1, COL_WHITE, 22);
    if (r->top_kmh > RS_FAST_KMH) fill_rounded_grad(tx, ty, (int)(tw * f), 3, 1, COL_BMW_ICE, COL_BMW_SKY, 240);
    else fill_rounded_pill(tx, ty, (int)(tw * f), 3, 1, COL_GLASS_ICE, 110);
}

static void rs_list(void) {
    char v[48], w[48];
    float tot_h = 0.0f;
    for (int i = 0; i < RS_N; i++) {
        if (!i || rs_rides[i].day != rs_rides[i - 1].day) tot_h += RS_DAY_H;
        tot_h += RS_ROW_H + RS_ROW_GAP;
    }
    const int y0 = RS_LIST_Y0, y1 = RS_LIST_Y1;
    float mx = tot_h - (y1 - y0);
    if (mx < 0.0f) mx = 0.0f;
    if (touch_down && prev_touch_down && press_moved && press_x0 >= RS_X0 && press_x0 < RS_X0 + RS_W + 20 &&
        press_y0 >= y0 && press_y0 < y1)
        rs_scroll -= (float)(touch_y - prev_touch_y);
    if (rs_scroll < 0.0f) rs_scroll = 0.0f;
    if (rs_scroll > mx) rs_scroll = mx;

    draw_icon(ICON_RS_LIST, RS_X0 + 10, RS_LIST_HY, COL_BMW_ICE, 235);
    text_draw_c(FONT_MV_TAB, RS_X0 + 28, text_top(FONT_MV_TAB, RS_LIST_HY), "ALL RIDES", COL_TXT_SECONDARY);
    snprintf(v, sizeof(v), "%d TOTAL", RS_N);
    text_draw_c(FONT_MV_TAB, RS_X0 + RS_W - text_w(FONT_MV_TAB, v), text_top(FONT_MV_TAB, RS_LIST_HY), v, COL_TXT_SECONDARY);

    int c0 = clip_y0, c1 = clip_y1;
    clip_y0 = y0 * SS;
    clip_y1 = y1 * SS;
    float y = y0 - rs_scroll;
    for (int i = 0; i < RS_N; i++) {
        const RsRide *r = &rs_rides[i];
        if (!i || r->day != rs_rides[i - 1].day) {
            if (y + RS_DAY_H > y0 && y < y1) {
                rs_day_label(r->day, 0, v, sizeof(v));
                if (r->day <= 1) {
                    size_t l = strlen(v);
                    snprintf(v + l, sizeof(v) - l, RS_DOT "%s", r->day ? "YESTERDAY" : "TODAY");
                }
                text_draw_c(FONT_MV_TAB, RS_X0 + 4, text_top(FONT_MV_TAB, (int)y + RS_DAY_H / 2), v, COL_TXT_SECONDARY);
                float dk = 0.0f, dc = 0.0f;
                for (int k = i; k < RS_N && rs_rides[k].day == r->day; k++) { dk += rs_rides[k].km; dc += rs_cost(&rs_rides[k]); }
                snprintf(w, sizeof(w), "%.1f km" RS_DOT RS_RUPEE "%.0f", dk, dc);
                rs_text_r(FONT_CAPTION, RS_X0 + RS_W - 4, text_top(FONT_CAPTION, (int)y + RS_DAY_H / 2), w, COL_TXT_SECONDARY);
            }
            y += RS_DAY_H;
        }
        if (y + RS_ROW_H > y0 && y < y1) rs_row(r, RS_X0, (int)y);
        y += RS_ROW_H + RS_ROW_GAP;
    }
    clip_y0 = c0;
    clip_y1 = c1;

    if (mx > 0.0f) {
        const int tx = RS_X0 + RS_W + 10, th = y1 - y0 - 8;
        int thumb = (int)(th * (y1 - y0) / tot_h), off = (int)((th - thumb) * rs_scroll / mx);
        fill_rounded_pill(tx, y0 + 4, 2, th, 1, COL_WHITE, 34);
        fill_rounded_pill(tx, y0 + 4 + off, 2, thumb, 1, COL_WHITE, 150);
    }
}

static void render_rides(void) {
    float km = 0.0f, litres = 0.0f;
    for (int i = 0; i < RS_N; i++) if (rs_rides[i].kmpl > 0) { km += rs_rides[i].km; litres += rs_rides[i].km / rs_rides[i].kmpl; }
    char sub[96];
    if (litres > 0.0f) snprintf(sub, sizeof(sub), "%d rides logged" RS_DOT "%.1f km/L avg" RS_DOT RS_RUPEE "%.1f / L", RS_N, km / litres, RS_FUEL_RATE);
    else snprintf(sub, sizeof(sub), "%d rides logged" RS_DOT RS_RUPEE "%.1f / L", RS_N, RS_FUEL_RATE);
    rs_text(FONT_SECONDARY, 352, 96, sub, COL_TXT_SECONDARY, 255, 1);

    for (int p = 0; p < 3; p++) rs_period_card(p, RS_X0 + p * (RS_CARD_W + (RS_W - 3 * RS_CARD_W) / 2), RS_CARD_Y);
    rs_chart(RS_X0, RS_CHART_Y);
    rs_list();
}

#include "service_view.h"

static void render_vehicle(long uptime_s) {
    svc_env_init();
    draw_icon(ICON_BACK, 66, 96, COL_WHITE, 235);
    if (hit_box(34, 64, 64, 64)) current_view = VIEW_HOME;
    ico_car_top(40, 300, COL_WHITE, 200);

    veh_menu();
    const VehPage *pg = &veh_pages[veh_sel];
    text_draw(FONT_HEADLINE, 352, 66, pg->title);
    if (pg->sub[0]) text_draw(FONT_SECONDARY, 352, 96, pg->sub);

    if (veh_sel == VP_INFO) {
        car_bg_valid = 0;
        render_info(uptime_s);
        return;
    }
    if (veh_sel == VP_RIDES) {
        car_bg_valid = 0;
        render_rides();
        return;
    }
    if (veh_sel == VP_SERVICE) {
        car_bg_valid = 0;
        render_service();
        return;
    }
    veh_stage_light();
    if (veh_sel == VP_ORCH) {
        /* The bike's own ride mode wins while RTR Dash relays it: Urban 0, Sport 1, Rain 2 (+9 at night) */
        const link_shm_t *b = bike_live();
        int m = b ? (b->bike_mode >= 9 ? b->bike_mode - 9 : b->bike_mode) : -1;
        if (m >= 0 && m <= 2) veh_seg[VP_ORCH] = m;
    }
    if (veh_sel == VP_ORCH) veh_home_stats(); /* before the stage, so its cached background keeps the text */
    draw_car_stage(veh_sel == VP_CONN ? CAR3D_HELMET : CAR3D_BIKE);
    if (veh_sel == VP_CONN) {
        text_center_c(FONT_BODY, CAR_SX + CAR_SW / 2, text_top(FONT_BODY, 470), "Connect Helmet Intercom to your phone", COL_TXT_SECONDARY);
        return;
    }

    veh_segments(pg);
}

/* Settings: same rail and content column as Vehicle - Display, Sound, Hotspot, Power */
enum { SP_DISPLAY, SP_SOUND, SP_HOTSPOT, SP_POWER, SP_COUNT };

static const struct { const char *menu, *sub; int icon; } set_pages[SP_COUNT] = {
    [SP_DISPLAY] = {"Display", "Screen brightness", ICON_VEH_DISPLAY},
    [SP_SOUND]   = {"Sound", "Phone media volume", ICON_VEH_AUDIO},
    [SP_HOTSPOT] = {"Hotspot", "Wi-Fi network for the phone link", ICON_VEH_CONNECT},
    [SP_POWER]   = {"Power", "Restart or switch off ApacheOS", ICON_VEH_POWER},
};

static int set_sel = SP_DISPLAY;
static float set_scroll = 0.0f;

#define SET_PANEL_H  176
#define SET_TRACK_H  8
#define SET_KNOB_R   11.0f

/* Glass panel with a big percentage and a draggable track; returns the dragged percentage or -1 */
static int set_slider(int y, int icon, const char *cap, int pct) {
    const int x = INFO_X0, w = INFO_W;
    liquid_glass(x, y, w, SET_PANEL_H, 16, 0);
    info_head(x, y, icon, cap);
    char v[8];
    snprintf(v, sizeof(v), "%d", pct);
    info_value(FONT_GAUGE, FONT_MV_UNIT, x + 22, y + 104, v, "%", COL_TXT_PRIMARY, 1);

    const int tx = x + 32, tw = w - 64, ty = y + 134;
    int fw = tw * pct / 100;
    fill_rounded_pill(tx, ty, tw, SET_TRACK_H, SET_TRACK_H / 2, COL_WHITE, 30);
    if (fw > 0) {
        fill_rounded_pill(tx - 3, ty - 3, fw + 6, SET_TRACK_H + 6, 6, COL_BMW_ICE, 24);
        fill_rounded_grad(tx, ty, fw, SET_TRACK_H, SET_TRACK_H / 2, COL_BMW_ICE, COL_BMW_SKY, 240);
    }
    draw_circle_f((float)(tx + fw), ty + SET_TRACK_H / 2.0f, SET_KNOB_R, COL_WHITE, 245);

    if (!drag_box(tx - 20, ty - 34, tw + 40, SET_TRACK_H + 60)) return -1;
    int p = (touch_x - tx) * 100 / tw;
    return p < 0 ? 0 : p > 100 ? 100 : p;
}

static void set_display(void) {
    int p = set_slider(INFO_HERO_Y, ICON_VEH_DISPLAY, "BRIGHTNESS", brightness_pct());
    if (p >= 0) write_brightness((p * 255 + 50) / 100);
}

static void set_sound(void) {
    volume_sync();
    int p = set_slider(INFO_HERO_Y, ICON_VEH_AUDIO, "VOLUME", volume_pct);
    if (p >= 0 && p != volume_pct) volume_set(p);
}

/* Hotspot state is read from hostapd's control socket; a toggle shows the requested state until
 * the script catches up (bring-up from cold can take several seconds) */
#define HOTSPOT_SETTLE_S 15
static int hotspot_want = -1;
static time_t hotspot_t0;
#ifdef __APPLE__
static int hotspot_sim = 1;
#endif

static int hotspot_running(void) {
#ifdef __APPLE__
    return hotspot_sim;
#else
    return access("/run/hostapd/ap0", F_OK) == 0;
#endif
}

static int hotspot_state(void) {
    int on = hotspot_running();
    if (hotspot_want >= 0 && (on == hotspot_want || time(NULL) - hotspot_t0 > HOTSPOT_SETTLE_S))
        hotspot_want = -1;
    return hotspot_want >= 0 ? hotspot_want : on;
}

static void hotspot_set(int on) {
    hotspot_want = on;
    hotspot_t0 = time(NULL);
#ifdef __APPLE__
    hotspot_sim = on;
#else
    pid_t p = fork();
    if (p == 0) {
        if (fork() == 0) {
            setsid();
            execl("/bin/sh", "sh", "/sbin/apacheos-hotspot.sh", on ? "on" : "off", (char *)NULL);
        }
        _exit(0);
    }
    if (p > 0) waitpid(p, NULL, 0);
#endif
}

static void set_hotspot(void) {
    const int x = INFO_X0, y = INFO_HERO_Y, w = INFO_W;
    int on = hotspot_state(), pending = hotspot_want >= 0;
    liquid_glass(x, y, w, SET_PANEL_H, 16, 0);
    info_head(x, y, ICON_VEH_CONNECT, "WI-FI HOTSPOT");
    text_draw(FONT_TITLE_L, x + 22, y + 74, "ApacheOS");
    text_draw_c(FONT_SECONDARY, x + 22, y + 102,
                pending ? (on ? "Turning on..." : "Turning off...")
                        : (on ? "On - phone link available" : "Off - phone link disconnected"),
                COL_TXT_SECONDARY);

    const int sw = 88, sh = 48, sx = x + w - sw - 28, sy = y + (SET_PANEL_H - sh) / 2;
    if (on) fill_rounded_grad(sx, sy, sw, sh, sh / 2, COL_BMW_ICE, COL_BMW_SKY, 240);
    else    fill_rounded_pill(sx, sy, sw, sh, sh / 2, COL_WHITE, 30);
    draw_circle_f(on ? sx + sw - sh / 2.0f : sx + sh / 2.0f, sy + sh / 2.0f, sh / 2.0f - 5.0f, COL_WHITE, 245);

    if (tap_box(x, y, w, SET_PANEL_H)) hotspot_set(!on);
}

static void set_power(void) {
    static const int icon[2] = {ICON_PWR_RESTART, ICON_PWR_OFF};
    static const char *label[2] = {"Restart", "Power off"};
    static const uint32_t tint[2] = {COL_BMW_SKY, COL_M_RED};
    const int w = INFO_HERO_W, h = INFO_HERO_H;
    for (int i = 0; i < 2; i++) {
        int x = i ? INFO_X0 + INFO_W - w : INFO_X0, y = INFO_HERO_Y;
        float cx = x + w / 2.0f, cy = y + 84.0f;
        liquid_glass(x, y, w, h, 16, 0);
        draw_circle_f(cx, cy, 36.0f, tint[i], 70);
        draw_ring_arc(cx, cy, 35.25f, 1.5f, 0.0f, 360.0f, tint[i], 230);
        draw_icon(icon[i], cx, cy, COL_WHITE, 255);
        text_center(FONT_TITLE_L, (int)cx, y + 146, label[i]);
        if (!tap_box(x, y, w, h)) continue;
#ifndef __APPLE__
        sync();
        reboot(i ? RB_POWER_OFF : RB_AUTOBOOT);
#else
        if (i) running = 0;
#endif
    }
}

static void render_system(void) {
    draw_icon(ICON_BACK, 66, 96, COL_WHITE, 235);
    if (hit_box(34, 64, 64, 64)) current_view = VIEW_HOME;

    RailItem it[SP_COUNT];
    for (int i = 0; i < SP_COUNT; i++) it[i] = (RailItem){set_pages[i].menu, set_pages[i].icon};
    side_rail("Settings", it, SP_COUNT, &set_sel, &set_scroll);
    text_draw(FONT_HEADLINE, 352, 66, set_pages[set_sel].menu);
    text_draw(FONT_SECONDARY, 352, 96, set_pages[set_sel].sub);

    switch (set_sel) {
    case SP_DISPLAY: set_display(); break;
    case SP_SOUND:   set_sound(); break;
    case SP_HOTSPOT: set_hotspot(); break;
    default:        set_power(); break;
    }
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
    art_sync();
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
    if (cs != last_call_state) {
        if (cs == LINK_CALL_RINGING) call_silenced = 0;
        if (cs == LINK_CALL_ACTIVE || cs == LINK_CALL_DIALING) call_hidden = 0;
    }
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
    if (hit_box(cx - 8, 0, cw + 16, 38)) call_hidden = 0;
}

static void draw_not_linked(int cx, int cy) {
    text_center(FONT_HEADLINE, cx, cy - 30, "Phone not connected");
    text_center_c(FONT_BUTTON, cx, cy + 6, "Join the ApacheOS Wi-Fi and open ApacheOS Link", COL_TXT_SECONDARY);
}

/* Telephone (iDrive X): phone + menu on the left, the selected list on the right. Positions measured off
 * the iDrive X reference as proportions of its screen, converted to 1024x600. */
#define PHONE_TOP_CY       96          /* back chevron, gear, filter tabs */
#define PHONE_BACK_X       84
#define PHONE_SEARCH_X     (PHONE_GEAR_X - 64) /* contact search, left of the gear */
#define PHONE_GEAR_X       962
#define PHONE_DEV_X        130         /* slim smartphone render */
#define PHONE_DEV_Y        80
#define PHONE_DEV_W        44
#define PHONE_DEV_H        108
#define PHONE_DEV_R        8
#define PHONE_DEV_BEZEL    2
#define PHONE_DEV_COL_BEZEL 0xFF0D1117
#define PHONE_DEV_COL_TL   0xFF8CC4F5  /* screen gradient, top-left ... */
#define PHONE_DEV_COL_BR   0xFF1F4E9C  /* ... to bottom-right */
#define PHONE_DEV_GLOSS_A  0.13f       /* diagonal reflection, white */
#define PHONE_NAME_X       (PHONE_DEV_X + PHONE_DEV_W + 21)
#define PHONE_NAME_DY      11          /* name / status lines either side of the phone's centre */
#define PHONE_STAT_DY      13
#define PHONE_MENU_Y0      234         /* centre of "Calls" */
#define PHONE_MENU_PITCH   58
#define PHONE_MENU_ICON_X  134         /* icon centre */
#define PHONE_MENU_GAP     12          /* icon edge to text */
#define PHONE_MENU_ICON_PX 18
#define PHONE_PANE_X       384         /* right pane: left edge ... */
#define PHONE_PANE_X1      980         /* ... and right edge */
#define PHONE_PANE_Y1      504         /* list bottom (above the dock) */
#define TAB_X0             412         /* "All" pill left edge */
#define TAB_H              30
#define TAB_PAD_X          14
#define TAB_MIN_W          88          /* the pill keeps this width, content centred */
#define TAB_ICON_GAP       8
#define TAB_GAP            24
#define TAB_STROKE         1.5f
#define CALL_LIST_Y0       138         /* first row top */
#define CALL_ROW_H         52
#define CALL_ICON_X        (PHONE_PANE_X + 12)
#define CALL_TEXT_X        (PHONE_PANE_X + 34)
#define CALL_NAME_DY       15          /* name line centre below the row top */
#define CALL_META_DY       36          /* second line centre */
#define CALL_TIME_X1       914         /* timestamp right edge */
#define CALL_BTN_CX        947         /* contact button */
#define CALL_BTN_SZ        32
#define CALL_BTN_R         3
#define CALL_BTN_A         64          /* black at 25% */
#define PH_COL_BLUE        0xFF4FA3FF
#define PH_COL_TEXT        0xFFF2F4F7
#define PH_COL_GREY        0xFF9AA4B2
#define PH_COL_TAB_OFF     0xFFB8C0CC
#define PH_COL_MISSED      0xFFE5484D
#define PH_COL_BATTERY     0xFF3DDC84

enum { TAB_CALLS, TAB_FAVS, TAB_CONTACTS, TAB_DIAL };
static int phone_tab = TAB_CALLS, calls_missed_only = 0;
static float phone_scroll[4];
static char dial_buf[32];

/* Slim smartphone: thin dark bezel, diagonal sky-to-deep-blue screen, soft glossy band from the top left */
static void draw_phone_device(int lx, int ly) {
    float x = lx * SS, y = ly * SS, w = PHONE_DEV_W * SS, h = PHONE_DEV_H * SS, b = PHONE_DEV_BEZEL * SS;
    float cx = x + w * 0.5f, cy = y + h * 0.5f, r = PHONE_DEV_R * SS, ri = r - b;
    for (int yy = (int)y; yy < (int)(y + h); yy++) {
        for (int xx = (int)x; xx < (int)(x + w); xx++) {
            float px = xx + 0.5f, py = yy + 0.5f;
            float co = 0.5f - rrect_sdf(px, py, cx, cy, w * 0.5f, h * 0.5f, r);
            if (co <= 0.0f) continue;
            if (co > 1.0f) co = 1.0f;
            float ci = 0.5f - rrect_sdf(px, py, cx, cy, w * 0.5f - b, h * 0.5f - b, ri);
            ci = ci < 0.0f ? 0.0f : (ci > 1.0f ? 1.0f : ci);
            float u = (px - x) / w, v = (py - y) / h;
            float t = (u * w + v * h) / (w + h);
            uint32_t c = lerp_col(PHONE_DEV_COL_TL, PHONE_DEV_COL_BR, t * t * (3.0f - 2.0f * t));
            /* Reflection: brighter above the line from the top-right corner to 62% down the left edge */
            float ld = (v - 0.62f * (1.0f - u)) * h; /* <0 above the line, canvas px */
            float g = ld < 0.0f ? 1.0f : expf(-ld * ld / (18.0f * SS * SS));
            g *= 1.0f - 0.6f * v;
            c = mix_px(c, 0xFFFFFFFF, (uint32_t)(g * PHONE_DEV_GLOSS_A * 255.0f));
            c = mix_px(PHONE_DEV_COL_BEZEL, c, (uint32_t)(ci * 255.0f));
            blend_px(xx, yy, c, (uint8_t)(co * 255.0f));
        }
    }
}

/* Four rising bars, ~10 px tall; lvl -1 = unknown */
static void draw_signal_bars(int x, int cy, int lvl) {
    for (int i = 0; i < 4; i++) {
        int bh = 3 + i * 2 + (i == 3);
        fill_rounded_pill(x + i * 3, cy + 5 - bh, 2, bh, 0, COL_WHITE, lvl > i ? 215 : 70);
    }
}

static void draw_phone_battery(int x, int cy, int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    stroke_rounded((float)x, (float)(cy - 5), 19.0f, 10.0f, 2.5f, 1.0f, COL_WHITE, 120);
    fill_rounded_pill(x + 20, cy - 2, 2, 4, 1, COL_WHITE, 120);
    int fw = (15 * pct + 50) / 100;
    if (fw > 0) fill_rounded_pill(x + 2, cy - 3, fw, 6, 1, pct <= 20 ? PH_COL_MISSED : PH_COL_BATTERY, 255);
}

/* Dial: a 3x4 keypad of dots */
static void ico_keypad_dots(float cx, float cy, uint32_t col, uint8_t a) {
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 3; c++) draw_circle_f(cx + (c - 1) * 5.0f, cy + (r - 1.5f) * 4.6f, 1.25f, col, a);
}

static void draw_phone_not_linked(void) {
    int cx = (PHONE_PANE_X + PHONE_PANE_X1) / 2, cy = PHONE_DEV_Y + (PHONE_PANE_Y1 - PHONE_DEV_Y) * 2 / 5;
    text_center(FONT_PH_EMPTY, cx, text_top(FONT_PH_EMPTY, cy), "Phone not connected");
    text_center(FONT_PH_META, cx, text_top(FONT_PH_META, cy + 26), "Join the ApacheOS Wi-Fi and open ApacheOS Link");
}

/* One filter tab: outlined pill when selected, bare grey text otherwise. Returns its slot width. */
static int phone_filter_tab(int x, int icon, uint32_t icol, const char *label, int sel) {
    int tw = text_w(FONT_PH_TAB, label), cw = 14 + TAB_ICON_GAP + tw, w = cw + 2 * TAB_PAD_X;
    if (w < TAB_MIN_W) w = TAB_MIN_W; /* fixed slots: nothing moves when the selection changes */
    int y = PHONE_TOP_CY - TAB_H / 2, ix = x + (w - cw) / 2;
    if (sel) stroke_rounded(x + 0.75f, y + 0.75f, w - 1.5f, TAB_H - 1.5f, TAB_H * 0.5f - 0.75f, TAB_STROKE, PH_COL_BLUE, 255);
    draw_icon(icon, ix + 7.0f, PHONE_TOP_CY, icol, 235);
    text_draw_c(FONT_PH_TAB, ix + 14 + TAB_ICON_GAP, text_top(FONT_PH_TAB, PHONE_TOP_CY), label, sel ? PH_COL_TEXT : PH_COL_TAB_OFF);
    return w;
}

/* One list row: icon, name over a grey second line, optional right-aligned time and contact button */
static void phone_row(int y, int icon, uint32_t icol, const char *l1, const char *l2, const char *right, int card) {
    if (icon >= 0) draw_icon(icon, CALL_ICON_X, y + CALL_NAME_DY, icol, 230);
    int rw = right ? text_w(FONT_PH_META, right) : 0;
    text_clip_x1 = right ? CALL_TIME_X1 - rw - 16 : (card ? CALL_BTN_CX - CALL_BTN_SZ / 2 - 12 : PHONE_PANE_X1); text_fade_w = 28;
    text_draw(FONT_BODY, CALL_TEXT_X, text_top(FONT_BODY, y + CALL_NAME_DY), l1);
    if (l2 && l2[0]) text_draw(FONT_PH_META, CALL_TEXT_X, text_top(FONT_PH_META, y + CALL_META_DY), l2);
    text_clip_x1 = 1 << 30; text_fade_w = 0;
    if (right) text_draw(FONT_PH_META, CALL_TIME_X1 - rw, text_top(FONT_PH_META, y + CALL_NAME_DY), right);
    if (card) {
        int bx = CALL_BTN_CX - CALL_BTN_SZ / 2, by = y + CALL_ROW_H / 2 - CALL_BTN_SZ / 2;
        fill_rounded_pill(bx, by, CALL_BTN_SZ, CALL_BTN_SZ, CALL_BTN_R, 0xFF000000, CALL_BTN_A);
        draw_icon(ICON_PH_CARD, CALL_BTN_CX, y + CALL_ROW_H / 2, PH_COL_TEXT, 225);
    }
}

static void phone_list_scroll(int tab, int n, int y0, int y1) {
    float mx = (float)(n * CALL_ROW_H - (y1 - y0));
    if (mx < 0) mx = 0;
    if (touch_down && prev_touch_down && press_moved && press_x0 >= PHONE_PANE_X && press_y0 >= y0 && press_y0 < y1)
        phone_scroll[tab] -= (float)(touch_y - prev_touch_y);
    if (phone_scroll[tab] < 0) phone_scroll[tab] = 0;
    if (phone_scroll[tab] > mx) phone_scroll[tab] = mx;
}

static int phone_row_tap(int y, int x1) {
    return press_y0 >= CALL_LIST_Y0 && press_y0 < PHONE_PANE_Y1 && tap_box(PHONE_PANE_X, y, x1 - PHONE_PANE_X, CALL_ROW_H - 1);
}

/* Contact index for a call: same last 10 digits, else the same name; -1 if none */
static int phone_find_contact(const char *num, const char *name) {
    char want[24];
    int wl = 0;
    for (const char *p = num; *p && wl < 23; p++) if (*p >= '0' && *p <= '9') want[wl++] = *p;
    want[wl] = 0;
    const char *wt = wl > 10 ? want + wl - 10 : want;
    for (uint32_t i = 0; i < link_shm->contact_count && i < LINK_MAX_CONTACTS; i++) {
        char d[24], cn[48];
        int dl = 0;
        for (const char *p = link_shm->contacts[i].number; *p && dl < 23 && p < link_shm->contacts[i].number + 24; p++)
            if (*p >= '0' && *p <= '9') d[dl++] = *p;
        d[dl] = 0;
        if (wl >= 6 && dl >= 6 && !strcmp(dl > 10 ? d + dl - 10 : d, wt)) return (int)i;
        LINK_TEXT(link_shm->contacts[i].name, cn);
        if (name && name[0] && !strcmp(cn, name)) return (int)i;
    }
    return -1;
}

static void contact_search_pick(int ci) {
    sel_contact = ci;
    phone_tab = TAB_CONTACTS;
    current_view = VIEW_PHONE;
    map_search_open = 0;
    force_full = 1;
}

static void render_phone(void) {
    draw_icon(ICON_PH_BACK, PHONE_BACK_X, PHONE_TOP_CY, COL_WHITE, 235);
    if (hit_box(PHONE_BACK_X - 30, PHONE_TOP_CY - 30, 60, 60)) current_view = VIEW_HOME;
    draw_icon(ICON_PH_GEAR, PHONE_GEAR_X, PHONE_TOP_CY, COL_WHITE, 225);
    if (hit_box(PHONE_GEAR_X - 30, PHONE_TOP_CY - 30, 60, 60)) current_view = VIEW_SYSTEM;
    ico_car_top(40, 300, COL_WHITE, 200);

    int up = link_up();
    draw_phone_device(PHONE_DEV_X, PHONE_DEV_Y);
    int pcy = PHONE_DEV_Y + PHONE_DEV_H / 2;
    if (up) {
        char dev[48];
        LINK_TEXT(link_shm->device, dev);
        text_clip_x1 = PHONE_PANE_X - 16; text_fade_w = 20;
        text_draw_c(FONT_BODY, PHONE_NAME_X, text_top(FONT_BODY, pcy - PHONE_NAME_DY), dev[0] ? dev : "My Phone", PH_COL_BLUE);
        text_clip_x1 = 1 << 30; text_fade_w = 0;
        draw_signal_bars(PHONE_NAME_X, pcy + PHONE_STAT_DY, link_shm->signal_level);
        if (link_shm->battery_pct >= 0) draw_phone_battery(PHONE_NAME_X + 20, pcy + PHONE_STAT_DY, link_shm->battery_pct);
    } else {
        text_draw_c(FONT_BODY, PHONE_NAME_X, text_top(FONT_BODY, pcy - PHONE_NAME_DY), "My Phone", PH_COL_GREY);
        text_draw(FONT_PH_META, PHONE_NAME_X, text_top(FONT_PH_META, pcy + PHONE_STAT_DY), "Not connected");
    }

    static const char *menu[4] = {"Calls", "Favourites", "Contacts", "Dial"};
    static const int micon[4] = {ICON_PH_CALLS, ICON_PH_FAV, ICON_PH_CONTACTS, -1};
    if (sel_contact >= 0) phone_tab = TAB_CONTACTS;
    for (int i = 0; i < 4; i++) {
        int my = PHONE_MENU_Y0 + i * PHONE_MENU_PITCH;
        uint32_t c = phone_tab == i ? PH_COL_BLUE : PH_COL_TEXT;
        if (micon[i] >= 0) draw_icon(micon[i], PHONE_MENU_ICON_X, my, c, 240);
        else ico_keypad_dots(PHONE_MENU_ICON_X, my, c, 240);
        text_draw_c(FONT_BODY, PHONE_MENU_ICON_X + PHONE_MENU_ICON_PX / 2 + PHONE_MENU_GAP, text_top(FONT_BODY, my), menu[i], c);
        if (tap_box(PHONE_MENU_ICON_X - 20, my - PHONE_MENU_PITCH / 2, 220, PHONE_MENU_PITCH)) { phone_tab = i; sel_contact = -1; }
    }

    if (!up) { draw_phone_not_linked(); return; }
    const int ly0 = CALL_LIST_Y0, ly1 = PHONE_PANE_Y1, rh = CALL_ROW_H;
    const int empty_cx = (PHONE_PANE_X + PHONE_PANE_X1) / 2, empty_cy = CALL_LIST_Y0 + 20;

    if (phone_tab == TAB_CALLS) {
        int aw = phone_filter_tab(TAB_X0, ICON_PH_TAB_ALL, calls_missed_only ? PH_COL_TAB_OFF : PH_COL_TEXT, "All", !calls_missed_only);
        int mx = TAB_X0 + aw + TAB_GAP;
        int mw = phone_filter_tab(mx, ICON_PH_TAB_MISSED, PH_COL_MISSED, "Missed", calls_missed_only);
        if (tap_box(TAB_X0 - 6, PHONE_TOP_CY - 24, aw + 12, 48)) { calls_missed_only = 0; phone_scroll[TAB_CALLS] = 0; }
        if (tap_box(mx - 6, PHONE_TOP_CY - 24, mw + 12, 48)) { calls_missed_only = 1; phone_scroll[TAB_CALLS] = 0; }

        int idx[LINK_MAX_CALLS], n = 0;
        for (uint32_t i = 0; i < link_shm->call_count && i < LINK_MAX_CALLS; i++)
            if (!calls_missed_only || link_shm->calls[i].kind == LINK_CALL_MISSED) idx[n++] = (int)i;
        if (n == 0) {
            text_center_c(FONT_BODY, empty_cx, text_top(FONT_BODY, empty_cy), "No calls", PH_COL_GREY);
            return;
        }
        phone_list_scroll(TAB_CALLS, n, ly0, ly1);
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
            int missed = c->kind == LINK_CALL_MISSED;
            int ic = missed ? ICON_PH_ROW_MISSED : c->kind == LINK_CALL_OUT ? ICON_PH_ROW_OUT : ICON_PH_ROW_IN;
            phone_row(y, ic, missed ? PH_COL_MISSED : PH_COL_TAB_OFF, name[0] ? name : (num[0] ? num : "Unknown"), lbl, when, 1);
            if (press_y0 >= ly0 && press_y0 < ly1 && tap_box(CALL_BTN_CX - 26, y, 52, rh - 1)) {
                int ci = phone_find_contact(num, name);
                if (ci >= 0) { sel_contact = ci; phone_tab = TAB_CONTACTS; }
                else if (num[0]) { snprintf(dial_buf, sizeof(dial_buf), "%s", num); phone_tab = TAB_DIAL; }
            } else if (num[0] && phone_row_tap(y, CALL_BTN_CX - 26)) {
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
        text_draw_c(FONT_PH_TAB, TAB_X0, text_top(FONT_PH_TAB, PHONE_TOP_CY), hdr, PH_COL_TAB_OFF);
        if (!favs && total) {
            ico_search(PHONE_SEARCH_X, PHONE_TOP_CY, 10.0f, COL_WHITE, 240);
            if (tap_box(PHONE_SEARCH_X - 26, PHONE_TOP_CY - 26, 52, 52)) { contact_search_open(); return; }
        }
        if (n == 0) {
            text_center_c(FONT_BODY, empty_cx, text_top(FONT_BODY, empty_cy), favs ? "No favourites" : "No contacts", PH_COL_GREY);
            if (favs) text_center(FONT_PH_META, empty_cx, text_top(FONT_PH_META, empty_cy + 26), "Star contacts on your phone to see them here");
            return;
        }
        if (!favs && sel_contact >= 0 && sel_contact < total) {
            float want = (float)(sel_contact * rh);
            phone_scroll[TAB_CONTACTS] = want;
        }
        phone_list_scroll(phone_tab, n, ly0, ly1);
        clip_y0 = ly0 * SS; clip_y1 = ly1 * SS;
        int first = (int)phone_scroll[phone_tab] / rh;
        for (int k = first; k < n && k < first + (ly1 - ly0) / rh + 2; k++) {
            int y = ly0 + k * rh - (int)phone_scroll[phone_tab];
            const link_contact_t *c = &link_shm->contacts[idx[k]];
            char name[48], num[24];
            LINK_TEXT(c->name, name);
            LINK_TEXT(c->number, num);
            if (!favs && idx[k] == sel_contact)
                fill_rounded_pill(PHONE_PANE_X, y + 2, PHONE_PANE_X1 - PHONE_PANE_X, rh - 4, CALL_BTN_R, COL_BMW_SKY, 60);
            phone_row(y, c->fav ? ICON_PH_FAV : ICON_PH_CARD, c->fav ? PH_COL_BLUE : PH_COL_TAB_OFF, name[0] ? name : num, num, NULL, 0);
            if (num[0] && phone_row_tap(y, PHONE_PANE_X1)) link_cmd("dial %s", num);
        }
        clip_y0 = 0; clip_y1 = PH;
        if (touch_down && press_moved) sel_contact = -1;
    } else {
        /* Dial pad */
        size_t dl = strlen(dial_buf);
        int tw = text_w(FONT_DISPLAY, dial_buf);
        if (dl) text_draw(FONT_DISPLAY, 700 - tw / 2, 84, dial_buf);
        else text_center_c(FONT_BODY, 700, text_top(FONT_BODY, PHONE_TOP_CY + 8), "Enter a number", PH_COL_GREY);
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

/* ---- Call screen: full-screen takeover in the iDrive X welcome style. A dark navy panel on the left
 * holds the caller photo and name; a lighter blue panel on the right, split on a slanted seam, carries
 * the state in light spaced caps ("INCOMING CALL", "CALLING", the live timer) and the call buttons.
 * One photo serves every caller: CALL_AV_PATH (or $APACHEOS_CALLER) if present, else a drawn bust. ---- */
#define CALL_SEAM_TOP     486      /* seam x at the top and bottom edges */
#define CALL_SEAM_BOT     418
#define CALL_AV_X         232      /* caller photo centre */
#define CALL_AV_Y         262
#define CALL_AV_R         66
#define CALL_AV_RING      3.0f     /* white ring around the photo */
#define CALL_AV_PATH      "/usr/share/apacheos/caller.jpg"
#define CALL_RCX          742      /* right panel content centre */
#define CALL_CAP_Y        190      /* small caps line above the headline, cap centre */
#define CALL_HERO_Y       240      /* headline cap centre */
#define CALL_SUB_Y        290
#define CALL_BTN_Y        428
#define CALL_KEY_R        34.0f
#define CALL_BTN_DX       130      /* three buttons while ringing */
#define CALL_BTN_DX2      84       /* two buttons in a call */
#define CALL_COL_LEFT_T   0xFF0C1A34
#define CALL_COL_LEFT_B   0xFF060D1B
#define CALL_COL_LEFT_GL  0xFF15294B
#define CALL_COL_RIGHT_T  0xFF1A55A0
#define CALL_COL_RIGHT_B  0xFF0A2552
#define CALL_COL_GLOW     0xFF45A2EE
#define CALL_COL_SEAM     0xFF9FD0FF
#define CALL_COL_TEXT     0xFFD8EEFF
#define CALL_COL_CAP      0xFFA9D2F7
#define CALL_COL_LABEL    0xFFC6DCF2
#define CALL_COL_RED      0xFFE5484D
#define CALL_COL_GREEN    0xFF22B45A
#define CALL_COL_INK      0xFF0B2A5C   /* icon on a white button */

static int call_screen_on(void) {
    if (!link_up()) return 0;
    int cs = link_shm->call_state;
    if (cs == LINK_CALL_RINGING) return 1;
    return (cs == LINK_CALL_ACTIVE || cs == LINK_CALL_DIALING) && !call_hidden;
}

static float call_clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

static float call_glow(float fx, float fy, float gx, float gy, float rx, float ry) {
    float dx = (fx - gx) / rx, dy = (fy - gy) / ry;
    return expf(-(dx * dx + dy * dy));
}

static uint32_t *call_bg = NULL;

static void call_bg_rows(int i0, int i1, void *ctx) {
    (void)ctx;
    for (int y = i0; y < i1; y++) {
        float fy = ((float)y + 0.5f) / PH;
        float seam = (CALL_SEAM_TOP + (CALL_SEAM_BOT - CALL_SEAM_TOP) * fy) * SS;
        uint32_t *row = &call_bg[y * PW];
        for (int x = 0; x < PW; x++) {
            float fx = ((float)x + 0.5f) / PW;
            float dx = (float)x + 0.5f - seam;
            uint32_t c;
            if (dx < 1.0f) {
                c = lerp_col(CALL_COL_LEFT_T, CALL_COL_LEFT_B, fy);
                c = mix_px(c, CALL_COL_LEFT_GL, (uint32_t)(call_glow(fx, fy, 0.22f, 0.44f, 0.30f, 0.48f) * 0.70f * 255.0f));
            } else {
                c = 0;
            }
            if (dx > -1.0f) {
                float t = call_clamp01(0.55f * fy + 0.60f * (fx - 0.42f));
                uint32_t r = lerp_col(CALL_COL_RIGHT_T, CALL_COL_RIGHT_B, t);
                r = mix_px(r, CALL_COL_GLOW, (uint32_t)(call_glow(fx, fy, 0.64f, 0.20f, 0.24f, 0.46f) * 0.78f * 255.0f));
                float band = (dx - 170.0f * SS) / (110.0f * SS);
                r = mix_px(r, CALL_COL_GLOW, (uint32_t)(expf(-band * band) * (1.0f - fy) * 0.16f * 255.0f));
                r = mix_px(r, 0xFF061632, (uint32_t)(expf(-dx / (46.0f * SS)) * 0.30f * 255.0f));
                float cov = call_clamp01(dx + 0.5f);
                c = (dx < 1.0f) ? mix_px(c, r, (uint32_t)(cov * 255.0f)) : r;
            }
            float edge = fabsf(dx) / (1.1f * SS);
            if (edge < 3.0f) c = mix_px(c, CALL_COL_SEAM, (uint32_t)(expf(-edge * edge) * 70.0f));
            row[x] = c;
        }
    }
}

static void call_bg_build(void) {
    call_bg = (uint32_t *)malloc(sizeof(uint32_t) * PW * PH);
    if (call_bg) par_for(PH, call_bg_rows, NULL);
}

static float call_smin(float a, float b, float k) {
    float h = call_clamp01(0.5f + 0.5f * (b - a) / k);
    return b + (a - b) * h - k * h * (1.0f - h);
}

/* Default caller photo: a soft studio bust, head and shoulders parted by a thin gap; u, v in -1..1 */
static uint32_t call_av_default(float u, float v, float px1) {
    float gl = sqrtf((u + 0.25f) * (u + 0.25f) + (v + 0.45f) * (v + 0.45f));
    uint32_t bg = lerp_col(0xFF8FA6C0, 0xFF34465E, call_clamp01(gl / 1.55f));
    float hd = (sqrtf((u / 0.34f) * (u / 0.34f) + ((v + 0.20f) / 0.40f) * ((v + 0.20f) / 0.40f)) - 1.0f) * 0.34f;
    float bd = (sqrtf((u / 0.82f) * (u / 0.82f) + ((v - 1.02f) / 0.66f) * ((v - 1.02f) / 0.66f)) - 1.0f) * 0.66f;
    float nk = fmaxf(fabsf(u) - 0.13f, fabsf(v - 0.30f) - 0.14f);
    float body = call_smin(bd, nk, 0.10f);
    body = fmaxf(body, -(hd - 0.045f));
    float sd = fminf(hd, body);
    float cov = call_clamp01(0.5f - sd / px1);
    uint32_t fig = lerp_col(0xFFF0F4F9, 0xFFB4C2D3, call_clamp01((v + 0.55f) / 1.5f + u * 0.18f));
    return mix_px(bg, fig, (uint32_t)(cov * 255.0f));
}

static uint32_t *call_av = NULL;
static int call_av_d = 0;

static void call_av_build(void) {
    int d = CALL_AV_R * 2 * SS;
    call_av = (uint32_t *)calloc((size_t)(d * d), sizeof(uint32_t));
    if (!call_av) return;
    call_av_d = d;
    int w = 0, h = 0, n = 0;
    const char *path = getenv("APACHEOS_CALLER");
    unsigned char *ph = stbi_load(path ? path : CALL_AV_PATH, &w, &h, &n, 3);
    int side = w < h ? w : h;
    int ox = (w - side) / 2, oy = h > w ? (h - side) / 5 : 0; /* portraits: keep the face, drop the chest */
    float step = ph ? (float)side / d : 0.0f;
    int k = (int)ceilf(step);
    if (k < 1) k = 1;
    if (k > 6) k = 6;
    float r = d * 0.5f;
    for (int y = 0; y < d; y++) {
        for (int x = 0; x < d; x++) {
            float px = (float)x + 0.5f - r, py = (float)y + 0.5f - r;
            float cov = call_clamp01(r - sqrtf(px * px + py * py) + 0.5f);
            if (cov <= 0.0f) continue;
            uint32_t c;
            if (ph) {
                uint32_t sr = 0, sg = 0, sb = 0;
                for (int sy = 0; sy < k; sy++) {
                    for (int sx = 0; sx < k; sx++) {
                        int ix = ox + (int)(((float)x + (sx + 0.5f) / k) * step);
                        int iy = oy + (int)(((float)y + (sy + 0.5f) / k) * step);
                        if (ix >= w) ix = w - 1;
                        if (iy >= h) iy = h - 1;
                        const unsigned char *q = &ph[(iy * w + ix) * 3];
                        sr += q[0]; sg += q[1]; sb += q[2];
                    }
                }
                uint32_t kk = (uint32_t)(k * k);
                c = ((sr / kk) << 16) | ((sg / kk) << 8) | (sb / kk);
            } else {
                c = call_av_default(px / r, py / r, 1.0f / r) & 0xFFFFFFu;
            }
            call_av[y * d + x] = ((uint32_t)(cov * 255.0f) << 24) | c;
        }
    }
    if (ph) stbi_image_free(ph);
}

static void call_draw_avatar(float cx, float cy, int ringing) {
    if (!call_av) call_av_build();
    float R = (float)CALL_AV_R;
    for (int i = 0; i < 3; i++) draw_circle_f(cx, cy + 6.0f, R + 10.0f - i * 4.0f, 0xFF000000, 26);
    if (ringing) {
        for (int i = 0; i < 2; i++) {
            float t = fmodf(anim_phase * 0.7f + i * 0.5f, 1.0f);
            draw_ring_arc(cx, cy, R + 8.0f + t * 46.0f, 1.6f, 0, 360, CALL_COL_SEAM, (uint8_t)((1.0f - t) * (1.0f - t) * 170.0f));
        }
    }
    draw_circle_f(cx, cy, R + CALL_AV_RING, COL_WHITE, 245);
    if (!call_av) return;
    int d = call_av_d;
    int x0 = (int)lroundf(cx * SS) - d / 2, y0 = (int)lroundf(cy * SS) - d / 2;
    for (int y = 0; y < d; y++) {
        for (int x = 0; x < d; x++) {
            uint32_t c = call_av[y * d + x];
            if (c >> 24) blend_px(x0 + x, y0 + y, c | 0xFF000000u, (uint8_t)(c >> 24));
        }
    }
}

/* Handset at any angle; rot 0 is the classic answer pose, 135 the horizontal hang-up pose */
static void ico_handset(float cx, float cy, float s, float rot, uint32_t col, uint8_t a) {
    float rr = rot * 0.01745329f, cr = cosf(rr), sr = sinf(rr);
    const float c = 0.7071f;
    float ux = c * cr - c * sr, uy = c * sr + c * cr;
    float nx = -c * cr - c * sr, ny = -c * sr + c * cr;
    float ex = cx - ux * 6.5f * s, ey = cy - uy * 6.5f * s;
    float mx = cx + ux * 6.5f * s, my = cy + uy * 6.5f * s;
    float bx = cx + nx * 3.2f * s, by = cy + ny * 3.2f * s;
    draw_line_f(ex + nx * 1.2f * s, ey + ny * 1.2f * s, bx, by, 3.4f * s, col, a);
    draw_line_f(bx, by, mx + nx * 1.2f * s, my + ny * 1.2f * s, 3.4f * s, col, a);
    draw_line_f(ex + nx * 1.5f * s, ey + ny * 1.5f * s, ex - nx * 2.8f * s, ey - ny * 2.8f * s, 4.6f * s, col, a);
    draw_line_f(mx + nx * 1.5f * s, my + ny * 1.5f * s, mx - nx * 2.8f * s, my - ny * 2.8f * s, 4.6f * s, col, a);
}

/* Hang-up handset: a shallow arch with the earpiece and mouthpiece pointing down */
static void ico_hangup(float cx, float cy, float s, uint32_t col, uint8_t a) {
    float r = 10.5f * s, oy = cy + 7.0f * s;
    draw_ring_arc(cx, oy, r, 3.6f * s, 208.0f, 124.0f, col, a);
    for (int i = -1; i <= 1; i += 2) {
        float ex = cx + i * r * 0.883f, ey = oy - r * 0.469f;
        draw_line_f(ex, ey, ex + i * 1.2f * s, ey + 4.2f * s, 5.0f * s, col, a);
    }
}

static void ico_bell_off(float cx, float cy, float s, uint32_t col, uint32_t cut, uint8_t a) {
    draw_ring_arc(cx, cy - 1.0f * s, 5.5f * s, 1.8f * s, 180.0f, 180.0f, col, a);
    draw_line_f(cx - 5.5f * s, cy - 1.0f * s, cx - 6.5f * s, cy + 4.0f * s, 1.8f * s, col, a);
    draw_line_f(cx + 5.5f * s, cy - 1.0f * s, cx + 6.5f * s, cy + 4.0f * s, 1.8f * s, col, a);
    draw_line_f(cx - 7.5f * s, cy + 4.5f * s, cx + 7.5f * s, cy + 4.5f * s, 1.8f * s, col, a);
    draw_circle_f(cx, cy + 7.0f * s, 1.6f * s, col, a);
    draw_line_f(cx - 8.0f * s, cy - 8.0f * s, cx + 8.0f * s, cy + 8.0f * s, 3.6f * s, cut, 255);
    draw_line_f(cx - 8.0f * s, cy - 8.0f * s, cx + 8.0f * s, cy + 8.0f * s, 1.8f * s, col, a);
}

static void ico_chevron_down(float cx, float cy, float s, uint32_t col, uint8_t a) {
    draw_line_f(cx - 8.0f * s, cy - 4.0f * s, cx, cy + 4.0f * s, 2.2f * s, col, a);
    draw_line_f(cx, cy + 4.0f * s, cx + 8.0f * s, cy - 4.0f * s, 2.2f * s, col, a);
}

/* Solid (fill != 0) or frosted-glass round button with its label underneath */
static void call_button(float cx, float cy, uint32_t fill, const char *label) {
    float R = CALL_KEY_R;
    if (fill) {
        draw_circle_f(cx, cy + 4.0f, R + 3.0f, 0xFF000000, 46);
        draw_circle_f(cx, cy, R, fill, 255);
        draw_ring_arc(cx, cy, R - 1.0f, 1.2f, 200.0f, 140.0f, COL_WHITE, 60);
    } else {
        draw_circle_f(cx, cy, R, COL_WHITE, 34);
        draw_ring_arc(cx, cy, R - 0.75f, 1.5f, 0, 360, COL_WHITE, 96);
    }
    text_center_c(FONT_CALL_BTN, (int)cx, text_top(FONT_CALL_BTN, (int)(cy + R + 22.0f)), label, CALL_COL_LABEL);
}

static void call_screen_hits(void) {
    int h = (int)CALL_KEY_R + 16, y = CALL_BTN_Y - h;
    if (link_shm->call_state == LINK_CALL_RINGING) {
        if (hit_box(CALL_RCX - CALL_BTN_DX - h, y, 2 * h, 2 * h)) link_cmd("hangup");
        else if (hit_box(CALL_RCX - h, y, 2 * h, 2 * h) && !call_silenced) { link_cmd("silence"); call_silenced = 1; }
        else if (hit_box(CALL_RCX + CALL_BTN_DX - h, y, 2 * h, 2 * h)) link_cmd("answer");
    } else {
        if (hit_box(CALL_RCX - CALL_BTN_DX2 - h, y, 2 * h, 2 * h)) call_hidden = 1;
        else if (hit_box(CALL_RCX + CALL_BTN_DX2 - h, y, 2 * h, 2 * h)) link_cmd("hangup");
    }
}

static void draw_call_screen(void) {
    char name[64], num[32], dev[48], hero[24];
    LINK_TEXT(link_shm->call_name, name);
    LINK_TEXT(link_shm->call_number, num);
    LINK_TEXT(link_shm->device, dev);
    int cs = link_shm->call_state, ringing = cs == LINK_CALL_RINGING;

    if (!call_bg) call_bg_build();
    if (call_bg) memcpy(backbuf, call_bg, sizeof(uint32_t) * PW * PH);
    else fill_rect(0, 0, W, H, CALL_COL_LEFT_B);

    /* Left: photo, name, number */
    call_draw_avatar((float)CALL_AV_X, (float)CALL_AV_Y, ringing);
    int lw = (CALL_SEAM_BOT - 40) - 24;
    text_clip_x0 = CALL_AV_X - lw / 2; text_clip_x1 = CALL_AV_X + lw / 2; text_fade_w = 24;
    const char *who = name[0] ? name : num[0] ? num : "Unknown caller";
    int ny = CALL_AV_Y + CALL_AV_R + 34;
    int nw = text_w(FONT_CALL_NAME, who);
    text_draw(FONT_CALL_NAME, nw > lw ? CALL_AV_X - lw / 2 : CALL_AV_X - nw / 2, text_top(FONT_CALL_NAME, ny), who);
    text_clip_x0 = -(1 << 30); text_clip_x1 = 1 << 30; text_fade_w = 0;
    if (name[0] && num[0] && strcmp(name, num))
        text_center_c(FONT_CALL_BTN, CALL_AV_X, text_top(FONT_CALL_BTN, ny + 26), num, COL_TXT_SECONDARY);

    /* Right: state in light caps, then the buttons */
    const char *cap = ringing ? (call_silenced ? "SILENCED" : "MOBILE") : cs == LINK_CALL_ACTIVE ? "ON CALL" : "OUTGOING";
    text_center_c(FONT_CALL_CAP, CALL_RCX, text_top(FONT_CALL_CAP, CALL_CAP_Y), cap, CALL_COL_CAP);
    if (cs == LINK_CALL_ACTIVE) {
        fmt_dur(frame_ms - call_t0, hero, sizeof(hero));
        text_center_c(FONT_CALL_TIMER, CALL_RCX, text_top(FONT_CALL_TIMER, CALL_HERO_Y), hero, CALL_COL_TEXT);
    } else {
        snprintf(hero, sizeof(hero), "%s", ringing ? "INCOMING CALL" : "CALLING");
        text_center_c(FONT_CALL_HERO, CALL_RCX, text_top(FONT_CALL_HERO, CALL_HERO_Y), hero, CALL_COL_TEXT);
    }
    if (dev[0]) {
        char via[64];
        snprintf(via, sizeof(via), "via %s", dev);
        text_center_c(FONT_CALL_BTN, CALL_RCX, text_top(FONT_CALL_BTN, CALL_SUB_Y), via, CALL_COL_LABEL);
    }

    float by = (float)CALL_BTN_Y;
    if (ringing) {
        float xd = (float)(CALL_RCX - CALL_BTN_DX), xs = (float)CALL_RCX, xa = (float)(CALL_RCX + CALL_BTN_DX);
        call_button(xd, by, CALL_COL_RED, "Decline");
        ico_hangup(xd, by, 1.3f, COL_WHITE, 255);
        if (call_silenced) {
            call_button(xs, by, COL_WHITE, "Silenced");
            ico_bell_off(xs, by - 1.0f, 1.35f, CALL_COL_INK, COL_WHITE, 255);
        } else {
            call_button(xs, by, 0, "Silence");
            ico_bell_off(xs, by - 1.0f, 1.35f, COL_WHITE, 0xFF2A5A96, 255);
        }
        call_button(xa, by, CALL_COL_GREEN, "Answer");
        float wob = sinf(anim_phase * 18.0f) * (fmodf(anim_phase, 1.4f) < 0.5f ? 9.0f : 0.0f);
        ico_handset(xa, by, 1.45f, wob, COL_WHITE, 255);
    } else {
        float xh = (float)(CALL_RCX - CALL_BTN_DX2), xe = (float)(CALL_RCX + CALL_BTN_DX2);
        call_button(xh, by, 0, "Minimise");
        ico_chevron_down(xh, by, 1.4f, COL_WHITE, 255);
        call_button(xe, by, CALL_COL_RED, "End call");
        ico_hangup(xe, by, 1.3f, COL_WHITE, 255);
    }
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
static uint64_t screen_off_ms = 0;

static void screen_sleep(void) {
    screen_off = 1;
    screen_off_ms = mono_ms();
    splash_active = 0;
    memset(backbuf, 0, sizeof(backbuf));
    present_fb();
#ifndef __APPLE__
    int fd = open("/sys/class/leds/lcd-backlight/brightness", O_WRONLY);
    if (fd >= 0) { if (write(fd, "0", 1) < 0) {} close(fd); }
    /* power the panel and display pipeline down, not just the backlight */
    ioctl(fb_fd, FBIOBLANK, FB_BLANK_POWERDOWN);
#endif
}

/* After SUSPEND_AFTER_MS with the screen off and no charger, suspend to RAM until the power key.
 * On a charger (or the dev USB cable) it stays awake so the serial shell and phone link keep running. */
#define SUSPEND_AFTER_MS 10000
static void screen_off_idle(void) {
#ifndef __APPLE__
    static uint64_t last_try = 0;
    uint64_t now = mono_ms();
    if (now - screen_off_ms < SUSPEND_AFTER_MS || (last_try && now - last_try < 30000)) return;
    if (read_sysfs_int("/sys/class/power_supply/usb/online", 0) || read_sysfs_int("/sys/class/power_supply/ac/online", 0)) return;
    last_try = now;
    int fd = open("/sys/power/state", O_WRONLY);
    if (fd < 0) return;
    if (write(fd, "mem", 3) < 0) {} /* blocks until resume; the power key event is then read by poll_inputs */
    close(fd);
#endif
}

static void screen_wake(void) {
    screen_off = 0;
#ifndef __APPLE__
    ioctl(fb_fd, FBIOBLANK, FB_BLANK_UNBLANK);
#endif
    memset(backbuf, 0, sizeof(backbuf));
    present_fb();
    write_brightness(brightness_level);
    splash_start();
}

/* =========================================================================
 * LOCK SCREEN (swipe up to unlock) and the long-press POWER MENU
 * Both run as exclusive modes in the main loop; snap_new holds the lock backdrop and snap_old the
 * menu's frosted backdrop (the view transitions that also use them never run at the same time).
 * ========================================================================= */
#define LOCK_UNLOCK_PX  110   /* swipe distance that unlocks on release */
#define LOCK_FADE_PX    220.0f
#define LOCK_IN_MS      320.0f
#define PMENU_IN_MS     220.0f
#define PMENU_BTN_R     50
#define PMENU_BTN_GAP   200
#define PMENU_BTN_Y     292
#define PMENU_COL_LOCK  0xFF8E95A0

static int locked = 0, lock_bg_ready = 0, lock_dragging = 0, lock_y0 = 0;
static float lock_drag = 0.0f;
static uint64_t lock_t0 = 0;
static int pmenu_on = 0;
static uint64_t pmenu_t0 = 0;

static void lock_enter(void) {
    locked = 1;
    lock_drag = 0.0f;
    lock_dragging = 0;
    lock_bg_ready = 0;
    lock_t0 = mono_ms();
}

static void lock_build_bg(void) {
    uint32_t *save = cv;
    memset(snap_new, 0, sizeof(snap_new));
    set_canvas(snap_new, PW, PH);
    splash_glow(W * 0.5f * SS, (H + 140) * SS, 520.0f * SS, 0.30f);
    splash_glow(W * 0.5f * SS, 250.0f * SS, 300.0f * SS, 0.07f);
    set_canvas(save, PW, PH);
    lock_bg_ready = 1;
}

static void lock_text_c(int st, float cx, float cy, const char *s, uint32_t col, int a) {
    splash_text(st, cx - text_wf(st, s) * 0.5f, cy, s, col, a, 0.0f, -1.0f);
}

static void lock_render(void) {
    static const char *wd[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *mon[12] = {"January", "February", "March", "April", "May", "June", "July", "August",
                                  "September", "October", "November", "December"};
    if (!lock_bg_ready) lock_build_bg();
    memcpy(backbuf, snap_new, sizeof(backbuf));

    float in = ease_out_quart((float)(frame_ms - lock_t0) / LOCK_IN_MS);
    float fade = 1.0f - lock_drag / LOCK_FADE_PX;
    if (fade < 0.0f) fade = 0.0f;
    int a = (int)(255.0f * in * fade);
    float dy = -lock_drag * 0.6f + 14.0f * (1.0f - in);

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char s[64];

    /* top row: lock glyph centred, battery on the right */
    draw_icon(ICON_LOCK_SMALL, W * 0.5f, 34.0f + dy, COL_TXT_PRIMARY, (uint8_t)(a * 0.85f));
    snprintf(s, sizeof(s), "%d%%", g_bat_pct < 0 ? 0 : (g_bat_pct > 100 ? 100 : g_bat_pct));
    float bx = (float)(W - STATUS_MARGIN) - 24.0f;
    ico_battery_h((int)bx, (int)(29.0f + dy), g_bat_pct, COL_WHITE, (uint8_t)(a * 0.85f));
    splash_text(FONT_STATUS, bx - 8.0f - text_wf(FONT_STATUS, s), 34.0f + dy, s, COL_TXT_PRIMARY, a, 0.0f, -1.0f);

    splash_logo(W * 0.5f * SS, (128.0f + dy) * SS, 0.72f, 0.0f, (int)(a * 0.9f));

    snprintf(s, sizeof(s), "%d:%02d", tm.tm_hour, tm.tm_min);
    lock_text_c(FONT_HERO, W * 0.5f, 252.0f + dy, s, COL_TXT_PRIMARY, a);
    snprintf(s, sizeof(s), "%s, %d %s", wd[tm.tm_wday], tm.tm_mday, mon[tm.tm_mon]);
    lock_text_c(FONT_HEADLINE, W * 0.5f, 352.0f + dy, s, COL_TXT_SECONDARY, a);
    if (g_charging) {
        snprintf(s, sizeof(s), "%s  \xE2\x80\xA2  %d%%", g_fast ? "Fast charging" : "Charging", g_bat_pct);
        lock_text_c(FONT_SECONDARY, W * 0.5f, 388.0f + dy, s, COL_GREEN, a);
    }

    /* unlock hint: the chevron bobs, and rises with the finger */
    float bob = lock_dragging ? 0.0f : 5.0f * (0.5f + 0.5f * sinf((float)(frame_ms % 1600u) / 1600.0f * 6.2832f));
    draw_icon(ICON_LOCK_CHEVRON, W * 0.5f, 528.0f - bob - lock_drag, COL_TXT_PRIMARY, (uint8_t)(a * 0.8f));
    lock_text_c(FONT_SECONDARY, W * 0.5f, 560.0f - lock_drag * 0.6f, "Swipe up to unlock", COL_TXT_SECONDARY, a);
}

/* One lock-screen frame; returns 1 when the swipe unlocked */
static int lock_frame(void) {
    if (touch_just_pressed) { lock_dragging = 1; lock_y0 = touch_y; }
    if (lock_dragging && touch_down) {
        float d = (float)(lock_y0 - touch_y);
        lock_drag = d < 0.0f ? 0.0f : d;
    } else if (lock_dragging) {
        lock_dragging = 0;
        if (lock_drag >= LOCK_UNLOCK_PX) {
            locked = 0;
            lock_drag = 0.0f;
            return 1;
        }
    }
    if (!lock_dragging && lock_drag > 0.0f) {
        lock_drag *= 0.72f;
        if (lock_drag < 0.5f) lock_drag = 0.0f;
    }
    lock_render();
    present_fb();
    return 0;
}

static void pmenu_open(void) {
    pmenu_on = 1;
    pmenu_t0 = mono_ms();
    memcpy(snap_old, backbuf, sizeof(snap_old));
    for (int k = 0; k < 2; k++) blur_pass_buf(snap_old, 0, 0, PW, PH, 10 * SS);
    for (int i = 0; i < PW * PH; i++) snap_old[i] = mix_px(snap_old[i], 0xFF05070C, 170);
}

static void pmenu_message(const char *msg) {
    memset(backbuf, 0, sizeof(backbuf));
    lock_text_c(FONT_HEADLINE, W * 0.5f, H * 0.5f, msg, COL_TXT_PRIMARY, 255);
    present_fb();
}

/* One power-menu frame: Power off, Restart, Lock; a tap anywhere else closes it */
static void pmenu_frame(void) {
    static const int icons[3] = {ICON_PWR_OFF, ICON_PWR_RESTART, ICON_PWR_LOCK};
    static const char *labels[3] = {"Power off", "Restart", "Lock"};
    static const uint32_t tint[3] = {COL_M_RED, COL_BMW_SKY, PMENU_COL_LOCK};
    memcpy(backbuf, snap_old, sizeof(backbuf));
    float p = ease_out_quart((float)(frame_ms - pmenu_t0) / PMENU_IN_MS);
    int a = (int)(255.0f * p);

    lock_text_c(FONT_HEADLINE, W * 0.5f, 176.0f - 10.0f * (1.0f - p), "Power options", COL_TXT_PRIMARY, a);
    int choice = -1;
    for (int i = 0; i < 3; i++) {
        float cx = W * 0.5f + (float)((i - 1) * PMENU_BTN_GAP), cy = PMENU_BTN_Y + 24.0f * (1.0f - p);
        int bx = (int)cx - PMENU_BTN_R, by = PMENU_BTN_Y - PMENU_BTN_R;
        int pressed = touch_down && press_x0 >= bx && press_x0 <= bx + 2 * PMENU_BTN_R &&
                      press_y0 >= by && press_y0 <= by + 2 * PMENU_BTN_R + 44;
        draw_circle_f(cx, cy, (float)PMENU_BTN_R, tint[i], (uint8_t)(a * (pressed ? 0.55f : 0.28f)));
        draw_ring_arc(cx, cy, (float)PMENU_BTN_R - 0.75f, 1.5f, 0.0f, 360.0f, tint[i], (uint8_t)(a * 0.9f));
        draw_icon(icons[i], cx, cy, COL_WHITE, (uint8_t)a);
        lock_text_c(FONT_TITLE_L, cx, cy + PMENU_BTN_R + 26.0f, labels[i], COL_TXT_PRIMARY, a);
        if (tap_box(bx, by, 2 * PMENU_BTN_R, 2 * PMENU_BTN_R + 44)) choice = i;
    }
    lock_text_c(FONT_SECONDARY, W * 0.5f, 528.0f, "Tap anywhere to cancel", COL_TXT_SECONDARY, (int)(a * 0.8f));
    present_fb();

    if (choice < 0 && !touch_released) return;
    pmenu_on = 0;
    force_full = 1;
    if (choice == 0) {
        pmenu_message("Powering off\xE2\x80\xA6");
#ifndef __APPLE__
        sync();
        reboot(RB_POWER_OFF);
#else
        running = 0;
#endif
    } else if (choice == 1) {
        pmenu_message("Restarting\xE2\x80\xA6");
#ifndef __APPLE__
        sync();
        reboot(RB_AUTOBOOT);
#else
        locked = 0;
        splash_start();
#endif
    } else if (choice == 2 && !locked) {
        lock_enter();
    }
}

/* Preview frame dumps of the lock screen / power menu (APACHEOS_POWER=lock|menu starts in one) */
static void preview_dump_modal(void) {
#ifdef __APPLE__
    static int n = 0;
    const char *dump = getenv("APACHEOS_DUMP");
    if (!dump || ++n != (getenv("APACHEOS_DUMP_FRAME") ? atoi(getenv("APACHEOS_DUMP_FRAME")) : 20)) return;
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
#endif
}

#include "voice_assist.h"

int main(void) {
#ifndef __APPLE__
    /* The rootfs ships no zoneinfo and the RTC runs on UTC: pin the clock to India Standard Time */
    if (!getenv("TZ")) setenv("TZ", "IST-5:30", 1);
    tzset();
#endif
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    if (init_fb() < 0) return 1;
    init_inputs();
    init_font();
    init_vignette();
    bake_world_map();
    init_link_ipc();
    init_mirror_ipc();
    write_brightness(225);
    splash_start();
#ifdef __APPLE__
    if (getenv("APACHEOS_DUMP") && !getenv("APACHEOS_SPLASH_T")) splash_active = 0; /* frame dumps skip the splash */
    if (getenv("APACHEOS_POWER") && !strcmp(getenv("APACHEOS_POWER"), "lock")) lock_enter();
#endif

#ifdef __APPLE__
    if (getenv("APACHEOS_CALL")) { /* "ringing|active|dialing[|name|number|silenced]" fakes a call for frame dumps */
        static link_shm_t fake;
        char tmp[200], *f[4] = {0};
        snprintf(tmp, sizeof(tmp), "%s", getenv("APACHEOS_CALL"));
        char *sp = tmp;
        for (int i = 0; i < 4 && sp; i++) { f[i] = strsep(&sp, "|"); }
        fake.magic = LINK_SHM_MAGIC;
        fake.connected = 1;
        fake.media_vol_pct = -1;
        fake.call_state = !strcmp(f[0], "active") ? LINK_CALL_ACTIVE : !strcmp(f[0], "dialing") ? LINK_CALL_DIALING : LINK_CALL_RINGING;
        snprintf(fake.call_name, sizeof(fake.call_name), "%s", f[1] ? f[1] : "");
        snprintf(fake.call_number, sizeof(fake.call_number), "%s", f[2] ? f[2] : "");
        snprintf(fake.device, sizeof(fake.device), "My Phone");
        link_shm = &fake;
        last_call_state = fake.call_state;
        call_t0 = mono_ms() - 125000;
        call_silenced = f[3] != NULL;
    }
#endif
    if (getenv("APACHEOS_VIEW")) current_view = atoi(getenv("APACHEOS_VIEW"));
#ifdef __APPLE__
    if (getenv("APACHEOS_VOICE")) { /* connecting|listening|thinking|responding|error opens the voice overlay for frame dumps */
        static const char *vs[5] = {"connecting", "listening", "thinking", "responding", "error"};
        for (int i = 0; i < 5; i++) if (!strcmp(getenv("APACHEOS_VOICE"), vs[i])) va_demo = i;
    }
#endif
    if (getenv("APACHEOS_SEARCH")) { /* "query|recent 1|recent 2..." opens map search without a phone */
        char tmp[256];
        snprintf(tmp, sizeof(tmp), "%s", getenv("APACHEOS_SEARCH"));
        ms_demo = 1;
        map_search_open_ui();
        char *rest = tmp, *tok = strsep(&rest, "|");
        snprintf(ms_query, sizeof(ms_query), "%s", tok);
        ms_len = (int)strlen(ms_query);
        while ((tok = strsep(&rest, "|")) && ms_recent_n < MS_RECENT) snprintf(ms_recent[ms_recent_n++], MS_MAX + 1, "%s", tok);
    }
#ifdef __APPLE__
    if (getenv("APACHEOS_CSEARCH")) { /* "query|name,number|..." opens contact search over fake contacts */
        static link_shm_t fake;
        static char tmp[1024];
        snprintf(tmp, sizeof(tmp), "%s", getenv("APACHEOS_CSEARCH"));
        fake.magic = LINK_SHM_MAGIC;
        fake.connected = 1;
        fake.media_vol_pct = -1;
        snprintf(fake.device, sizeof(fake.device), "My Phone");
        char *rest = tmp, *q = strsep(&rest, "|"), *tok;
        while ((tok = strsep(&rest, "|")) && fake.contact_count < LINK_MAX_CONTACTS) {
            char *num = strchr(tok, ',');
            if (num) *num++ = 0;
            link_contact_t *c = &fake.contacts[fake.contact_count++];
            snprintf(c->name, sizeof(c->name), "%s", tok);
            snprintf(c->number, sizeof(c->number), "%s", num ? num : "");
            c->fav = tok[0] == 'A';
        }
        link_shm = &fake;
        current_view = VIEW_PHONE;
        phone_tab = TAB_CONTACTS;
        contact_search_open();
        snprintf(ms_query, sizeof(ms_query), "%s", q);
        ms_len = (int)strlen(ms_query);
    }
    if (getenv("APACHEOS_WG_SCROLL")) wg_scroll = wg_target = (float)atof(getenv("APACHEOS_WG_SCROLL"));
#endif

    int ipc_poll_div = 0;
    while (running) {
        ++ipc_poll_div;
        if (!link_shm && (ipc_poll_div % 30) == 0) init_link_ipc();
        if (!mir_shm && (ipc_poll_div % 30) == 15) init_mirror_ipc();
        poll_inputs();
        update_gestures();
        frame_ms = mono_ms();
        if (power_held && !power_long_fired && !screen_off && !splash_active && frame_ms - power_down_ms >= POWER_LONG_MS) {
            power_long_fired = 1;
            if (!pmenu_on) pmenu_open();
        }
        if (power_pressed) {
            power_pressed = 0;
            if (screen_off) screen_wake();
            else {
                pmenu_on = 0;
                if (!locked) lock_enter();
                screen_sleep();
            }
        }
        if (screen_off) { screen_off_idle(); wait_input(1000); continue; }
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
            if (locked) lock_t0 = mono_ms();
            else { splash_reveal = 1; force_full = 1; }
            frame_ms = mono_ms();
        }
        if (va_on && locked) va_abort();
        if (pmenu_on) {
            pmenu_frame();
            if (pmenu_on) usleep(16000);
            preview_dump_modal();
            continue;
        }
        if (locked) {
            /* the lock screen only changes with a drag, its fade-in or the clock */
            static uint64_t lock_drawn_ms = 0;
            int lock_busy = touch_down || touch_just_pressed || touch_up_event || touch_released || lock_dragging ||
                            lock_drag > 0.0f || lock_drawn_ms < lock_t0 || frame_ms - lock_t0 < (uint64_t)LOCK_IN_MS + 50 ||
                            frame_ms - lock_drawn_ms >= 1000;
            if (!lock_busy) { wait_input(50); continue; }
            lock_drawn_ms = frame_ms;
            if (lock_frame()) { splash_reveal = 1; force_full = 1; }
            else usleep(lock_dragging || lock_drag > 0.0f ? 8000 : 33000);
            preview_dump_modal();
            continue;
        }
        if (va_on) {
            va_frame();
            if (va_on) usleep(16000);
            preview_dump_modal();
            continue;
        }
        anim_phase += 0.016f;

        /* Overlays take their taps first so nothing underneath reacts */
        link_frame();
        int ringing = call_screen_on();
        if (ringing) {
            call_screen_hits();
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
        int temp_d = 200;
        g_bat_pct = bat_pct; g_charging = 1; g_fast = 1;
        long uptime_s = (long)anim_phase;
#else
        /* The fuel gauge sits behind I2C: charge state once a second, the readings every 5 s */
        static int bat_pct = 0, volt_uv = 0, curr_ua = 0, temp_d = 300, charging = 0, full = 0;
        static uint64_t bat_ms = 0, chg_ms = 0;
        if (!bat_ms || frame_ms - bat_ms >= 5000) {
            bat_ms = frame_ms;
            bat_pct = read_sysfs_int("/sys/class/power_supply/battery/capacity", 0);
            volt_uv = read_sysfs_int("/sys/class/power_supply/battery/voltage_now", 0);
            curr_ua = read_sysfs_int("/sys/class/power_supply/battery/current_now", 0);
            temp_d = read_sysfs_int("/sys/class/power_supply/battery/temp", 300);
        }
        if (!chg_ms || frame_ms - chg_ms >= 1000) {
            chg_ms = frame_ms;
            char st[16] = "";
            FILE *sf = fopen("/sys/class/power_supply/battery/status", "r");
            if (sf) { if (!fgets(st, sizeof(st), sf)) st[0] = 0; fclose(sf); }
            full = !strncmp(st, "Full", 4);
            charging = full || !strncmp(st, "Charging", 8);
        }
        if (bat_pct < 0 || bat_pct > 100) bat_pct = batt_estimate(volt_uv, curr_ua, charging, full);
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
        long uptime_s = si.uptime;
#endif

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
        if (current_view == VIEW_CHARGING && drawn_view == VIEW_CHARGING && !ringing && !force_full &&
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

        va_button_tick(ringing || trans_active || current_view == VIEW_CHARGING || drawn_view != current_view);
#ifdef __APPLE__
        if (va_demo >= 0 && !va_on && drawn_view >= 0) { static int once; if (!once++) va_open(); }
#endif

        /* Widget swipe fast path: a press in the stack (or its snap animation) redraws only the column */
        {
            int in_col = press_x0 >= WG_X - 16 && press_x0 <= WG_X + WG_W + 8 && press_y0 >= 44 && press_y0 < 508;
            int col_active = (touch_down && in_col) || (!touch_down && wg_animating());
            if (wg_fast_ok && !force_full && col_active && !touch_released && current_view == VIEW_HOME && !map_full && !map_search_open &&
                !ringing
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
            int live = mirror_live() && !map_search_open;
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
            int on_car = current_view == VIEW_VEHICLE && !veh_flat_page() && car_gpu == 0 && car_bg_valid && !ringing && !toast_visible();
            int in_stage = touch_x >= CAR_SX && touch_x < CAR_SX + CAR_SW && touch_y >= CAR_SY && touch_y < CAR_SY + CAR_SH;
            int moving = car_dragging || car_vyaw != 0.0f || (touch_just_pressed && in_stage);
            int tap_elsewhere = (touch_just_pressed || touch_up_event) && !in_stage && !car_dragging;
            if (on_car && !splash_reveal && !tap_elsewhere && (moving || frame_ms - car_full_ms < 1000)) {
                car_fast_frame();
                usleep(moving ? 2000 : 33000); /* the idle turntable spin looks the same at 30 fps */
                continue;
            }
            car_full_ms = frame_ms;
            if (current_view != VIEW_VEHICLE) car_bg_valid = 0;
        }
        /* Static screens redraw only on input, new phone data or their clock tick; in between only
         * the overlays (ripple, toast) animate. */
        {
            static uint64_t last_full_ms = 0;
            static uint32_t last_lseq = 0, last_fseq = 0;
            static long last_min = -1;
            uint32_t lseq = link_shm ? link_shm->seq : 0;
            uint32_t fseq = link_shm ? link_shm->bike_seq + link_shm->nav_seq : 0; /* bike + nav feeds */
            long now_min = (long)(time(NULL) / 60);
            static uint64_t home_lq_ms = 0;
            int cv_ = current_view;
            int home_idle = cv_ == VIEW_HOME && !mirror_live() && !map_recentering && !wg_animating();
            int view_idle = cv_ == VIEW_MEDIA || cv_ == VIEW_PHONE || cv_ == VIEW_NOTIFS || cv_ == VIEW_SYSTEM ||
                            cv_ == VIEW_SPORT || home_idle ||
                            (cv_ == VIEW_APPS && !menu_dragging && menu_scroll == (float)menu_page) ||
                            (cv_ == VIEW_VEHICLE && (veh_flat_page() ? svc_vel == 0.0f : car_gpu != 0 && car_gpu != -2));
            int idle_view = map_search_open || (!map_full && view_idle);
            /* Each full frame costs tens of ms, so static screens refresh when the clock's minute
             * turns, at most once a second for phone data, and every 5 s for battery and temperature.
             * Media keeps its marquee/progress rate, a live call its seconds, Sport every bike packet. */
            int playing = link_shm && link_shm->media_playing;
            uint32_t period = cv_ == VIEW_MEDIA ? (media_anim ? 33u : 500u) : map_search_open ? 500u :
                              (cv_ == VIEW_PHONE || (cv_ == VIEW_HOME && playing)) ? 1000u : 5000u;
            int shows_phone = cv_ == VIEW_HOME || cv_ == VIEW_MEDIA || cv_ == VIEW_PHONE || cv_ == VIEW_NOTIFS || map_search_open;
            int data_due = (lseq != last_lseq || fseq != last_fseq) && frame_ms - last_full_ms >= (shows_phone ? 1000u : 5000u);
            int need = force_full || !idle_view || touch_down || touch_just_pressed || touch_up_event || ringing ||
                       data_due || (cv_ == VIEW_SPORT && fseq != last_fseq) || now_min != last_min ||
                       frame_ms - last_full_ms >= period || cv_ != drawn_view || dock_indicator_moving();
            if (!need) {
                /* Home's cards keep their liquid flowing by redrawing only the card column */
                int home_lq = home_idle && !map_search_open && card_liquid_on && wg_fast_ok;
                if (home_lq && frame_ms - home_lq_ms >= HOME_LIQUID_MS) {
                    home_lq_ms = frame_ms;
                    wg_fast_frame();
                    continue;
                }
                if (ov_animating()) { ov_present(0, 0, 0, 0); continue; }
                int w = 50, left = (int)(period - (frame_ms - last_full_ms));
                if (left < w) w = left;
                if (home_lq && (int)(HOME_LIQUID_MS - (frame_ms - home_lq_ms)) < w) w = (int)(HOME_LIQUID_MS - (frame_ms - home_lq_ms));
                wait_input(w < 1 ? 1 : w);
                continue;
            }
            last_full_ms = frame_ms;
            last_lseq = lseq;
            last_fseq = fseq;
            last_min = now_min;
            force_full = 0;
        }
        int render_view = current_view, render_full = map_full;
        va_btn_valid = 0; /* this frame repaints the button if it shows it */
        int view_change = drawn_view >= 0 && (render_view != drawn_view || render_full != drawn_full) && !ringing;
        if (splash_reveal) view_change = !ringing; /* backbuf still holds the splash's last (black) frame */
        if (view_change) {
            memcpy(snap_old, backbuf, sizeof(backbuf));
            ov[0].on = ov[0].dirty = 0;
        }
        wg_fast_ok = 0; /* set again below if this full frame is Home */
        int app_bg = !map_full && (current_view == VIEW_MEDIA || current_view == VIEW_PHONE || current_view == VIEW_APPS || current_view == VIEW_VEHICLE || current_view == VIEW_SYSTEM);
        int chg_view = current_view == VIEW_CHARGING;
        if (chg_view) {
            render_charging();
        } else if (app_bg) {
            build_view_bg(current_view == VIEW_PHONE || current_view == VIEW_VEHICLE || current_view == VIEW_SYSTEM ? 3 : current_view == VIEW_APPS ? 2 : current_view == VIEW_MEDIA);
            memcpy(backbuf, view_bg, sizeof(backbuf));
            if (current_view == VIEW_VEHICLE && !veh_flat_page()) veh_black_stage();
            else if (current_view != VIEW_PHONE && current_view != VIEW_APPS) apply_edge_vignette_px(0, PW, 0, PH);
        } else {
            render_map();
        }

        if (chg_view) {
            /* drawn above */
        } else if (map_search_open) {
            int ms_view = current_view, ms_full = map_full, ms_dock = 0;
            if (!map_full) apply_vignette();
            render_map_search();
            for (int i = 0; i < DOCK_COUNT; i++)
                if (hit_box(DOCK_ICON_X(i) - DOCK_HIT_W / 2, BAR_HIT_Y, DOCK_HIT_W, BAR_HIT_H)) ms_dock = 1;
            draw_status_bar(bat_pct, temp_d / 10.0f);
            draw_link_status();
            draw_dock();
            if (ms_dock || current_view != ms_view || map_full != ms_full) { map_search_open = 0; force_full = 1; }
        } else if (map_full) {
            render_map_full(mirror_live());
        } else {
            if (!app_bg) apply_vignette();
            draw_status_bar(bat_pct, temp_d / 10.0f);
            draw_link_status();

            if (current_view == VIEW_HOME) { render_home(); wg_fast_ok = !map_full; }
            else if (current_view == VIEW_SPORT) render_sport(temp_d / 10.0f);
            else if (current_view == VIEW_MEDIA) render_media();
            else if (current_view == VIEW_APPS) render_apps();
            else if (current_view == VIEW_VEHICLE) render_vehicle(uptime_s);
            else if (current_view == VIEW_PHONE) render_phone();
            else if (current_view == VIEW_NOTIFS) render_notifs();
            else render_system();

            draw_dock();
        }
        if (ringing) {
            draw_call_screen();
            present_fb();
        } else if (view_change) {
            memcpy(snap_new, backbuf, sizeof(backbuf));
            trans_dir = (render_view == VIEW_HOME && !render_full) ? -1 : 1;
            trans_fade_only = render_full != drawn_full;
            trans_dock_live = !render_full && !drawn_full && render_view != VIEW_CHARGING && drawn_view != VIEW_CHARGING;
            /* iDrive's warp for opening any screen; leaving the full map warps back */
            trans_kind = 1;
            trans_ms = WARP_MS;
            trans_dir = 1;
            if (drawn_full && !render_full) { trans_ms = 600; trans_dir = -1; }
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
        if (getenv("APACHEOS_POWER") && !strcmp(getenv("APACHEOS_POWER"), "menu") && !pmenu_on) { static int once; if (!once++) pmenu_open(); }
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
    return 0;
}

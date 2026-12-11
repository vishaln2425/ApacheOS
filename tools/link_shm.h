#ifndef LINK_SHM_H
#define LINK_SHM_H

#include <stdint.h>

#define LINK_SHM_PATH   "/tmp/link_state"
#define LINK_CTRL_SOCK  "/tmp/link_ctrl.sock"
#define LINK_SHM_MAGIC  0x4C4E4B35u /* "LNK5": adds the phone voice assistant */
#define LINK_PORT       5300
#define LINK_NAV_PORT   5302 /* UDP: {"t":"nav",...} turn-by-turn and {"t":"bike",...} from RTR Dash */

#define LINK_MAX_NOTIFS   16
#define LINK_MAX_CONTACTS 1000
#define LINK_MAX_CALLS    40
#define LINK_ART_DIM      400 /* the phone sends a 400 px square */
#define LINK_ART_BYTES    (LINK_ART_DIM * LINK_ART_DIM * 3) /* room for raw RGB at full size */

enum { LINK_ART_NONE = 0, LINK_ART_RGB = 1, LINK_ART_JPEG = 2 };

/* Same order as RTR Dash's Maneuver enum. */
enum {
    NAV_STRAIGHT = 0, NAV_SLIGHT_LEFT, NAV_SLIGHT_RIGHT, NAV_LEFT, NAV_RIGHT, NAV_SHARP_LEFT, NAV_SHARP_RIGHT,
    NAV_UTURN_LEFT, NAV_UTURN_RIGHT, NAV_ROUNDABOUT, NAV_ARRIVED, NAV_UNKNOWN
};
#define NAV_FLAG_REROUTING 1u
#define NAV_FLAG_GPS_LOST  2u

enum { LINK_CALL_IDLE = 0, LINK_CALL_RINGING = 1, LINK_CALL_ACTIVE = 2, LINK_CALL_DIALING = 3 };

/* Phone voice assistant (Siri / Google Assistant) as the phone reports it */
enum { LINK_ASSIST_IDLE = 0, LINK_ASSIST_LISTENING = 1, LINK_ASSIST_THINKING = 2, LINK_ASSIST_RESPONDING = 3, LINK_ASSIST_ERROR = 4 };

typedef struct {
    char key[96];
    char app[40];
    char title[96];
    char text[256];
    uint64_t time_ms;
    uint8_t active;
    uint8_t pad[7];
} link_notif_t;

typedef struct {
    char name[48];
    char number[24];
    uint8_t fav; /* starred on the phone */
    uint8_t pad[3];
} link_contact_t;

enum { LINK_CALL_IN = 0, LINK_CALL_OUT = 1, LINK_CALL_MISSED = 2 };

typedef struct {
    char name[48];   /* empty for unknown numbers */
    char number[24];
    char kind_label[24]; /* number type from the phone, e.g. "Mobile", or "Private" */
    char when[24];       /* formatted on the phone, e.g. "Today, 8:54" */
    uint8_t kind;
    uint8_t pad[3];
} link_calllog_t;

typedef struct {
    uint32_t magic;
    volatile uint32_t seq;
    uint8_t connected;
    uint8_t call_state;
    uint8_t media_playing;
    uint8_t pad0;
    char device[48];
    int32_t battery_pct;

    char call_number[32];
    char call_name[64];

    char media_title[96];
    char media_artist[96];
    char media_album[96];
    char media_app[40];
    uint32_t media_pos_ms;
    uint32_t media_dur_ms;

    uint32_t notif_count;
    link_notif_t notifs[LINK_MAX_NOTIFS];

    uint32_t contact_count;
    link_contact_t contacts[LINK_MAX_CONTACTS];

    /* Turn-by-turn, refreshed about once a second while guidance runs. nav_seq bumps on every
     * update so a reader can tell a live feed from a stale one. */
    volatile uint32_t nav_seq;
    uint8_t nav_active;
    uint8_t nav_maneuver;
    uint8_t nav_exit;
    uint8_t nav_flags;
    int32_t nav_dist_m;   /* to the next manoeuvre, -1 unknown */
    int32_t nav_rem_m;    /* to the destination, -1 unknown */
    int32_t nav_rem_s;    /* -1 unknown */
    char nav_road[96];
    char nav_instr[64];

    int32_t signal_level; /* 0-4, -1 unknown */
    int32_t media_speed_x100; /* playback speed x100, e.g. 150 */
    char media_album_name[96];
    uint32_t call_count;
    link_calllog_t calls[LINK_MAX_CALLS];

    /* Live bike readings relayed by RTR Dash, about five a second while it is linked to the bike.
     * bike_seq bumps on every packet so a reader can tell a live feed from a stale one; power and
     * torque are RTR Dash's estimate at the crank. */
    volatile uint32_t bike_seq;
    uint8_t bike_on;      /* RTR Dash has a live link to the bike */
    int8_t bike_gear;     /* the cluster's gear, 0 neutral, -1 not reported yet */
    int8_t bike_mode;     /* RTR Dash ride mode raw value, -1 unknown */
    int8_t bike_drive_gear; /* gear driving the wheel, 0 when neutral or the clutch is in */
    int32_t bike_speed_kmh, bike_rpm, bike_temp_c, bike_fuel_bars, bike_avg_kmpl, bike_trip_min;
    int32_t bike_range_km, bike_top_kmh;
    float bike_odo_km, bike_batt_v, bike_trip_km;
    float bike_kw, bike_nm, bike_peak_kw, bike_peak_nm;

    int32_t media_vol_pct; /* the phone's media stream volume 0-100, -1 unknown */

    /* Album art as the phone sent it: a JPEG (art_len bytes) or raw RGB888 (art_w x art_h). art_fmt is
     * LINK_ART_NONE when there is none; art_seq bumps after every change, once the bytes are in place. */
    volatile uint32_t art_seq;
    uint32_t art_fmt;
    uint32_t art_w, art_h;
    uint32_t art_len;
    uint8_t art_data[LINK_ART_BYTES];

    /* Voice assistant started from the UI's mic button. assist_seq bumps on every report; level is the
     * mic (listening) or reply (responding) loudness, -1 when the phone can't measure it. */
    volatile uint32_t assist_seq;
    uint8_t assist_state;
    int8_t assist_level;
    uint8_t assist_pad[2];
    char assist_text[160]; /* live transcript, empty when the phone has none */
} link_shm_t;

#endif

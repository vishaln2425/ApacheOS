#ifndef LINK_SHM_H
#define LINK_SHM_H

#include <stdint.h>

#define LINK_SHM_PATH   "/tmp/link_state"
#define LINK_CTRL_SOCK  "/tmp/link_ctrl.sock"
#define LINK_SHM_MAGIC  0x4C4E4B31u /* "LNK1" */
#define LINK_PORT       5300
#define LINK_NAV_PORT   5302 /* UDP: {"t":"nav",...} turn-by-turn from the phone */

#define LINK_MAX_NOTIFS   16
#define LINK_MAX_CONTACTS 1000

/* Same order as RTR Dash's Maneuver enum. */
enum {
    NAV_STRAIGHT = 0, NAV_SLIGHT_LEFT, NAV_SLIGHT_RIGHT, NAV_LEFT, NAV_RIGHT, NAV_SHARP_LEFT, NAV_SHARP_RIGHT,
    NAV_UTURN_LEFT, NAV_UTURN_RIGHT, NAV_ROUNDABOUT, NAV_ARRIVED, NAV_UNKNOWN
};
#define NAV_FLAG_REROUTING 1u
#define NAV_FLAG_GPS_LOST  2u

enum { LINK_CALL_IDLE = 0, LINK_CALL_RINGING = 1, LINK_CALL_ACTIVE = 2, LINK_CALL_DIALING = 3 };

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
} link_contact_t;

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
} link_shm_t;

#endif

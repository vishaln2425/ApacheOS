/*
 * apacheos-link: bridge between the ApacheOS Link phone app and the tablet UI.
 *   apacheos-link                 daemon: TCP :5300 (phone), shm /tmp/link_state, ctrl /tmp/link_ctrl.sock
 *   apacheos-link status          dump current state
 *   apacheos-link send <command>  dial <num> | answer | hangup | media play|pause|toggle|next|prev | assist start|stop
 *                                 | dismiss <key> | sync
 * Wire format: one JSON object per line, field "t" names the message type.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "link_shm.h"

#define RX_MAX (1024 * 1024) /* album art arrives as one base64 line: ~60 KB as JPEG, 640 KB as raw RGB */

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 /* macOS test builds; SIGPIPE is ignored anyway */
#endif

static link_shm_t *g = NULL;
static int g_client = -1;
static volatile sig_atomic_t g_run = 1;

static void on_sig(int s) { (void)s; g_run = 0; }

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static void bump(void) { __sync_fetch_and_add(&g->seq, 1); }

static void put_utf8(char **o, char *end, unsigned cp) {
    char tmp[4];
    int n;
    if (cp < 0x80) { tmp[0] = (char)cp; n = 1; }
    else if (cp < 0x800) { tmp[0] = (char)(0xC0 | (cp >> 6)); tmp[1] = (char)(0x80 | (cp & 0x3F)); n = 2; }
    else if (cp < 0x10000) {
        tmp[0] = (char)(0xE0 | (cp >> 12)); tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        tmp[2] = (char)(0x80 | (cp & 0x3F)); n = 3;
    } else {
        tmp[0] = (char)(0xF0 | (cp >> 18)); tmp[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        tmp[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); tmp[3] = (char)(0x80 | (cp & 0x3F)); n = 4;
    }
    if (*o + n >= end) return;
    memcpy(*o, tmp, (size_t)n);
    *o += n;
}

static const char *find_key(const char *js, const char *key) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = js;
    while ((p = strstr(p, pat)) != NULL) {
        const char *q = p + strlen(pat);
        while (*q == ' ') q++;
        if (*q == ':') {
            q++;
            while (*q == ' ') q++;
            return q;
        }
        p++;
    }
    return NULL;
}

static int json_str(const char *js, const char *key, char *out, size_t outsz) {
    if (outsz == 0) return 0;
    out[0] = 0;
    const char *p = find_key(js, key);
    if (!p || *p != '"') return 0;
    p++;
    char *o = out, *end = out + outsz - 1;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            switch (*p) {
            case 'n': if (o < end) *o++ = ' '; break;
            case 't': if (o < end) *o++ = ' '; break;
            case 'r': break;
            case 'u': {
                unsigned cp = 0;
                if (sscanf(p + 1, "%4x", &cp) == 1) {
                    p += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF && p[1] == '\\' && p[2] == 'u') {
                        unsigned lo = 0;
                        if (sscanf(p + 3, "%4x", &lo) == 1 && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        }
                    }
                    put_utf8(&o, end, cp);
                }
                break;
            }
            default: if (o < end) *o++ = *p; break;
            }
            p++;
        } else {
            if (o < end) *o++ = *p;
            p++;
        }
    }
    *o = 0;
    return 1;
}

static long long json_num(const char *js, const char *key, long long def) {
    const char *p = find_key(js, key);
    if (!p) return def;
    if (!strncmp(p, "true", 4)) return 1;
    if (!strncmp(p, "false", 5)) return 0;
    char *e = NULL;
    long long v = strtoll(p, &e, 10);
    return (e == p) ? def : v;
}

static double json_dbl(const char *js, const char *key, double def) {
    const char *p = find_key(js, key);
    if (!p) return def;
    char *end;
    double v = strtod(p, &end);
    return end == p ? def : v;
}

static void json_escape(const char *in, char *out, size_t outsz) {
    size_t o = 0;
    for (; *in && o + 7 < outsz; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c < 0x20) o += (size_t)snprintf(out + o, outsz - o, "\\u%04x", c);
        else out[o++] = (char)c;
    }
    out[o] = 0;
}

static void send_line(const char *line) {
    if (g_client < 0) return;
    size_t len = strlen(line), off = 0;
    while (off < len) {
        ssize_t w = send(g_client, line + off, len - off, MSG_NOSIGNAL);
        if (w <= 0) { if (errno == EINTR) continue; return; }
        off += (size_t)w;
    }
    send(g_client, "\n", 1, MSG_NOSIGNAL);
}

static link_notif_t *notif_slot(const char *key) {
    link_notif_t *free_slot = NULL, *oldest = &g->notifs[0];
    for (int i = 0; i < LINK_MAX_NOTIFS; i++) {
        link_notif_t *n = &g->notifs[i];
        if (n->active && !strcmp(n->key, key)) return n;
        if (!n->active && !free_slot) free_slot = n;
        if (n->time_ms < oldest->time_ms) oldest = n;
    }
    return free_slot ? free_slot : oldest;
}

static void recount_notifs(void) {
    uint32_t c = 0;
    for (int i = 0; i < LINK_MAX_NOTIFS; i++) c += g->notifs[i].active;
    g->notif_count = c;
}

static size_t b64_decode(const char *p, uint8_t *out, size_t cap) {
    static const signed char dec[256] = {
        ['A'] = 0, ['B'] = 1, ['C'] = 2, ['D'] = 3, ['E'] = 4, ['F'] = 5, ['G'] = 6, ['H'] = 7, ['I'] = 8, ['J'] = 9,
        ['K'] = 10, ['L'] = 11, ['M'] = 12, ['N'] = 13, ['O'] = 14, ['P'] = 15, ['Q'] = 16, ['R'] = 17, ['S'] = 18,
        ['T'] = 19, ['U'] = 20, ['V'] = 21, ['W'] = 22, ['X'] = 23, ['Y'] = 24, ['Z'] = 25, ['a'] = 26, ['b'] = 27,
        ['c'] = 28, ['d'] = 29, ['e'] = 30, ['f'] = 31, ['g'] = 32, ['h'] = 33, ['i'] = 34, ['j'] = 35, ['k'] = 36,
        ['l'] = 37, ['m'] = 38, ['n'] = 39, ['o'] = 40, ['p'] = 41, ['q'] = 42, ['r'] = 43, ['s'] = 44, ['t'] = 45,
        ['u'] = 46, ['v'] = 47, ['w'] = 48, ['x'] = 49, ['y'] = 50, ['z'] = 51, ['0'] = 52, ['1'] = 53, ['2'] = 54,
        ['3'] = 55, ['4'] = 56, ['5'] = 57, ['6'] = 58, ['7'] = 59, ['8'] = 60, ['9'] = 61, ['+'] = 62, ['/'] = 63,
    };
    size_t n = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (; *p && *p != '"' && n < cap; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch == '=' || ch == '\\') continue;
        if (ch != 'A' && dec[ch] == 0) continue;
        acc = (acc << 6) | (uint32_t)dec[ch];
        bits += 6;
        if (bits >= 8) { bits -= 8; out[n++] = (uint8_t)(acc >> bits); }
    }
    return n;
}

static void clear_art(void) {
    g->art_fmt = LINK_ART_NONE;
    g->art_w = g->art_h = g->art_len = 0;
    __sync_fetch_and_add(&g->art_seq, 1);
}

/* {"t":"art","fmt":"jpeg","w":400,"h":400,"len":N,"data":"<base64 JPEG>"}, or the older
 * {"t":"art","w":192,"h":192,"rgb":"<base64 RGB888>"}; w 0 clears the art. The UI decodes. */
static void handle_art(const char *js) {
    int w = (int)json_num(js, "w", 0), h = (int)json_num(js, "h", 0);
    char fmt[8] = "";
    json_str(js, "fmt", fmt, sizeof(fmt));
    int jpeg = !strcmp(fmt, "jpeg");
    const char *p = find_key(js, jpeg ? "data" : "rgb");
    if (w <= 0 || h <= 0 || !p || *p != '"' || (!jpeg && (size_t)w * (size_t)h * 3 > LINK_ART_BYTES)) {
        clear_art();
        return;
    }
    static uint8_t buf[LINK_ART_BYTES];
    size_t need = jpeg ? (size_t)json_num(js, "len", 0) : (size_t)w * (size_t)h * 3;
    if (need == 0 || need > LINK_ART_BYTES) { clear_art(); return; }
    if (b64_decode(p + 1, buf, need) < need) return;
    memcpy(g->art_data, buf, need);
    g->art_fmt = jpeg ? LINK_ART_JPEG : LINK_ART_RGB;
    g->art_w = (uint32_t)w;
    g->art_h = (uint32_t)h;
    g->art_len = (uint32_t)need;
    __sync_fetch_and_add(&g->art_seq, 1);
    printf("link: album art %dx%d %s, %zu bytes\n", w, h, jpeg ? "jpeg" : "rgb", need);
}

static void handle_msg(const char *js) {
    char t[24];
    if (!json_str(js, "t", t, sizeof(t))) return;

    if (!strcmp(t, "hello")) {
        json_str(js, "device", g->device, sizeof(g->device));
        g->battery_pct = (int32_t)json_num(js, "battery", -1);
        g->signal_level = (int32_t)json_num(js, "signal", -1);
        printf("link: hello from %s\n", g->device);
    } else if (!strcmp(t, "batt")) {
        g->battery_pct = (int32_t)json_num(js, "pct", -1);
        g->signal_level = (int32_t)json_num(js, "signal", g->signal_level);
    } else if (!strcmp(t, "notif")) {
        char key[96];
        json_str(js, "key", key, sizeof(key));
        link_notif_t *n = notif_slot(key);
        memset(n, 0, sizeof(*n));
        snprintf(n->key, sizeof(n->key), "%s", key);
        json_str(js, "app", n->app, sizeof(n->app));
        json_str(js, "title", n->title, sizeof(n->title));
        json_str(js, "text", n->text, sizeof(n->text));
        n->time_ms = (uint64_t)json_num(js, "time", 0);
        n->active = 1;
        recount_notifs();
        printf("link: notif [%s] %s: %s\n", n->app, n->title, n->text);
    } else if (!strcmp(t, "notif_rm")) {
        char key[96];
        json_str(js, "key", key, sizeof(key));
        for (int i = 0; i < LINK_MAX_NOTIFS; i++)
            if (g->notifs[i].active && !strcmp(g->notifs[i].key, key)) g->notifs[i].active = 0;
        recount_notifs();
    } else if (!strcmp(t, "call")) {
        char st[16];
        json_str(js, "state", st, sizeof(st));
        g->call_state = !strcmp(st, "ringing") ? LINK_CALL_RINGING
                      : !strcmp(st, "active") ? LINK_CALL_ACTIVE
                      : !strcmp(st, "dialing") ? LINK_CALL_DIALING : LINK_CALL_IDLE;
        json_str(js, "number", g->call_number, sizeof(g->call_number));
        json_str(js, "name", g->call_name, sizeof(g->call_name));
        printf("link: call %s %s %s\n", st, g->call_name, g->call_number);
    } else if (!strcmp(t, "media")) {
        json_str(js, "title", g->media_title, sizeof(g->media_title));
        json_str(js, "artist", g->media_artist, sizeof(g->media_artist));
        json_str(js, "album", g->media_album, sizeof(g->media_album));
        snprintf(g->media_album_name, sizeof(g->media_album_name), "%s", g->media_album);
        json_str(js, "app", g->media_app, sizeof(g->media_app));
        g->media_playing = (uint8_t)json_num(js, "playing", 0);
        g->media_pos_ms = (uint32_t)json_num(js, "pos", 0);
        g->media_dur_ms = (uint32_t)json_num(js, "dur", 0);
        g->media_speed_x100 = (int32_t)(json_dbl(js, "speed", 1.0) * 100.0 + 0.5);
        printf("link: media %s - %s (%s)\n", g->media_artist, g->media_title, g->media_playing ? "playing" : "paused");
    } else if (!strcmp(t, "contacts_begin")) {
        g->contact_count = 0;
    } else if (!strcmp(t, "contact")) {
        if (g->contact_count < LINK_MAX_CONTACTS) {
            link_contact_t *c = &g->contacts[g->contact_count];
            json_str(js, "name", c->name, sizeof(c->name));
            json_str(js, "number", c->number, sizeof(c->number));
            c->fav = (uint8_t)json_num(js, "fav", 0);
            g->contact_count++;
        }
    } else if (!strcmp(t, "contacts_end")) {
        printf("link: %u contacts synced\n", g->contact_count);
    } else if (!strcmp(t, "bike")) {
        g->bike_on = (uint8_t)json_num(js, "on", 0);
        if (g->bike_on) {
            g->bike_speed_kmh = (int32_t)json_num(js, "spd", 0);
            g->bike_rpm = (int32_t)json_num(js, "rpm", 0);
            g->bike_gear = (int8_t)json_num(js, "gear", -1);
            g->bike_mode = (int8_t)json_num(js, "mode", -1);
            g->bike_drive_gear = (int8_t)json_num(js, "dg", 0);
            g->bike_temp_c = (int32_t)json_num(js, "temp", 0);
            g->bike_fuel_bars = (int32_t)json_num(js, "fuel", -1);
            g->bike_avg_kmpl = (int32_t)json_num(js, "avg", 0);
            g->bike_trip_min = (int32_t)json_num(js, "tmin", -1);
            g->bike_range_km = (int32_t)json_num(js, "range", -1);
            g->bike_top_kmh = (int32_t)json_num(js, "top", 0);
            g->bike_odo_km = (float)json_dbl(js, "odo", -1);
            g->bike_batt_v = (float)json_dbl(js, "batt", 0);
            g->bike_trip_km = (float)json_dbl(js, "trip", -1);
            g->bike_kw = (float)json_dbl(js, "kw", 0);
            g->bike_nm = (float)json_dbl(js, "nm", 0);
            g->bike_peak_kw = (float)json_dbl(js, "pkw", 0);
            g->bike_peak_nm = (float)json_dbl(js, "pnm", 0);
        }
        __sync_fetch_and_add(&g->bike_seq, 1);
    } else if (!strcmp(t, "nav")) {
        g->nav_active = (uint8_t)json_num(js, "active", 0);
        g->nav_maneuver = (uint8_t)json_num(js, "m", NAV_UNKNOWN);
        g->nav_exit = (uint8_t)json_num(js, "exit", 0);
        g->nav_flags = (uint8_t)json_num(js, "flags", 0);
        g->nav_dist_m = (int32_t)json_num(js, "dist", -1);
        g->nav_rem_m = (int32_t)json_num(js, "rem", -1);
        g->nav_rem_s = (int32_t)json_num(js, "secs", -1);
        if (!json_str(js, "road", g->nav_road, sizeof(g->nav_road))) g->nav_road[0] = 0;
        if (!json_str(js, "instr", g->nav_instr, sizeof(g->nav_instr))) g->nav_instr[0] = 0;
        __sync_fetch_and_add(&g->nav_seq, 1);
    } else if (!strcmp(t, "calls_begin")) {
        g->call_count = 0;
    } else if (!strcmp(t, "call_log")) {
        if (g->call_count < LINK_MAX_CALLS) {
            link_calllog_t *c = &g->calls[g->call_count];
            memset(c, 0, sizeof(*c));
            json_str(js, "name", c->name, sizeof(c->name));
            json_str(js, "number", c->number, sizeof(c->number));
            json_str(js, "label", c->kind_label, sizeof(c->kind_label));
            json_str(js, "when", c->when, sizeof(c->when));
            char k[12];
            json_str(js, "kind", k, sizeof(k));
            c->kind = !strcmp(k, "out") ? LINK_CALL_OUT : !strcmp(k, "missed") ? LINK_CALL_MISSED : LINK_CALL_IN;
            g->call_count++;
        }
    } else if (!strcmp(t, "vol")) {
        g->media_vol_pct = (int32_t)json_num(js, "pct", -1);
    } else if (!strcmp(t, "assist")) {
        char st[16] = "";
        json_str(js, "state", st, sizeof(st));
        g->assist_state = !strcmp(st, "listening") ? LINK_ASSIST_LISTENING : !strcmp(st, "thinking") ? LINK_ASSIST_THINKING :
                          !strcmp(st, "responding") ? LINK_ASSIST_RESPONDING : !strcmp(st, "error") ? LINK_ASSIST_ERROR : LINK_ASSIST_IDLE;
        long long lv = json_num(js, "level", -1);
        g->assist_level = (int8_t)(lv < 0 ? -1 : lv > 100 ? 100 : lv);
        if (!json_str(js, "text", g->assist_text, sizeof(g->assist_text))) g->assist_text[0] = 0;
        g->assist_seq++;
    } else if (!strcmp(t, "art")) {
        handle_art(js);
    } else if (!strcmp(t, "ping")) {
        send_line("{\"t\":\"pong\"}");
    }
    bump();
}

static void handle_ctrl(char *cmd) {
    char line[1024], esc[700];
    size_t l = strlen(cmd);
    while (l && (cmd[l - 1] == '\n' || cmd[l - 1] == '\r')) cmd[--l] = 0;
    printf("link: ctrl '%s'\n", cmd);

    if (!strncmp(cmd, "dial ", 5)) {
        json_escape(cmd + 5, esc, sizeof(esc));
        snprintf(line, sizeof(line), "{\"t\":\"dial\",\"number\":\"%s\"}", esc);
    } else if (!strcmp(cmd, "answer") || !strcmp(cmd, "hangup") || !strcmp(cmd, "silence") || !strcmp(cmd, "sync")) {
        snprintf(line, sizeof(line), "{\"t\":\"%s\"}", cmd);
    } else if (!strncmp(cmd, "media ", 6)) {
        json_escape(cmd + 6, esc, sizeof(esc));
        snprintf(line, sizeof(line), "{\"t\":\"media_cmd\",\"cmd\":\"%s\"}", esc);
    } else if (!strncmp(cmd, "volume ", 7)) {
        snprintf(line, sizeof(line), "{\"t\":\"volume\",\"pct\":%d}", atoi(cmd + 7));
    } else if (!strcmp(cmd, "assist start") || !strcmp(cmd, "assist stop")) {
        snprintf(line, sizeof(line), "{\"t\":\"assist_cmd\",\"cmd\":\"%s\"}", cmd + 7);
    } else if (!strncmp(cmd, "dismiss ", 8)) {
        json_escape(cmd + 8, esc, sizeof(esc));
        snprintf(line, sizeof(line), "{\"t\":\"dismiss\",\"key\":\"%s\"}", esc);
    } else {
        fprintf(stderr, "link: unknown ctrl '%s'\n", cmd);
        return;
    }
    send_line(line);
}

static void drop_client(const char *why) {
    if (g_client < 0) return;
    printf("link: phone disconnected (%s)\n", why);
    close(g_client);
    g_client = -1;
    g->connected = 0;
    g->call_state = LINK_CALL_IDLE;
    g->media_playing = 0;
    g->media_vol_pct = -1;
    g->assist_state = LINK_ASSIST_IDLE;
    g->assist_level = -1;
    g->assist_seq++;
    bump();
}

static int open_shm(int writable) {
    int fd = open(LINK_SHM_PATH, writable ? (O_RDWR | O_CREAT) : O_RDONLY, 0666);
    if (fd < 0) { perror(LINK_SHM_PATH); return -1; }
    if (writable && ftruncate(fd, sizeof(link_shm_t)) < 0) { perror("ftruncate"); close(fd); return -1; }
    void *p = mmap(NULL, sizeof(link_shm_t), writable ? (PROT_READ | PROT_WRITE) : PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) { perror("mmap"); return -1; }
    g = (link_shm_t *)p;
    return 0;
}

static int cmd_status(void) {
    if (open_shm(0) < 0) return 1;
    static const char *cs[] = { "idle", "ringing", "active", "dialing" };
    printf("connected: %s  device: %s  battery: %d%%\n", g->connected ? "yes" : "no", g->device, g->battery_pct);
    printf("call: %s %s %s\n", cs[g->call_state & 3], g->call_name, g->call_number);
    printf("media: %s - %s [%s] %s %u/%us\n", g->media_artist, g->media_title, g->media_app,
           g->media_playing ? "playing" : "paused", g->media_pos_ms / 1000, g->media_dur_ms / 1000);
    printf("contacts: %u\n", g->contact_count);
    for (uint32_t i = 0; i < g->contact_count && i < 5; i++)
        printf("  %s  %s\n", g->contacts[i].name, g->contacts[i].number);
    printf("notifications: %u\n", g->notif_count);
    for (int i = 0; i < LINK_MAX_NOTIFS; i++) {
        const link_notif_t *n = &g->notifs[i];
        if (n->active) printf("  [%s] %s: %s\n      key=%s\n", n->app, n->title, n->text, n->key);
    }
    return 0;
}

static int cmd_send(int argc, char **argv) {
    char buf[1024] = "";
    for (int i = 2; i < argc; i++) {
        if (i > 2) strncat(buf, " ", sizeof(buf) - strlen(buf) - 1);
        strncat(buf, argv[i], sizeof(buf) - strlen(buf) - 1);
    }
    int s = socket(AF_UNIX, SOCK_DGRAM, 0);
    struct sockaddr_un un = { .sun_family = AF_UNIX };
    snprintf(un.sun_path, sizeof(un.sun_path), "%s", LINK_CTRL_SOCK);
    if (sendto(s, buf, strlen(buf), 0, (struct sockaddr *)&un, sizeof(un)) < 0) { perror("sendto"); return 1; }
    close(s);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && !strcmp(argv[1], "status")) return cmd_status();
    if (argc >= 3 && !strcmp(argv[1], "send")) return cmd_send(argc, argv);

    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    if (open_shm(1) < 0) return 1;
    memset(g, 0, sizeof(*g));
    g->magic = LINK_SHM_MAGIC;
    g->battery_pct = -1;
    g->signal_level = -1;
    g->media_vol_pct = -1;
    g->assist_level = -1;

    int cfd = socket(AF_UNIX, SOCK_DGRAM, 0);
    struct sockaddr_un un = { .sun_family = AF_UNIX };
    snprintf(un.sun_path, sizeof(un.sun_path), "%s", LINK_CTRL_SOCK);
    unlink(LINK_CTRL_SOCK);
    if (bind(cfd, (struct sockaddr *)&un, sizeof(un)) < 0) { perror("bind ctrl"); return 1; }

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(LINK_PORT), .sin_addr.s_addr = INADDR_ANY };
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(lfd, 2) < 0) { perror("listen"); return 1; }
    printf("link: listening on :%d\n", LINK_PORT);

    int ufd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in uaddr = { .sin_family = AF_INET, .sin_port = htons(LINK_NAV_PORT), .sin_addr.s_addr = INADDR_ANY };
    if (ufd < 0 || bind(ufd, (struct sockaddr *)&uaddr, sizeof(uaddr)) < 0) { perror("bind nav"); return 1; }
    printf("link: nav on udp :%d\n", LINK_NAV_PORT);

    static char rx[RX_MAX];
    size_t rx_len = 0;
    uint64_t last_rx = 0, last_ping = 0;

    while (g_run) {
        struct pollfd p[4] = {
            { .fd = lfd, .events = POLLIN },
            { .fd = cfd, .events = POLLIN },
            { .fd = ufd, .events = POLLIN },
            { .fd = g_client, .events = POLLIN },
        };
        int n = poll(p, g_client >= 0 ? 4 : 3, 1000);
        if (n < 0 && errno != EINTR) break;
        uint64_t t = now_ms();

        if (p[0].revents & POLLIN) {
            struct sockaddr_in peer;
            socklen_t pl = sizeof(peer);
            int c = accept(lfd, (struct sockaddr *)&peer, &pl);
            if (c >= 0) {
                drop_client("replaced");
                g_client = c;
                setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                rx_len = 0;
                last_rx = last_ping = t;
                memset(g->notifs, 0, sizeof(g->notifs));
                g->notif_count = 0;
                g->contact_count = 0;
                g->call_count = 0;
                clear_art();
                g->connected = 1;
                bump();
                printf("link: phone connected from %s\n", inet_ntoa(peer.sin_addr));
                send_line("{\"t\":\"hello\",\"host\":\"ApacheOS\",\"ver\":1}");
            }
        }
        if (p[1].revents & POLLIN) {
            char cmd[1024];
            ssize_t r = recv(cfd, cmd, sizeof(cmd) - 1, 0);
            if (r > 0) { cmd[r] = 0; handle_ctrl(cmd); }
        }
        if (p[2].revents & POLLIN) {
            char dg[1024];
            ssize_t r = recv(ufd, dg, sizeof(dg) - 1, 0);
            if (r > 0) { dg[r] = 0; handle_msg(dg); }
        }
        if (g_client >= 0 && (p[3].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t r = recv(g_client, rx + rx_len, sizeof(rx) - 1 - rx_len, 0);
            if (r <= 0) {
                drop_client(r == 0 ? "eof" : "error");
            } else {
                last_rx = t;
                rx_len += (size_t)r;
                rx[rx_len] = 0;
                char *start = rx, *nl;
                while ((nl = memchr(start, '\n', rx_len - (size_t)(start - rx))) != NULL) {
                    *nl = 0;
                    if (nl > start) handle_msg(start);
                    start = nl + 1;
                }
                rx_len -= (size_t)(start - rx);
                memmove(rx, start, rx_len);
                if (rx_len >= sizeof(rx) - 1) rx_len = 0;
            }
        }
        if (g_client >= 0) {
            if (t - last_ping >= 5000) { send_line("{\"t\":\"ping\"}"); last_ping = t; }
            if (t - last_rx >= 20000) drop_client("timeout");
        }
    }

    drop_client("shutdown");
    unlink(LINK_CTRL_SOCK);
    return 0;
}

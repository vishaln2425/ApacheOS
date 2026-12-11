/* Vehicle > Service: the RTR Dash garage (maintenance countdowns, tyre pressure, repairs, fuel diary,
 * service history) as four nested tabs in the iDrive "My vehicle" content column.
 * UI only: everything here is local sample state until the phone link carries the garage.
 * Included from main.c just before render_vehicle(), so it uses main.c's static draw helpers. */

#define SVC_X0       352
#define SVC_W        632
#define SVC_X1       (SVC_X0 + SVC_W)
#define SVC_TAB_Y    122
#define SVC_TAB_H    40
#define SVC_Y0       176   /* scrolling content: top ... */
#define SVC_Y1       506   /* ... and bottom, above the dock */
#define SVC_GAP      14
#define SVC_R        14
#define SVC_PAD      18
#define SVC_HALF     ((SVC_W - SVC_GAP) / 2)

#define SVC_OK       COL_BMW_ICE
#define SVC_SOON     COL_AMBER
#define SVC_OVER     COL_M_RED
#define SVC_CARD_TOP 0xFF1C3566
#define SVC_CARD_BOT 0xFF081430
#define SVC_FIELD_T  0xFF0B1630
#define SVC_FIELD_B  0xFF060D1E

enum { SVC_MAINT, SVC_REPAIRS, SVC_FUEL, SVC_HISTORY, SVC_TABS };
static const char *const svc_tab_name[SVC_TABS] = {"Maintenance", "Repairs", "Fuel", "History"};

enum { SC_ENGINE, SC_DRIVE, SC_BRAKES, SC_SUSP, SC_ELEC, SC_FUEL, SC_CHASSIS, SC_COUNT };
static const char *const svc_cat_name[SC_COUNT] = {
    "Engine & fluids", "Drivetrain", "Brakes", "Suspension & steering",
    "Electrical & sensors", "Fuel & emissions", "Chassis & controls"};

enum { SA_REPLACE, SA_CLEAN, SA_LUBE, SA_INSPECT };
static const char *const svc_act_tag[4] = {"REPLACE", "CLEAN", "LUBE", "INSPECT"};
static const char *const svc_act_past[4] = {"replaced", "cleaned", "lubricated", "inspected"};

enum { SW_OK, SW_SOON, SW_OVER };

typedef struct {
    const char *label, *note;
    int cat, act, interval_km;
    long from_km; /* odometer the countdown runs from; > 0 means the work was recorded there */
} SvcItem;

/* Intervals from the RTR 160 4V owner's manual schedule (the same table RTR Dash seeds) */
static SvcItem svc_items[] = {
    {"Engine oil", "TRU4 Fully Synthetic 10W30 \xC2\xB7 1200 ml", SC_ENGINE, SA_REPLACE, 6000, 12000},
    {"Oil filter", "Replaced at every service", SC_ENGINE, SA_REPLACE, 3000, 12000},
    {"Spark plug", "Or 1 year, whichever is earlier", SC_ENGINE, SA_REPLACE, 12000, 6000},
    {"Air cleaner element", "Paper element \xE2\x80\x94 replace, never clean", SC_ENGINE, SA_REPLACE, 12000, 2000},
    {"Tappet clearance", "Adjust if noisy or hard starting", SC_ENGINE, SA_INSPECT, 6000, 12000},
    {"Drive chain clean & lube", "Chain cleaner, then chain lube", SC_DRIVE, SA_CLEAN, 500, 12900},
    {"Chain and sprockets wear", "Chain and both sprockets go together", SC_DRIVE, SA_INSPECT, 6000, 12000},
    {"Clutch and throttle cables", "Adjust free play, grease the ends", SC_DRIVE, SA_LUBE, 6000, 8000},
    {"Clutch plates", "Inspect; replace if required", SC_DRIVE, SA_REPLACE, 24000, 0},
    {"Brake pad / shoe wear", "Replace if necessary", SC_BRAKES, SA_INSPECT, 6000, 12000},
    {"Brake fluid", "DOT 3 / DOT 4 \xC2\xB7 or 2 years", SC_BRAKES, SA_REPLACE, 21000, 0},
    {"Master cylinder cups", "", SC_BRAKES, SA_REPLACE, 24000, 0},
    {"Front fork oil", "LH 340 cc \xC2\xB7 RH 390 cc", SC_SUSP, SA_REPLACE, 18000, 0},
    {"Steering bearings", "Clean and repack with grease", SC_SUSP, SA_LUBE, 12000, 6000},
    {"Front and rear suspension", "Damage and oil leaks", SC_SUSP, SA_INSPECT, 6000, 12000},
    {"Battery voltage", "Recharge below 12.4 V", SC_ELEC, SA_INSPECT, 6000, 12000},
    {"Wheel speed sensor / toner ring", "Replace if damaged", SC_ELEC, SA_CLEAN, 6000, 7600},
    {"Fuel filter", "", SC_FUEL, SA_INSPECT, 6000, 12000},
    {"Evaporative emission system", "Hoses and canister intact", SC_FUEL, SA_INSPECT, 6000, 12000},
    {"Wheel balancing", "Also after a puncture or tyre change", SC_CHASSIS, SA_INSPECT, 12000, 6000},
    {"All fasteners", "Tighten if necessary", SC_CHASSIS, SA_INSPECT, 6000, 12000},
};
#define SVC_NITEMS ((int)(sizeof(svc_items) / sizeof(svc_items[0])))

typedef struct { const char *what, *date, *workshop, *parts; long odo, cost; } SvcRepair;
static const SvcRepair svc_repairs[] = {
    {"Clutch cable snapped", "14 Nov 2026", "Roadside mechanic", "Clutch cable", 12940, 650},
    {"Front brake caliper rebuild", "02 Oct 2026", "TVS authorised", "Caliper seal kit, pads", 11870, 2400},
    {"Rear tyre puncture", "28 Sep 2026", "Tyre shop", "Tubeless plug", 11205, 200},
    {"Headlamp relay failed", "09 Aug 2026", "TVS authorised", "Relay", 9870, 1600},
};
#define SVC_NREPAIRS ((int)(sizeof(svc_repairs) / sizeof(svc_repairs[0])))

typedef struct { float litres; long cost, odo; const char *date; } SvcFill;
static const SvcFill svc_fills[] = { /* newest first */
    {9.6f, 1004, 13402, "08 Dec"}, {10.2f, 1067, 12999, "26 Nov"}, {9.8f, 1025, 12575, "15 Nov"},
    {10.5f, 1098, 12177, "03 Nov"}, {9.1f, 952, 11728, "22 Oct"}, {10.0f, 1046, 11369, "11 Oct"},
    {9.7f, 1014, 10957, "30 Sep"}, {10.4f, 1088, 10540, "18 Sep"},
};
#define SVC_NFILLS ((int)(sizeof(svc_fills) / sizeof(svc_fills[0])))

#define SVC_LAST_SERVICE_KM  12000L
#define SVC_NEXT_SERVICE_KM  18000L
#define SVC_NEXT_SERVICE_DAYS 112
#define SVC_FUEL_RATE        "104.60"
#define SVC_TYRE_DAYS        7

static const long svc_odo = 13486;
static int svc_tab = SVC_MAINT;
static float svc_tab_pos = 0.0f;        /* animated indicator, in tab units */
static float svc_scroll[SVC_TABS], svc_vel;
static int svc_content_h[SVC_TABS];
static int svc_open[SC_COUNT] = {[SC_ENGINE] = 1, [SC_DRIVE] = 1};
static int svc_filter = 0;              /* 0 all, 1 due soon, 2 on track */
static int svc_sort_cat = 0;            /* 0 by due distance, 1 by category */
static int svc_tyre_pillion = 0;
static int svc_tyre_age = 2;            /* days since the last pressure check */

/* ---- model ---- */

static long svc_left(const SvcItem *it) { return it->from_km + it->interval_km - svc_odo; }

static int svc_wear(const SvcItem *it) {
    long l = svc_left(it);
    return l <= 0 ? SW_OVER : l <= it->interval_km * 15L / 100L ? SW_SOON : SW_OK;
}

static uint32_t svc_wear_col(int w) { return w == SW_OVER ? SVC_OVER : w == SW_SOON ? SVC_SOON : SVC_OK; }

static float svc_used(const SvcItem *it) {
    float f = (float)(svc_odo - it->from_km) / (float)it->interval_km;
    return f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
}

static float svc_kmpl(int i) {
    if (i + 1 >= SVC_NFILLS || svc_fills[i].litres <= 0.0f) return -1.0f;
    return (float)(svc_fills[i].odo - svc_fills[i + 1].odo) / svc_fills[i].litres;
}

/* ---- primitives ---- */

static int svc_vis(int y, int h) { return y + h > SVC_Y0 && y < SVC_Y1; }

static int svc_tap(int x, int y, int w, int h) {
    return tap_box(x, y, w, h) && press_y0 >= SVC_Y0 && press_y0 < SVC_Y1;
}

static void svc_card(int x, int y, int w, int h) {
    glass_body(x, y, w, h, SVC_R, SVC_CARD_TOP, SVC_CARD_BOT, 150, COL_BMW_ICE, 110, 22, 0);
}

static void svc_hair(int x, int y, int w) { fill_rounded_pill(x, y, w, 1, 0, COL_WHITE, 26); }
static void svc_vhair(int x, int y, int h) { fill_rounded_pill(x, y, 1, h, 0, COL_WHITE, 26); }

static void svc_dot(float cx, float cy, uint32_t col) {
    draw_circle_f(cx, cy, 6.5f, col, 45);
    draw_circle_f(cx, cy, 3.6f, col, 255);
}

static void svc_bar(int x, int y, int w, float f, uint32_t col) {
    fill_rounded_pill(x, y, w, 4, 2, COL_WHITE, 30);
    int fw = (int)lroundf(w * f);
    if (fw >= 4) {
        fill_rounded_pill(x - 1, y - 2, fw + 2, 8, 4, col, 30);
        fill_rounded_pill(x, y, fw, 4, 2, col, 240);
    }
}

static void svc_caps(int x, int cy, const char *s, uint32_t col) {
    text_draw_c(FONT_MV_TAB, x, text_top(FONT_MV_TAB, cy), s, col);
}

static void svc_text_r(int st, int xr, int y, const char *s, uint32_t col) { text_draw_c(st, xr - text_w(st, s), y, s, col); }

static void svc_chevron(float cx, float cy, int dir, uint32_t col, uint8_t a) {
    /* dir 0 right, 1 down, 2 up */
    const float s = 4.5f;
    if (dir == 0) {
        draw_line_f(cx - s * 0.5f, cy - s, cx + s * 0.5f, cy, 1.8f, col, a);
        draw_line_f(cx + s * 0.5f, cy, cx - s * 0.5f, cy + s, 1.8f, col, a);
    } else {
        float d = dir == 1 ? 1.0f : -1.0f;
        draw_line_f(cx - s, cy - s * 0.5f * d, cx, cy + s * 0.5f * d, 1.8f, col, a);
        draw_line_f(cx, cy + s * 0.5f * d, cx + s, cy - s * 0.5f * d, 1.8f, col, a);
    }
}

static void svc_wrench(float cx, float cy, float k, uint32_t col, uint8_t a) {
    const float hx = cx + 3.4f * k, hy = cy - 3.4f * k;
    draw_ring_arc(hx, hy, 3.6f * k, 1.9f * k, 0.0f, 270.0f, col, a);
    draw_line_f(hx - 2.6f * k, hy + 2.6f * k, cx - 6.4f * k, cy + 6.4f * k, 2.4f * k, col, a);
}

/* The Indian rupee sign is not in the UI font, so it is drawn to the style's cap height */
static void svc_rupee(float x, int st, int base, uint32_t col) {
    const float px = text_styles[st].px, h = px * 0.68f, w = h * 0.62f, top = base - h;
    const float t = px < 17.0f ? 1.25f : px * 0.065f;
    const float bx = x + w * 0.36f, br = h * 0.27f;
    draw_line_f(x, top + t * 0.5f, x + w, top + t * 0.5f, t, col, 255);
    draw_line_f(x, top + h * 0.29f, x + w, top + h * 0.29f, t, col, 255);
    draw_ring_arc(bx, top + br + t * 0.5f, br, t, -90.0f, 180.0f, col, 255);
    draw_line_f(x, top + 2.0f * br + t * 0.5f, bx, top + 2.0f * br + t * 0.5f, t, col, 255);
    draw_line_f(x + w * 0.12f, top + 2.0f * br + t * 0.5f, x + w * 0.86f, top + h, t * 1.05f, col, 255);
}

/* Rupee amount on a baseline. Returns its width; draws only when draw is set (for centring). */
static int svc_money(int st, int x, int base, const char *num, uint32_t col, int draw) {
    const float px = text_styles[st].px;
    int adv = (int)lroundf(px * 0.68f * 0.62f + px * 0.2f);
    if (draw) {
        svc_rupee((float)x, st, base, col);
        text_draw_c(st, x + adv, text_top_base(st, base), num, col);
    }
    return adv + text_w(st, num);
}

static void svc_money_c(int st, int cx, int base, const char *num, uint32_t col) {
    int w = svc_money(st, 0, base, num, col, 0);
    svc_money(st, cx - w / 2, base, num, col, 1);
}

static void svc_money_r(int st, int xr, int base, const char *num, uint32_t col) {
    int w = svc_money(st, 0, base, num, col, 0);
    svc_money(st, xr - w, base, num, col, 1);
}

static void svc_fmt(long v, char *out, size_t n) { veh_fmt_km(v, out, n); }

static int svc_button(int x, int y, int w, int h, const char *label, int primary, int enabled) {
    if (primary && enabled) glass_body(x, y, w, h, 10, COL_BMW_SKY, COL_BMW_DEEP, 205, COL_BMW_ICE, 235, 130, 0);
    else glass_body(x, y, w, h, 10, 0xFF1C3566, 0xFF081430, enabled ? 175 : 120, COL_BMW_ICE, enabled ? 150 : 60, enabled ? 34 : 14, 0);
    text_center_c(FONT_BUTTON, x + w / 2, text_top(FONT_BUTTON, y + h / 2), label, enabled ? COL_WHITE : COL_TXT_SECONDARY);
    return enabled && svc_tap(x, y, w, h);
}

static int svc_chip_w(const char *s) { return text_w(FONT_BUTTON, s) + 32; }

static int svc_chip(int x, int y, const char *label, int sel) {
    const int w = svc_chip_w(label), h = 32;
    if (sel) glass_body(x, y, w, h, h / 2, COL_BMW_SKY, COL_BMW_DEEP, 205, COL_BMW_ICE, 235, 130, 0);
    else stroke_rounded((float)x, (float)y, (float)w, (float)h, h / 2.0f, 1.0f, COL_WHITE, 46);
    text_center_c(FONT_BUTTON, x + w / 2, text_top(FONT_BUTTON, y + h / 2), label, sel ? COL_WHITE : COL_TXT_PRIMARY);
    return svc_tap(x, y, w, h);
}

static void svc_field(int x, int y, int w, int h, const char *hint, const char *value) {
    fill_rounded_grad(x, y, w, h, 9, SVC_FIELD_T, SVC_FIELD_B, 215);
    stroke_rounded((float)x, (float)y, (float)w, (float)h, 9.0f, 1.0f, COL_WHITE, 34);
    text_draw_c(FONT_TITLE, x + 14, text_top(FONT_TITLE, y + h / 2), value ? value : hint,
                value ? COL_TXT_PRIMARY : COL_TXT_SECONDARY);
}

/* Section heading over a group of cards, with an optional count badge */
static int svc_heading(int y, const char *s, int count, uint32_t badge) {
    if (svc_vis(y, 30)) {
        svc_caps(SVC_X0 + 4, y + 14, s, COL_TXT_SECONDARY);
        if (count > 0) {
            char n[8];
            snprintf(n, sizeof(n), "%d", count);
            int bx = SVC_X0 + 4 + text_w(FONT_MV_TAB, s) + 10, bw = text_w(FONT_MV_TAB, n) + 14;
            fill_rounded_pill(bx, y + 5, bw < 20 ? 20 : bw, 18, 9, badge, 220);
            text_center_c(FONT_MV_TAB, bx + (bw < 20 ? 20 : bw) / 2, text_top(FONT_MV_TAB, y + 14), n, COL_WHITE);
        }
    }
    return 30;
}

/* Value over caption, centred on cx (the summary strips) */
static void svc_stat(int cx, int y, const char *v, const char *unit, const char *cap, uint32_t col) {
    info_value(FONT_DISPLAY, FONT_SECONDARY, cx, y + 44, v, unit, col, 0);
    text_center_c(FONT_CAPTION, cx, y + 58, cap, COL_TXT_SECONDARY);
}

/* ===================================================================== maintenance */

static void svc_status_card(int x, int y) {
    int cnt[3] = {0, 0, 0};
    for (int i = 0; i < SVC_NITEMS; i++) cnt[svc_wear(&svc_items[i])]++;
    svc_card(x, y, SVC_HALF, 140);
    svc_caps(x + SVC_PAD, y + 24, "MAINTENANCE STATUS", COL_TXT_SECONDARY);
    static const int order[3] = {SW_OVER, SW_SOON, SW_OK};
    static const char *const cap[3] = {"OVERDUE", "DUE SOON", "ON TRACK"};
    const int cw = (SVC_HALF - 2 * SVC_PAD) / 3;
    for (int i = 0; i < 3; i++) {
        int w = order[i], cx = x + SVC_PAD + cw * i + cw / 2;
        char n[8];
        snprintf(n, sizeof(n), "%d", cnt[w]);
        uint32_t col = cnt[w] == 0 ? COL_TXT_SECONDARY : (w == SW_OK ? COL_TXT_PRIMARY : svc_wear_col(w));
        int nw = text_w(FONT_DISPLAY, n);
        svc_dot(cx - nw / 2.0f - 11.0f, y + 62, svc_wear_col(w));
        text_draw_c(FONT_DISPLAY, cx - nw / 2 + 4, text_top(FONT_DISPLAY, y + 62), n, col);
        text_center_c(FONT_CAPTION, cx + 4, y + 82, cap[i], COL_TXT_SECONDARY);
        if (i) svc_vhair(x + SVC_PAD + cw * i, y + 46, 50);
    }
    svc_hair(x + SVC_PAD, y + 106, SVC_HALF - 2 * SVC_PAD);
    char v[48], km[16];
    svc_fmt(SVC_LAST_SERVICE_KM, km, sizeof(km));
    snprintf(v, sizeof(v), "%s km \xC2\xB7 TVS authorised", km);
    text_draw_c(FONT_CAPTION, x + SVC_PAD, text_top(FONT_CAPTION, y + 123), "LAST SERVICE", COL_TXT_SECONDARY);
    svc_text_r(FONT_LABEL, x + SVC_HALF - SVC_PAD, text_top(FONT_LABEL, y + 123), v, COL_TXT_PRIMARY);
}

static void svc_next_card(int x, int y) {
    svc_card(x, y, SVC_HALF, 140);
    long left = SVC_NEXT_SERVICE_KM - svc_odo;
    int warn = left <= 600;
    svc_dot(x + SVC_PAD + 4, y + 24, warn ? SVC_SOON : SVC_OK);
    svc_caps(x + SVC_PAD + 16, y + 24, "NEXT SERVICE", COL_TXT_SECONDARY);
    const char *log = "Service log";
    int lw = text_w(FONT_LABEL, log), lx = x + SVC_HALF - SVC_PAD - 12 - lw;
    text_draw_c(FONT_LABEL, lx, text_top(FONT_LABEL, y + 24), log, COL_TXT_ACTIVE);
    svc_chevron(x + SVC_HALF - SVC_PAD - 3, y + 24, 0, COL_TXT_ACTIVE, 230);
    if (svc_tap(lx - 10, y + 6, lw + 34, 36)) { svc_tab = SVC_HISTORY; svc_vel = 0; }

    text_draw(FONT_HEADLINE, x + SVC_PAD, y + 38, "Periodic service");
    float f = (float)(svc_odo - SVC_LAST_SERVICE_KM) / (float)(SVC_NEXT_SERVICE_KM - SVC_LAST_SERVICE_KM);
    svc_bar(x + SVC_PAD, y + 70, SVC_HALF - 2 * SVC_PAD, f < 0 ? 0 : f > 1 ? 1 : f, warn ? SVC_SOON : SVC_OK);

    char a[24], b[24], c[24], t[16];
    svc_fmt(SVC_NEXT_SERVICE_KM, t, sizeof(t));
    snprintf(a, sizeof(a), "%s km", t);
    svc_fmt(left < 0 ? -left : left, t, sizeof(t));
    snprintf(b, sizeof(b), left < 0 ? "%s km over" : "%s km", t);
    snprintf(c, sizeof(c), "%d days", SVC_NEXT_SERVICE_DAYS);
    const char *cap[3] = {"DUE AT", "REMAINING", "OR WITHIN"}, *val[3] = {a, b, c};
    const int cw = (SVC_HALF - 2 * SVC_PAD) / 3;
    for (int i = 0; i < 3; i++) {
        int cx = x + SVC_PAD + cw * i;
        text_draw_c(FONT_CAPTION, cx, y + 88, cap[i], COL_TXT_SECONDARY);
        text_draw_c(FONT_TITLE_L, cx, y + 106, val[i], i == 1 && left < 0 ? SVC_OVER : COL_TXT_PRIMARY);
    }
}

static void svc_tyre_card(int x, int y) {
    const int h = 132;
    svc_card(x, y, SVC_W, h);
    int left = SVC_TYRE_DAYS - svc_tyre_age;
    uint32_t sc = left <= 0 ? SVC_OVER : left <= 2 ? SVC_SOON : SVC_OK;
    svc_dot(x + SVC_PAD + 4, y + 24, sc);
    svc_caps(x + SVC_PAD + 16, y + 24, "TYRE PRESSURE", COL_TXT_SECONDARY);
    char st[24];
    if (left <= 0) snprintf(st, sizeof(st), "Check due now");
    else snprintf(st, sizeof(st), "%d day%s left", left, left == 1 ? "" : "s");
    int hx = x + SVC_PAD + 24 + text_w(FONT_MV_TAB, "TYRE PRESSURE");
    text_draw_c(FONT_LABEL, hx, text_top(FONT_LABEL, y + 24), st, left <= 2 ? sc : COL_TXT_SECONDARY);

    const int front = 25, rear = svc_tyre_pillion ? 32 : 28;
    char fv[8], rv[8], lc[16];
    snprintf(fv, sizeof(fv), "%d", front);
    snprintf(rv, sizeof(rv), "%d", rear);
    if (svc_tyre_age == 0) snprintf(lc, sizeof(lc), "Today");
    else snprintf(lc, sizeof(lc), "%dd ago", svc_tyre_age);
    static const char *const cap[3] = {"FRONT", "REAR", "LAST CHECKED"};
    for (int i = 0; i < 3; i++) {
        int cx = x + SVC_PAD + i * 112;
        text_draw_c(FONT_CAPTION, cx, y + 44, cap[i], COL_TXT_SECONDARY);
        if (i < 2) info_value(FONT_DISPLAY, FONT_SECONDARY, cx, y + 86, i ? rv : fv, "psi", COL_TXT_PRIMARY, 1);
        else text_draw_c(FONT_HEADLINE, cx, text_top_base(FONT_HEADLINE, y + 86), lc, COL_TXT_PRIMARY);
    }
    text_draw_c(FONT_CAPTION, x + SVC_PAD, y + 104, "Check cold, before riding. Nitrogen holds", COL_TXT_SECONDARY);
    text_draw_c(FONT_CAPTION, x + SVC_PAD, y + 117, "pressure longer as the tyre heats up.", COL_TXT_SECONDARY);

    /* load chips and the check button, right column */
    const int rw = 264, rx = x + SVC_W - SVC_PAD - rw, cw = (rw - 8) / 2;
    static const char *const load[2] = {"Rider only", "With pillion"};
    for (int i = 0; i < 2; i++) {
        int bx = rx + i * (cw + 8), sel = svc_tyre_pillion == i;
        if (sel) glass_body(bx, y + 40, cw, 38, 10, COL_BMW_SKY, COL_BMW_DEEP, 205, COL_BMW_ICE, 235, 130, 0);
        else stroke_rounded((float)bx, (float)(y + 40), (float)cw, 38.0f, 10.0f, 1.0f, COL_WHITE, 46);
        text_center_c(FONT_BUTTON, bx + cw / 2, text_top(FONT_BUTTON, y + 59), load[i], sel ? COL_WHITE : COL_TXT_PRIMARY);
        if (svc_tap(bx, y + 40, cw, 38)) svc_tyre_pillion = i;
    }
    if (svc_button(rx, y + 84, rw, 38, svc_tyre_age ? "Mark checked today" : "Checked today", 0, svc_tyre_age != 0))
        svc_tyre_age = 0;
}

static void svc_attention_card(int x, int y, SvcItem *it) {
    const int h = 84;
    svc_card(x, y, SVC_W, h);
    fill_rounded_pill(x + 8, y + 16, 3, h - 32, 1, SVC_OVER, 240);
    text_draw(FONT_TITLE_L, x + 24, y + 14, it->label);
    int tx = x + 24 + text_w(FONT_TITLE_L, it->label) + 10, tw = text_w(FONT_MV_TAB, svc_act_tag[it->act]) + 14;
    stroke_rounded((float)tx, (float)(y + 14), (float)tw, 18.0f, 5.0f, 1.0f, SVC_OVER, 150);
    text_center_c(FONT_MV_TAB, tx + tw / 2, text_top(FONT_MV_TAB, y + 23), svc_act_tag[it->act], SVC_OVER);
    if (it->note[0]) text_draw_c(FONT_CAPTION, x + 24, y + 38, it->note, COL_TXT_SECONDARY);
    char km[16], s[48];
    svc_fmt(-svc_left(it), km, sizeof(km));
    snprintf(s, sizeof(s), "%s km overdue", km);
    svc_bar(x + 24, y + 62, 200, 1.0f, SVC_OVER);
    text_draw_c(FONT_LABEL, x + 236, text_top(FONT_LABEL, y + 64), s, SVC_OVER);
    svc_button(x + SVC_W - SVC_PAD - 116 - 10 - 132, y + 22, 132, 40, "Edit last done", 0, 1);
    if (svc_button(x + SVC_W - SVC_PAD - 116, y + 22, 116, 40, "Mark done", 1, 1)) it->from_km = svc_odo;
}

static int svc_cat_rows(int cat, int *rows) {
    int n = 0;
    for (int i = 0; i < SVC_NITEMS; i++) {
        const SvcItem *it = &svc_items[i];
        int w = svc_wear(it);
        if (it->cat != cat || w == SW_OVER) continue;
        if (svc_filter == 1 && w != SW_SOON) continue;
        if (svc_filter == 2 && w != SW_OK) continue;
        rows[n++] = i;
    }
    for (int a = 1; a < n; a++) /* nearest due first */
        for (int b = a; b > 0 && svc_left(&svc_items[rows[b]]) < svc_left(&svc_items[rows[b - 1]]); b--) {
            int t = rows[b]; rows[b] = rows[b - 1]; rows[b - 1] = t;
        }
    return n;
}

#define SVC_CAT_HEAD 54
#define SVC_ROW_H    54

static int svc_category_card(int x, int y, int cat, const int *rows, int n) {
    int open = svc_open[cat], soon = 0;
    for (int i = 0; i < n; i++) soon += svc_wear(&svc_items[rows[i]]) == SW_SOON;
    int h = SVC_CAT_HEAD + (open ? n * SVC_ROW_H + 6 : 0);
    if (!svc_vis(y, h)) return h;
    svc_card(x, y, SVC_W, h);
    const int cy = y + SVC_CAT_HEAD / 2;
    svc_dot(x + SVC_PAD + 4, cy, soon ? SVC_SOON : SVC_OK);
    text_draw_c(FONT_TITLE_L, x + SVC_PAD + 18, text_top(FONT_TITLE_L, cy), svc_cat_name[cat], COL_TXT_PRIMARY);
    char c[24];
    snprintf(c, sizeof(c), "%d item%s", n, n == 1 ? "" : "s");
    text_draw_c(FONT_CAPTION, x + SVC_PAD + 30 + text_w(FONT_TITLE_L, svc_cat_name[cat]), text_top(FONT_CAPTION, cy + 1), c, COL_TXT_SECONDARY);
    char s[24];
    if (soon) snprintf(s, sizeof(s), "%d due soon", soon);
    else snprintf(s, sizeof(s), "All on track");
    svc_text_r(FONT_LABEL, x + SVC_W - 52, text_top(FONT_LABEL, cy), s, soon ? SVC_SOON : COL_TXT_SECONDARY);
    svc_chevron(x + SVC_W - 28, cy, open ? 2 : 1, COL_TXT_PRIMARY, 220);
    if (svc_tap(x, y, SVC_W, SVC_CAT_HEAD)) svc_open[cat] = !open;
    if (!open) return h;

    for (int i = 0; i < n; i++) {
        const SvcItem *it = &svc_items[rows[i]];
        int ry = y + SVC_CAT_HEAD + i * SVC_ROW_H, w = svc_wear(it), rc = ry + SVC_ROW_H / 2;
        if (!svc_vis(ry, SVC_ROW_H)) continue;
        svc_hair(x + SVC_PAD, ry, SVC_W - 2 * SVC_PAD);
        text_draw_c(FONT_TITLE, x + SVC_PAD + 18, it->note[0] ? ry + 10 : text_top(FONT_TITLE, rc), it->label, COL_TXT_PRIMARY);
        if (it->note[0]) text_draw_c(FONT_CAPTION, x + SVC_PAD + 18, ry + 30, it->note, COL_TXT_SECONDARY);
        int tw = text_w(FONT_MV_TAB, svc_act_tag[it->act]) + 14, tx = x + 346;
        stroke_rounded((float)tx, (float)(rc - 9), (float)tw, 18.0f, 5.0f, 1.0f, COL_WHITE, 50);
        text_center_c(FONT_MV_TAB, tx + tw / 2, text_top(FONT_MV_TAB, rc), svc_act_tag[it->act], COL_TXT_SECONDARY);
        svc_bar(x + 432, rc - 2, 96, svc_used(it), svc_wear_col(w));
        char km[16], v[24];
        svc_fmt(svc_left(it), km, sizeof(km));
        snprintf(v, sizeof(v), "%s km", km);
        svc_text_r(FONT_BUTTON, x + SVC_W - SVC_PAD, text_top(FONT_BUTTON, rc), v, w == SW_SOON ? SVC_SOON : COL_TXT_PRIMARY);
    }
    return h;
}

static int svc_draw_maint(int y0) {
    int x = SVC_X0, y = y0;
    if (svc_vis(y, 140)) {
        svc_status_card(x, y);
        svc_next_card(x + SVC_HALF + SVC_GAP, y);
    }
    y += 140 + SVC_GAP;
    if (svc_vis(y, 132)) svc_tyre_card(x, y);
    y += 132 + SVC_GAP + 4;

    int over[SVC_NITEMS], no = 0;
    for (int i = 0; i < SVC_NITEMS; i++)
        if (svc_wear(&svc_items[i]) == SW_OVER) over[no++] = i;
    if (no) {
        y += svc_heading(y, "NEEDS ATTENTION", no, SVC_OVER);
        for (int i = 0; i < no; i++) {
            if (svc_vis(y, 84)) svc_attention_card(x, y, &svc_items[over[i]]);
            y += 84 + 10;
        }
        y += 8;
    }

    y += svc_heading(y, "UPCOMING MAINTENANCE", 0, 0);
    if (svc_vis(y, 40)) {
        static const char *const f[3] = {"All", "Due soon", "On track"};
        int cx = x;
        for (int i = 0; i < 3; i++) {
            if (svc_chip(cx, y + 2, f[i], svc_filter == i)) svc_filter = i;
            cx += svc_chip_w(f[i]) + 8;
        }
        const char *sl = svc_sort_cat ? "By category" : "By due distance";
        int sw = svc_chip_w(sl), sx = SVC_X1 - sw;
        text_draw_c(FONT_CAPTION, sx - 10 - text_w(FONT_CAPTION, "SORT"), text_top(FONT_CAPTION, y + 18), "SORT", COL_TXT_SECONDARY);
        stroke_rounded((float)sx, (float)(y + 2), (float)sw, 32.0f, 16.0f, 1.0f, COL_WHITE, 46);
        text_center_c(FONT_BUTTON, sx + sw / 2, text_top(FONT_BUTTON, y + 18), sl, COL_TXT_PRIMARY);
        if (svc_tap(sx, y + 2, sw, 32)) svc_sort_cat = !svc_sort_cat;
    }
    y += 46;

    int order[SC_COUNT], rows[SC_COUNT][SVC_NITEMS], nrow[SC_COUNT], shown = 0;
    long key[SC_COUNT];
    for (int c = 0; c < SC_COUNT; c++) {
        nrow[c] = svc_cat_rows(c, rows[c]);
        order[c] = c;
        key[c] = svc_sort_cat || !nrow[c] ? c : svc_left(&svc_items[rows[c][0]]);
    }
    if (!svc_sort_cat)
        for (int a = 1; a < SC_COUNT; a++)
            for (int b = a; b > 0 && key[order[b]] < key[order[b - 1]]; b--) {
                int t = order[b]; order[b] = order[b - 1]; order[b - 1] = t;
            }
    for (int k = 0; k < SC_COUNT; k++) {
        int c = order[k];
        if (!nrow[c]) continue;
        y += svc_category_card(x, y, c, rows[c], nrow[c]) + 10;
        shown++;
    }
    if (!shown) {
        if (svc_vis(y, 60)) {
            text_center_c(FONT_HEADLINE, x + SVC_W / 2, y + 8, "Nothing here", COL_TXT_PRIMARY);
            text_center_c(FONT_SECONDARY, x + SVC_W / 2, y + 36, "No items match this filter right now.", COL_TXT_SECONDARY);
        }
        y += 70;
    }
    return y - y0;
}

/* ===================================================================== repairs */

static int svc_draw_repairs(int y0) {
    int x = SVC_X0, y = y0;
    long spent = 0;
    for (int i = 0; i < SVC_NREPAIRS; i++) spent += svc_repairs[i].cost;
    if (svc_vis(y, 92)) {
        svc_card(x, y, SVC_W, 92);
        const int cw = SVC_W / 3;
        char n[8], m[16];
        snprintf(n, sizeof(n), "%d", SVC_NREPAIRS);
        svc_fmt(spent, m, sizeof(m));
        svc_stat(x + cw / 2, y + 8, n, "", "REPAIRS LOGGED", COL_TXT_PRIMARY);
        svc_money_c(FONT_DISPLAY, x + cw + cw / 2, y + 52, m, COL_TXT_PRIMARY);
        text_center_c(FONT_CAPTION, x + cw + cw / 2, y + 66, "SPENT ON REPAIRS", COL_TXT_SECONDARY);
        svc_stat(x + 2 * cw + cw / 2, y + 8, "14 Nov", "", "MOST RECENT", COL_TXT_PRIMARY);
        svc_vhair(x + cw, y + 20, 52);
        svc_vhair(x + 2 * cw, y + 20, 52);
    }
    y += 92 + SVC_GAP;

    if (svc_vis(y, 150)) {
        svc_card(x, y, SVC_W, 150);
        svc_wrench(x + SVC_PAD + 6, y + 24, 0.62f, COL_BMW_ICE, 235);
        svc_caps(x + SVC_PAD + 20, y + 24, "LOG A RUNNING REPAIR", COL_TXT_SECONDARY);
        const int fx = x + SVC_PAD, fw = SVC_W - 2 * SVC_PAD;
        svc_field(fx, y + 42, fw, 40, "What went wrong? e.g. clutch cable snapped", NULL);
        char odo[16];
        svc_fmt(svc_odo, odo, sizeof(odo));
        const int w[4] = {106, 96, 150, 124};
        const char *hint[4] = {"Odometer", "Cost", "Parts replaced", "Workshop"};
        int cx = fx;
        for (int i = 0; i < 4; i++) {
            svc_field(cx, y + 92, w[i], 40, hint[i], i == 0 ? odo : NULL);
            cx += w[i] + 8;
        }
        svc_button(cx, y + 92, fx + fw - cx, 40, "Save repair", 1, 0);
    }
    y += 150 + SVC_GAP + 4;

    y += svc_heading(y, "REPAIR LOG", SVC_NREPAIRS, COL_BMW_SKY);
    for (int i = 0; i < SVC_NREPAIRS; i++) {
        const SvcRepair *r = &svc_repairs[i];
        if (svc_vis(y, 76)) {
            svc_card(x, y, SVC_W, 76);
            draw_circle_f(x + 38, y + 38, 20, COL_BMW_SKY, 60);
            stroke_rounded(x + 18.0f, y + 18.0f, 40.0f, 40.0f, 20.0f, 1.0f, COL_BMW_ICE, 90);
            svc_wrench(x + 38, y + 38, 0.78f, COL_WHITE, 235);
            text_draw(FONT_TITLE_L, x + 72, y + 14, r->what);
            char km[16], meta[96];
            svc_fmt(r->odo, km, sizeof(km));
            snprintf(meta, sizeof(meta), "%s km  \xC2\xB7  %s  \xC2\xB7  %s", km, r->date, r->workshop);
            text_draw_c(FONT_LABEL, x + 72, y + 38, meta, COL_TXT_SECONDARY);
            snprintf(meta, sizeof(meta), "Parts: %s", r->parts);
            text_draw_c(FONT_CAPTION, x + 72, y + 56, meta, COL_TXT_SECONDARY);
            char m[16];
            svc_fmt(r->cost, m, sizeof(m));
            svc_money_r(FONT_HEADLINE, x + SVC_W - SVC_PAD, y + 46, m, COL_TXT_PRIMARY);
        }
        y += 76 + 10;
    }
    return y - y0;
}

/* ===================================================================== fuel */

static int svc_draw_fuel(int y0) {
    int x = SVC_X0, y = y0;
    float sum = 0.0f, best = 0.0f, worst = 1e9f;
    int n = 0;
    long cost = 0;
    for (int i = 0; i < SVC_NFILLS; i++) {
        float k = svc_kmpl(i);
        if (k <= 0.0f) continue;
        sum += k; n++;
        cost += svc_fills[i].cost;
        if (k > best) best = k;
        if (k < worst) worst = k;
    }
    const float avg = n ? sum / n : 0.0f;
    const long dist = svc_fills[0].odo - svc_fills[SVC_NFILLS - 1].odo;

    if (svc_vis(y, 92)) {
        svc_card(x, y, SVC_W, 92);
        const int cw = SVC_W / 3;
        char a[16], l[16], m[16];
        snprintf(a, sizeof(a), "%.1f", avg);
        snprintf(l, sizeof(l), "%.1f", svc_fills[0].litres);
        svc_fmt(dist > 0 ? cost * 1000 / dist : 0, m, sizeof(m));
        svc_stat(x + cw / 2, y + 8, a, "km/L", "AVERAGE ECONOMY", COL_TXT_PRIMARY);
        svc_stat(x + cw + cw / 2, y + 8, l, "L", "LAST FILL", COL_TXT_PRIMARY);
        svc_money_c(FONT_DISPLAY, x + 2 * cw + cw / 2, y + 52, m, COL_TXT_PRIMARY);
        text_center_c(FONT_CAPTION, x + 2 * cw + cw / 2, y + 66, "PER 1,000 KM", COL_TXT_SECONDARY);
        svc_vhair(x + cw, y + 20, 52);
        svc_vhair(x + 2 * cw, y + 20, 52);
    }
    y += 92 + SVC_GAP;

    const int ch = 186;
    if (svc_vis(y, ch)) {
        svc_card(x, y, SVC_W, ch);
        draw_icon(ICON_RS_CHART, x + SVC_PAD + 6, y + 24, COL_BMW_ICE, 235);
        svc_caps(x + SVC_PAD + 22, y + 24, "FUEL ECONOMY", COL_TXT_SECONDARY);
        char al[48];
        snprintf(al, sizeof(al), "- - -  average %.1f km/L", avg);
        int aw = text_w(FONT_CAPTION, al), ax = x + SVC_W - SVC_PAD - aw;
        text_draw_c(FONT_CAPTION, ax, text_top(FONT_CAPTION, y + 24), al, COL_BMW_ICE);
        svc_text_r(FONT_CAPTION, ax - 16, text_top(FONT_CAPTION, y + 24), "km/L per fill-up", COL_TXT_SECONDARY);
        const int gx = x + SVC_PAD + 8, gw = SVC_W - 2 * SVC_PAD - 16, gt = y + 62, gb = y + 146;
        const int np = SVC_NFILLS - 1, slot = gw / np, bw = 30;
        const float lo = worst - 3.0f, hi = best + 0.5f;
        /* average line, dashed */
        int ay = gb - (int)((avg - lo) / (hi - lo) * (gb - gt));
        for (int dx = gx; dx < gx + gw; dx += 10) fill_rounded_pill(dx, ay, 5, 1, 0, COL_BMW_ICE, 110);
        for (int j = 0; j < np; j++) {
            int i = np - 1 - j; /* oldest left */
            float k = svc_kmpl(i);
            int bx = gx + j * slot + (slot - bw) / 2, bh = (int)((k - lo) / (hi - lo) * (gb - gt));
            if (bh < 4) bh = 4;
            int last = i == 0;
            if (last) fill_rounded_grad(bx, gb - bh, bw, bh, 6, COL_BMW_ICE, COL_BMW_SKY, 245);
            else fill_rounded_grad(bx, gb - bh, bw, bh, 6, 0xFF3A5C96, 0xFF1C3566, 230);
            char v[8];
            snprintf(v, sizeof(v), "%.1f", k);
            text_center_c(FONT_CAPTION, bx + bw / 2, gb - bh - 16, v, last ? COL_WHITE : COL_TXT_SECONDARY);
            text_center_c(FONT_CAPTION, bx + bw / 2, gb + 10, svc_fills[i].date, last ? COL_WHITE : COL_TXT_SECONDARY);
        }
        svc_hair(gx, gb, gw);
    }
    y += ch + SVC_GAP;

    if (svc_vis(y, 100)) {
        svc_card(x, y, SVC_W, 100);
        draw_icon(ICON_INFO_FUEL, x + SVC_PAD + 6, y + 24, COL_BMW_ICE, 235);
        svc_caps(x + SVC_PAD + 22, y + 24, "LOG A FILL-UP", COL_TXT_SECONDARY);
        const char *rate = "Petrol at " SVC_FUEL_RATE " / L";
        int rw = svc_money(FONT_CAPTION, 0, 0, "", 0, 0);
        int rx = x + SVC_W - SVC_PAD - text_w(FONT_CAPTION, rate) - rw - 2;
        text_draw_c(FONT_CAPTION, rx, text_top(FONT_CAPTION, y + 24), "Petrol at ", COL_TXT_SECONDARY);
        int px = rx + text_w(FONT_CAPTION, "Petrol at ");
        svc_money(FONT_CAPTION, px, text_top(FONT_CAPTION, y + 24) + (int)lroundf(text_styles[FONT_CAPTION].px * TEXT_ASCENT_EM),
                  SVC_FUEL_RATE " / L", COL_TXT_SECONDARY, 1);
        const int fx = x + SVC_PAD, fw = SVC_W - 2 * SVC_PAD;
        char odo[16], ov[24];
        svc_fmt(svc_odo, odo, sizeof(odo));
        snprintf(ov, sizeof(ov), "%s km", odo);
        svc_field(fx, y + 44, 140, 40, "Litres", NULL);
        svc_field(fx + 148, y + 44, 140, 40, "Cost", NULL);
        svc_field(fx + 296, y + 44, 150, 40, "Odometer", ov);
        svc_button(fx + 454, y + 44, fw - 454, 40, "Add fill-up", 1, 0);
    }
    y += 100 + SVC_GAP + 4;

    y += svc_heading(y, "FILL-UPS", SVC_NFILLS, COL_BMW_SKY);
    const int rh = 58, lh = SVC_NFILLS * rh;
    if (svc_vis(y, lh)) {
        svc_card(x, y, SVC_W, lh);
        for (int i = 0; i < SVC_NFILLS; i++) {
            const SvcFill *f = &svc_fills[i];
            int ry = y + i * rh, rc = ry + rh / 2;
            if (!svc_vis(ry, rh)) continue;
            if (i) svc_hair(x + SVC_PAD, ry, SVC_W - 2 * SVC_PAD);
            draw_circle_f(x + SVC_PAD + 4, rc, 3.5f, i == 0 ? COL_BMW_ICE : COL_TXT_SECONDARY, 230);
            char l[16], m[16], meta[48], km[16];
            snprintf(l, sizeof(l), "%.1f L", f->litres);
            text_draw_c(FONT_TITLE_L, x + SVC_PAD + 18, ry + 10, l, COL_TXT_PRIMARY);
            int lx = x + SVC_PAD + 18 + text_w(FONT_TITLE_L, l);
            text_draw_c(FONT_TITLE_L, lx + 6, ry + 10, "\xC2\xB7", COL_TXT_SECONDARY);
            svc_fmt(f->cost, m, sizeof(m));
            svc_money(FONT_TITLE_L, lx + 18, ry + 10 + (int)lroundf(text_styles[FONT_TITLE_L].px * TEXT_ASCENT_EM), m, COL_TXT_PRIMARY, 1);
            svc_fmt(f->odo, km, sizeof(km));
            snprintf(meta, sizeof(meta), "%s km  \xC2\xB7  %s", km, f->date);
            text_draw_c(FONT_CAPTION, x + SVC_PAD + 18, ry + 34, meta, COL_TXT_SECONDARY);
            float k = svc_kmpl(i);
            if (k > 0.0f) {
                char v[16];
                snprintf(v, sizeof(v), "%.1f", k);
                info_value(FONT_HEADLINE, FONT_CAPTION, x + SVC_W - SVC_PAD - 92, rc + 7, v, "km/L", COL_TXT_PRIMARY, 1);
                float pk = svc_kmpl(i + 1);
                if (pk > 0.0f) {
                    char d[16];
                    snprintf(d, sizeof(d), "%+.1f", k - pk);
                    svc_text_r(FONT_LABEL, x + SVC_W - SVC_PAD, text_top(FONT_LABEL, rc), d, k >= pk ? COL_GREEN : SVC_OVER);
                }
            } else {
                svc_text_r(FONT_LABEL, x + SVC_W - SVC_PAD, text_top(FONT_LABEL, rc), "First fill", COL_TXT_SECONDARY);
            }
        }
    }
    y += lh + 10;
    return y - y0;
}

/* ===================================================================== history */

static int svc_draw_history(int y0) {
    int x = SVC_X0, y = y0;
    if (svc_vis(y, 68)) {
        svc_card(x, y, SVC_W, 68);
        draw_circle_f(x + 38, y + 34, 20, COL_BMW_SKY, 60);
        stroke_rounded(x + 18.0f, y + 14.0f, 40.0f, 40.0f, 20.0f, 1.0f, COL_BMW_ICE, 90);
        draw_icon(ICON_RS_LIST, x + 38, y + 34, COL_WHITE, 235);
        text_draw(FONT_TITLE_L, x + 72, y + 14, "Service logbook");
        text_draw_c(FONT_LABEL, x + 72, y + 38, "Workshop visits, bills and invoices", COL_TXT_SECONDARY);
        svc_chevron(x + SVC_W - 26, y + 34, 0, COL_TXT_PRIMARY, 220);
        svc_tap(x, y, SVC_W, 68);
    }
    y += 68 + SVC_GAP + 4;
    y += svc_heading(y, "MAINTENANCE HISTORY", 0, 0);

    /* Each item remembers the odometer it was last done at; the history is that, grouped by reading */
    long seen[SVC_NITEMS];
    int ns = 0;
    for (int i = 0; i < SVC_NITEMS; i++) {
        long o = svc_items[i].from_km;
        int dup = 0;
        for (int j = 0; j < ns; j++) dup |= seen[j] == o;
        if (o > 0 && !dup) seen[ns++] = o;
    }
    for (int a = 1; a < ns; a++)
        for (int b = a; b > 0 && seen[b] > seen[b - 1]; b--) { long t = seen[b]; seen[b] = seen[b - 1]; seen[b - 1] = t; }

    const int lx = x + 10;
    for (int g = 0; g < ns; g++) {
        int idx[SVC_NITEMS], n = 0;
        for (int i = 0; i < SVC_NITEMS; i++)
            if (svc_items[i].from_km == seen[g]) idx[n++] = i;
        const int rows = (n + 1) / 2, h = 58 + rows * 24 + 10;
        if (svc_vis(y, h + 12)) {
            if (g + 1 < ns) fill_rounded_pill(lx - 1, y + 28, 2, h + 12, 1, COL_WHITE, 34);
            svc_dot(lx, y + 28, g == 0 ? COL_BMW_ICE : COL_TXT_SECONDARY);
            const int cx = x + 30, cw = SVC_W - 30;
            svc_card(cx, y, cw, h);
            char km[16], c[24];
            svc_fmt(seen[g], km, sizeof(km));
            info_value(FONT_HEADLINE, FONT_CAPTION, cx + SVC_PAD, y + 34, km, "km", COL_TXT_PRIMARY, 1);
            snprintf(c, sizeof(c), "%d item%s", n, n == 1 ? "" : "s");
            svc_text_r(FONT_LABEL, cx + cw - SVC_PAD, text_top(FONT_LABEL, y + 27), c, COL_TXT_SECONDARY);
            svc_hair(cx + SVC_PAD, y + 48, cw - 2 * SVC_PAD);
            for (int k = 0; k < n; k++) {
                const SvcItem *it = &svc_items[idx[k]];
                int ix = cx + SVC_PAD + (k % 2) * ((cw - 2 * SVC_PAD) / 2), iy = y + 58 + (k / 2) * 24 + 10;
                draw_circle_f(ix + 3, iy, 2.5f, COL_BMW_ICE, 220);
                char s[64];
                snprintf(s, sizeof(s), "%s %s", it->label, svc_act_past[it->act]);
                text_draw_c(FONT_LABEL, ix + 14, text_top(FONT_LABEL, iy), s, COL_TEXT_2);
            }
        }
        y += h + 12;
    }
    return y - y0;
}

/* ===================================================================== screen */

static void svc_tabs(void) {
    int over = 0;
    for (int i = 0; i < SVC_NITEMS; i++) over += svc_wear(&svc_items[i]) == SW_OVER;
    const float tw = SVC_W / (float)SVC_TABS;
    svc_tab_pos += (svc_tab - svc_tab_pos) * 0.28f;
    if (fabsf(svc_tab - svc_tab_pos) < 0.002f) svc_tab_pos = (float)svc_tab;
    liquid_glass(SVC_X0, SVC_TAB_Y, SVC_W, SVC_TAB_H, SVC_TAB_H / 2, 0);
    int ix = SVC_X0 + (int)lroundf(svc_tab_pos * tw) + 3;
    glass_body(ix, SVC_TAB_Y + 3, (int)tw - 6, SVC_TAB_H - 6, (SVC_TAB_H - 6) / 2, COL_BMW_SKY, COL_BMW_DEEP, 205, COL_BMW_ICE, 235, 130, 0);
    const int cy = SVC_TAB_Y + SVC_TAB_H / 2;
    for (int i = 0; i < SVC_TABS; i++) {
        int sel = i == svc_tab, cx = SVC_X0 + (int)(tw * i + tw / 2);
        uint32_t c = sel ? COL_WHITE : COL_TXT_PRIMARY;
        int lw = text_w(FONT_BUTTON, svc_tab_name[i]), gx = cx - (lw + 26) / 2;
        switch (i) {
        case SVC_MAINT:   draw_icon(ICON_VEH_SHIELD, gx + 8, cy, c, 235); break;
        case SVC_REPAIRS: svc_wrench(gx + 8, cy, 0.68f, c, 235); break;
        case SVC_FUEL:    draw_icon(ICON_INFO_FUEL, gx + 8, cy, c, 235); break;
        default:          draw_icon(ICON_TAB_CLOCK, gx + 8, cy, c, 235); break;
        }
        text_draw_c(FONT_BUTTON, gx + 26, text_top(FONT_BUTTON, cy), svc_tab_name[i], c);
        if (i == SVC_MAINT && over) {
            char n[4];
            snprintf(n, sizeof(n), "%d", over);
            draw_circle_f(gx + 15, cy - 8, 6.5f, SVC_OVER, 255);
            text_center_c(FONT_CAPTION, gx + 15, text_top(FONT_CAPTION, cy - 8), n, COL_WHITE);
        }
        if (tap_box(SVC_X0 + (int)(tw * i), SVC_TAB_Y, (int)tw, SVC_TAB_H) && svc_tab != i) { svc_tab = i; svc_vel = 0.0f; }
    }
}

static void svc_scroll_update(void) {
    float *s = &svc_scroll[svc_tab];
    float max = (float)(svc_content_h[svc_tab] - (SVC_Y1 - SVC_Y0));
    if (max < 0.0f) max = 0.0f;
    int drag = touch_down && !touch_just_pressed && press_y0 >= SVC_Y0 && press_y0 < SVC_Y1 &&
               press_x0 >= SVC_X0 - 12 && press_x0 < SVC_X1 + 30;
    if (drag) {
        float dy = (float)(touch_y - prev_touch_y);
        *s -= dy;
        svc_vel = -dy;
    } else if (svc_vel != 0.0f) {
        *s += svc_vel;
        svc_vel *= 0.92f;
        if (fabsf(svc_vel) < 0.25f) svc_vel = 0.0f;
    }
    if (*s < 0.0f) { *s = 0.0f; svc_vel = 0.0f; }
    if (svc_content_h[svc_tab] && *s > max) { *s = max; svc_vel = 0.0f; }
}

static void svc_env_init(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *e = getenv("APACHEOS_VEH_PAGE"); /* macOS frame dumps: open a vehicle page / nested tab */
    if (e) veh_sel = atoi(e) % VP_COUNT;
    if ((e = getenv("APACHEOS_SVC_TAB"))) { svc_tab = atoi(e) % SVC_TABS; svc_tab_pos = (float)svc_tab; }
    if ((e = getenv("APACHEOS_SVC_SCROLL"))) svc_scroll[svc_tab] = (float)atof(e);
}

static void render_service(void) {
    /* odometer, right of the title */
    char odo[16];
    svc_fmt(svc_odo, odo, sizeof(odo));
    int ow = text_w(FONT_DISPLAY, odo) + 5 + text_w(FONT_SECONDARY, "km");
    info_value(FONT_DISPLAY, FONT_SECONDARY, 910 - ow, 90, odo, "km", COL_TXT_PRIMARY, 1);
    svc_text_r(FONT_CAPTION, 910, 98, "ON THE CLOCK", COL_TXT_SECONDARY);

    svc_tabs();
    svc_scroll_update();

    const int c0 = clip_y0, c1 = clip_y1;
    clip_y0 = SVC_Y0 * SS;
    clip_y1 = SVC_Y1 * SS;
    int y = SVC_Y0 + 2 - (int)lroundf(svc_scroll[svc_tab]), h;
    switch (svc_tab) {
    case SVC_MAINT:   h = svc_draw_maint(y); break;
    case SVC_REPAIRS: h = svc_draw_repairs(y); break;
    case SVC_FUEL:    h = svc_draw_fuel(y); break;
    default:          h = svc_draw_history(y); break;
    }
    clip_y0 = c0;
    clip_y1 = c1;
    svc_content_h[svc_tab] = h + 8;

    /* scroll indicator in the gutter right of the cards */
    const int vh = SVC_Y1 - SVC_Y0, ch = svc_content_h[svc_tab];
    if (ch > vh) {
        const int tx = SVC_X1 + 14, th = vh - 16;
        int thumb = th * vh / ch, off = (int)((th - thumb) * svc_scroll[svc_tab] / (float)(ch - vh));
        fill_rounded_pill(tx, SVC_Y0 + 8, 2, th, 1, COL_WHITE, 30);
        fill_rounded_pill(tx, SVC_Y0 + 8 + off, 2, thumb, 1, COL_WHITE, 150);
    }
}

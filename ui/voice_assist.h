/* ---- Voice assistant: the mic button at the right end of the dock starts the paired phone's
 * assistant (Siri / Google Assistant) over ApacheOS Link and opens a living light orb over the
 * blurred screen. Included from main.c (uses its canvas, text and Link helpers); the button's
 * geometry (VA_BTN_*) sits next to the dock in main.c. ----
 *
 *   idle button ──tap──▶ morph 400 ms (spring) ──▶ CONNECTING ─phone─▶ LISTENING ⇄ THINKING ⇄ RESPONDING
 *                                                      │ no phone / timeout          │ phone idle 1.5 s
 *                                                      ▼                             ▼
 *                                                    ERROR ──tap / 4 s──▶ reverse morph into the button
 */

#define VA_BREATH_MS     4000u   /* idle glow loop */
#define VA_BREATH_STEP   66u     /* idle glow repaint interval */
#define VA_PRESS_MS      150u    /* press ripple */
#define VA_MORPH_MS      400.0f
#define VA_SILENCE_MS    1500u   /* phone quiet this long: close */
#define VA_CONNECT_MS    8000u   /* no word from the phone: error */
#define VA_ERROR_MS      4000u   /* error card closes itself */
#define VA_ORB_CX        (W / 2)
#define VA_ORB_CY        312     /* lower centre, above the dock line */
#define VA_ORB_R         88.0f
#define VA_LABEL_CY      440
#define VA_WORDS_CY      480
#define VA_WORDS_MAX_W   720
#define VA_LABEL_TRACK   3.0f
#define VA_LABEL_A       179     /* 70 % white */
#define VA_WORDS_A       217
#define VA_WORD_FADE_MS  260.0f
#define VA_CELL          2       /* orb field resolution, logical px per sample */
#define VA_GRID_MAX      260
#define VA_DIM_KEEP      102     /* backdrop dims to 40 %: mix 60 % toward near-black */
#define VA_BLUR_RAD      6       /* x2 passes ~ 12 px blur */

#define VA_COL_BLUE      0xFF2F6BFF
#define VA_COL_CYAN      0xFF33D6FF
#define VA_COL_VIOLET    0xFF7A5CFF
#define VA_COL_RED       0xFFE5322D
#define VA_COL_BORDER    0xFF5B8CFF
#define VA_COL_GLASS_TOP 0xFF1B2338
#define VA_COL_GLASS_BOT 0xFF0B101C
#define VA_COL_DIM       0xFF04060B

enum { VA_CONNECTING, VA_LISTENING, VA_THINKING, VA_RESPONDING, VA_ERROR };

static int va_on = 0, va_closing = 0, va_state = VA_CONNECTING, va_phone_active = 0;
static uint64_t va_t0, va_close_t0, va_state_t0, va_quiet_ms, va_last_ms;
static uint32_t va_seq0;
static float va_m_close = 1.0f;             /* morph value when the close began */
static float va_lv = 0.0f, va_ph = 0.0f;    /* smoothed loudness, swirl phase */
static float va_p[8];                        /* eased state look, see va_look */
static uint32_t va_sharp[PW * PH], va_soft[PW * PH];
static float va_grid[VA_GRID_MAX * VA_GRID_MAX * 3];
static char va_text[160];
static uint64_t va_word_t0[40];
#ifdef __APPLE__
static int va_demo = -1;                     /* APACHEOS_VOICE: fake phone state for frame dumps */
#endif

/* ---------- Button ---------- */

static uint32_t va_bg[(2 * (VA_BTN_R + VA_BTN_PAD) * SS) * (2 * (VA_BTN_R + VA_BTN_PAD) * SS)];
static int va_btn_valid = 0;
static uint64_t va_btn_ms = 0;

static float va_breath(void) { return 0.5f - 0.5f * cosf((float)(frame_ms % VA_BREATH_MS) / (float)VA_BREATH_MS * 6.2831853f); }

static void va_box(int *x0, int *y0, int *x1, int *y1) {
    *x0 = VA_BTN_CX - VA_BTN_R - VA_BTN_PAD; *x1 = VA_BTN_CX + VA_BTN_R + VA_BTN_PAD;
    *y0 = VA_BTN_CY - VA_BTN_R - VA_BTN_PAD; *y1 = VA_BTN_CY + VA_BTN_R + VA_BTN_PAD;
    if (*x1 > W) *x1 = W;
    if (*y1 > H) *y1 = H;
}

/* Thin microphone (xm = 0) cross-fading into a close X (xm = 1), 1.5 px strokes with round caps */
static void va_glyph(float cx, float cy, float s, float xm, uint8_t a) {
    uint8_t am = (uint8_t)(a * (1.0f - xm)), ax = (uint8_t)(a * xm);
    if (am) {
        float y = cy + 0.75f * s;
        stroke_rounded(cx - 3.5f * s, y - 9.5f * s, 7.0f * s, 11.5f * s, 3.5f * s, 1.5f, COL_WHITE, am);
        draw_ring_arc(cx, y - 3.5f * s, 6.5f * s, 1.5f, 0.0f, 180.0f, COL_WHITE, am);
        draw_circle_f(cx - 6.5f * s, y - 3.5f * s, 0.75f, COL_WHITE, am);
        draw_circle_f(cx + 6.5f * s, y - 3.5f * s, 0.75f, COL_WHITE, am);
        draw_line_f(cx, y + 3.0f * s, cx, y + 6.5f * s, 1.5f, COL_WHITE, am);
        draw_line_f(cx - 3.5f * s, y + 6.5f * s, cx + 3.5f * s, y + 6.5f * s, 1.5f, COL_WHITE, am);
    }
    if (ax) {
        float d = 6.0f * s;
        draw_line_f(cx - d, cy - d, cx + d, cy + d, 1.5f, COL_WHITE, ax);
        draw_line_f(cx - d, cy + d, cx + d, cy - d, 1.5f, COL_WHITE, ax);
    }
}

/* Dark glass circle, 1 px translucent blue rim, soft inner glow, breathing outer glow */
static void va_button_draw(float s, float breath, float xm, uint8_t a) {
    float C_x = VA_BTN_CX * SS, C_y = VA_BTN_CY * SS, R = VA_BTN_R * s * SS, halo = R + (VA_BTN_PAD - 2) * SS;
    int x0 = (int)floorf(C_x - halo), x1 = (int)ceilf(C_x + halo), y0 = (int)floorf(C_y - halo), y1 = (int)ceilf(C_y + halo);
    if (x1 > cv_w) x1 = cv_w;
    if (y1 > cv_h) y1 = cv_h;
    float fa = a / 255.0f;
    for (int yy = y0; yy < y1; yy++) {
        float dy = (float)yy + 0.5f - C_y, ty = (dy + R) / (2.0f * R);
        uint32_t fill = lerp_col(VA_COL_GLASS_TOP, VA_COL_GLASS_BOT, ty < 0 ? 0 : ty > 1 ? 1 : ty);
        for (int xx = x0; xx < x1; xx++) {
            float dx = (float)xx + 0.5f - C_x, d = sqrtf(dx * dx + dy * dy);
            if (d >= halo) continue;
            if (d > R - 1.0f) {
                float g = 1.0f - (d - R) / (halo - R);
                if (g > 1.0f) g = 1.0f;
                if (g > 0.0f) blend_px(xx, yy, VA_COL_BLUE, (uint8_t)(g * g * g * (8.0f + 18.0f * breath) * fa));
            }
            float cov = R + 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blend_px(xx, yy, dither_px(xx, yy, fill), (uint8_t)(cov * 222.0f * fa));
            float e = (R - d) / (7.0f * SS);
            if (e < 1.0f) blend_px(xx, yy, VA_COL_BLUE, (uint8_t)(cov * (1.0f - e) * (1.0f - e) * (52.0f + 26.0f * breath) * fa));
            if (ty < 0.42f) blend_px(xx, yy, COL_WHITE, (uint8_t)(cov * (0.42f - ty) * (0.42f - ty) * 80.0f * fa));
            float rim = 0.5f * SS + 0.5f - fabsf(d - (R - 0.5f * SS));
            if (rim > 0.0f) blend_px(xx, yy, VA_COL_BORDER, (uint8_t)((rim > 1.0f ? 1.0f : rim) * 120.0f * fa));
        }
    }
    va_glyph((float)VA_BTN_CX, (float)VA_BTN_CY, s, xm, (uint8_t)(230 * fa));
}

static int va_btn_pressed(void) {
    float dx = (float)(press_x0 - VA_BTN_CX), dy = (float)(press_y0 - VA_BTN_CY);
    return touch_down && !press_moved && dx * dx + dy * dy <= (float)((VA_BTN_R + 4) * (VA_BTN_R + 4));
}

/* Paints the idle button over whatever is under it (the dock layer), keeping a clean copy for the breathing glow */
static void va_button_paint(void) {
    int x0, y0, x1, y1, bw;
    va_box(&x0, &y0, &x1, &y1);
    bw = (x1 - x0) * SS;
    for (int y = y0 * SS; y < y1 * SS; y++) memcpy(&va_bg[(y - y0 * SS) * bw], &cv[y * cv_w + x0 * SS], (size_t)bw * 4);
    va_button_draw(va_btn_pressed() ? 0.95f : 1.0f, va_breath(), 0.0f, 255);
    va_btn_valid = cv == backbuf;
    va_btn_ms = frame_ms;
}

/* Between full frames: repaint just the button so its glow keeps breathing */
static void va_button_tick(int blocked) {
    if (!va_btn_valid || blocked || ov[0].on || ov[0].dirty || touch_down || frame_ms - va_btn_ms < VA_BREATH_STEP) return;
    int x0, y0, x1, y1, bw;
    va_box(&x0, &y0, &x1, &y1);
    bw = (x1 - x0) * SS;
    for (int y = y0 * SS; y < y1 * SS; y++) memcpy(&backbuf[y * PW + x0 * SS], &va_bg[(y - y0 * SS) * bw], (size_t)bw * 4);
    va_button_draw(1.0f, va_breath(), 0.0f, 255);
    va_btn_ms = frame_ms;
    present_fb_region(x0, y0, x1, y1);
}

static void va_open(void);
static void va_button_hits(void) {
    if (tap_box(VA_BTN_CX - VA_BTN_R - 4, VA_BTN_CY - VA_BTN_R - 4, 2 * VA_BTN_R + 8, 2 * VA_BTN_R + 8)) va_open();
}

/* ---------- Overlay ---------- */

static void va_dim_rows(int i0, int i1, void *ctx) {
    (void)ctx;
    for (int i = i0 * PW; i < i1 * PW; i++) va_soft[i] = mix_px(va_soft[i], VA_COL_DIM, 255 - VA_DIM_KEEP);
}

static void va_set_state(int s) {
    if (s == va_state) return;
    va_state = s;
    va_state_t0 = frame_ms;
}

static void va_open(void) {
    memcpy(va_sharp, backbuf, sizeof(va_sharp));
    memcpy(va_soft, backbuf, sizeof(va_soft));
    for (int k = 0; k < 2; k++) blur_pass_buf(va_soft, 0, 0, PW, PH, VA_BLUR_RAD * SS);
    par_for(PH, va_dim_rows, NULL);
    va_on = 1;
    va_closing = 0;
    va_t0 = va_last_ms = frame_ms;
    va_quiet_ms = 0;
    va_phone_active = 0;
    va_lv = 0.0f;
    va_text[0] = 0;
    va_state = -1;
    for (int i = 0; i < 8; i++) va_p[i] = 0.0f;
    va_seq0 = link_up() ? link_shm->assist_seq : 0;
#ifdef __APPLE__
    if (va_demo >= 0) { va_set_state(VA_CONNECTING); return; }
#endif
    if (link_up()) {
        va_set_state(VA_CONNECTING);
        link_cmd("assist start");
    } else {
        va_set_state(VA_ERROR);
        va_state_t0 = frame_ms + (uint64_t)VA_MORPH_MS; /* shake once the orb has landed */
    }
}

static float va_spring(float p) { return p >= 1.0f ? 1.0f : 1.0f - expf(-6.5f * p) * cosf(8.5f * p); }

static void va_close(void) {
    if (va_closing) return;
    float pin = (float)(frame_ms - va_t0) / VA_MORPH_MS;
    va_m_close = va_spring(pin > 1.0f ? 1.0f : pin);
    va_closing = 1;
    va_close_t0 = frame_ms;
    if (link_up() && va_state != VA_ERROR) link_cmd("assist stop");
}

static void va_abort(void) {
    if (!va_on) return;
    if (link_up() && va_state != VA_ERROR) link_cmd("assist stop");
    va_on = 0;
    force_full = 1;
}

/* Words that are new since the last transcript fade in */
static void va_take_text(const char *s) {
    if (!strcmp(s, va_text)) return;
    const char *a = va_text, *b = s;
    int w = 0, same = 1;
    while (*b && w < 40) {
        while (*b == ' ') b++;
        while (*a == ' ') a++;
        const char *be = b, *ae = a;
        while (*be && *be != ' ') be++;
        while (*ae && *ae != ' ') ae++;
        if (be == b) break;
        if (!same || be - b != ae - a || strncmp(a, b, (size_t)(be - b))) same = 0;
        if (!same) va_word_t0[w] = frame_ms;
        w++;
        a = ae;
        b = be;
    }
    snprintf(va_text, sizeof(va_text), "%s", s);
}

/* Follows the phone: its state, loudness and transcript; closes after the phone has gone quiet */
static void va_sync(float dt) {
    int lv_known = 0;
    float lv_target = 0.0f;
    if (va_state != VA_ERROR) {
#ifdef __APPLE__
        if (va_demo >= 0) {
            va_set_state(va_demo);
            va_phone_active = 1;
            if (va_demo == VA_LISTENING) {
                float t = (float)(frame_ms - va_t0) / 1000.0f;
                lv_known = 1;
                lv_target = fmaxf(0.0f, 0.55f + 0.45f * sinf(t * 7.3f) * sinf(t * 2.1f + 0.6f));
                if (t > 0.9f) va_take_text(t > 2.2f ? "Navigate to the nearest fuel station" : t > 1.5f ? "Navigate to the" : "Navigate");
            }
        } else
#endif
        if (!link_up()) {
            va_set_state(VA_ERROR);
        } else if (link_shm->assist_seq != va_seq0) {
            int ps = link_shm->assist_state;
            if (ps == LINK_ASSIST_LISTENING) va_set_state(VA_LISTENING);
            else if (ps == LINK_ASSIST_THINKING) va_set_state(VA_THINKING);
            else if (ps == LINK_ASSIST_RESPONDING) va_set_state(VA_RESPONDING);
            else if (ps == LINK_ASSIST_ERROR) va_set_state(VA_ERROR);
            if (ps != LINK_ASSIST_IDLE && ps != LINK_ASSIST_ERROR) { va_phone_active = 1; va_quiet_ms = 0; }
            else if (ps == LINK_ASSIST_IDLE && va_phone_active && !va_quiet_ms) va_quiet_ms = frame_ms;
            if (link_shm->assist_level >= 0) { lv_known = 1; lv_target = link_shm->assist_level / 100.0f; }
            char tx[sizeof(va_text)];
            LINK_TEXT(link_shm->assist_text, tx);
            va_take_text(tx);
        } else if (va_state == VA_CONNECTING && frame_ms - va_t0 > VA_CONNECT_MS) {
            va_set_state(VA_ERROR);
        }
    }
    if (!va_closing) {
        if (va_quiet_ms && frame_ms - va_quiet_ms >= VA_SILENCE_MS) va_close();
        if (va_state == VA_ERROR && frame_ms > va_state_t0 && frame_ms - va_state_t0 >= VA_ERROR_MS) va_close();
    }
    /* The phone sends no level when it can't measure one: a calm, slow swirl then */
    if (!lv_known) {
        float t = (float)(frame_ms - va_t0) / 1000.0f;
        lv_target = va_state == VA_LISTENING ? 0.14f + 0.06f * sinf(t * 0.9f)
                  : va_state == VA_RESPONDING ? 0.30f + 0.18f * fabsf(sinf(t * 3.1f) * sinf(t * 1.3f + 0.4f)) : 0.1f;
    }
    va_lv += (lv_target - va_lv) * (1.0f - expf(-dt * 14.0f));

    /* Look per state: radius, blobs, connect ring, spin, grey, sonar, reply waves, shimmer */
    static const float look[5][8] = {
        /* CONNECTING */ {0.80f, 0.00f, 1.0f, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f},
        /* LISTENING  */ {1.00f, 1.00f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f},
        /* THINKING   */ {0.70f, 0.95f, 0.0f, 3.2f, 0.0f, 0.0f, 0.0f, 1.0f},
        /* RESPONDING */ {0.94f, 0.95f, 0.0f, 1.2f, 0.0f, 0.5f, 1.0f, 0.0f},
        /* ERROR      */ {0.78f, 0.45f, 0.0f, 0.3f, 1.0f, 0.0f, 0.0f, 0.0f},
    };
    const float *L = look[va_state < 0 ? 0 : va_state];
    float k = 1.0f - expf(-dt * 7.0f);
    if (va_p[0] == 0.0f) k = 1.0f;
    for (int i = 0; i < 8; i++) va_p[i] += (L[i] - va_p[i]) * k;
    va_ph += dt * (0.35f + 0.9f * va_lv) * va_p[3];
}

/* ---- The orb: a low-res light field (layered gradient blobs inside a feathered, rippling edge),
 * expanded bilinearly and added onto the dimmed backdrop ---- */
typedef struct {
    float cx, cy, R, t, E, fade;
    float bx[5], by[5], bs[5];
    int gx0, gy0, gw, gh;
} va_orb_t;

static const float va_blob_rgb[5][3] = {
    {0.184f, 0.420f, 1.000f}, /* electric blue */
    {0.200f, 0.839f, 1.000f}, /* cyan */
    {0.478f, 0.361f, 1.000f}, /* violet */
    {0.898f, 0.196f, 0.176f}, /* a hint of warm red */
    {0.184f, 0.420f, 1.000f},
};
static const float va_blob_w[5] = {0.90f, 0.70f, 0.80f, 0.45f, 0.50f};

static inline float va_aces(float x) { return x * (2.51f * x + 0.03f) / (x * (2.43f * x + 0.59f) + 0.14f); }

static void va_orb_rows(int j0, int j1, void *ctx) {
    const va_orb_t *o = (const va_orb_t *)ctx;
    const float E = o->E, t = o->t, blob = va_p[1], ring = va_p[2], grey = va_p[4], wave = va_p[6], shim = va_p[7];
    const float edge = 1.0f - 0.75f * shim; /* the thinking orb condenses into a smooth round */
    const float ring_r = 0.80f * (1.0f + 0.05f * sinf(t * 2.2f)), ring_a = ring * (0.65f + 0.35f * sinf(t * 2.2f));
    for (int j = j0; j < j1; j++) {
        float uy = ((float)(o->gy0 + j * VA_CELL) - o->cy) / o->R;
        float *row = &va_grid[(size_t)j * o->gw * 3];
        for (int i = 0; i < o->gw; i++) {
            float ux = ((float)(o->gx0 + i * VA_CELL) - o->cx) / o->R;
            float r2 = ux * ux + uy * uy, r = sqrtf(r2);
            float *px = &row[i * 3];
            if (r > 2.2f) { px[0] = px[1] = px[2] = 0.0f; continue; }
            float th = atan2f(uy, ux);
            float b = 1.0f + edge * ((0.035f + 0.05f * E) * sinf(3.0f * th + 1.1f * t + va_ph)
                                  + (0.020f + 0.04f * E) * sinf(5.0f * th - 1.7f * t + 2.0f)
                                  + 0.040f * E * sinf(8.0f * th + 3.3f * t - 2.0f * va_ph));
            float in = (b + 0.34f - r) / 0.86f; /* feathered edge: 1 inside, 0 past b + 0.34 */
            in = in < 0.0f ? 0.0f : in > 1.0f ? 1.0f : in * in * (3.0f - 2.0f * in);
            float cr = 0.0f, cg = 0.0f, cb = 0.0f;
            if (blob > 0.01f && in > 0.0f) {
                for (int k = 0; k < 5; k++) {
                    float dx = ux - o->bx[k], dy = uy - o->by[k], f = 1.0f - (dx * dx + dy * dy) / (o->bs[k] * o->bs[k]);
                    if (f <= 0.0f) continue;
                    f *= f * va_blob_w[k];
                    cr += va_blob_rgb[k][0] * f; cg += va_blob_rgb[k][1] * f; cb += va_blob_rgb[k][2] * f;
                }
                cr += 0.05f; cg += 0.11f; cb += 0.26f; /* deep blue body */
                float core = 1.0f - r / 0.55f;
                if (core > 0.0f) { core *= core * (0.10f + 0.16f * E); cr += 0.75f * core; cg += 0.90f * core; cb += core; }
                float st = 0.62f * sinf(5.0f * th + 7.0f * r - 3.2f * t * (0.6f + E) - va_ph) +
                           0.38f * sinf(3.0f * th - 4.0f * r + 2.1f * t + 1.7f);
                if (st > 0.0f && r > 0.22f) { st *= st; st *= st * st * E * 0.75f; cr += 0.55f * st; cg += 0.90f * st; cb += st; }
                float rip = 1.0f + 0.22f * E * sinf(11.0f * r - 7.0f * t);
                if (wave > 0.01f) {
                    float w = sinf(16.0f * r - 9.0f * t);
                    if (w > 0.0f) { w *= w; w = w * w * wave * (0.14f + 0.36f * E) * r; cr += 0.3f * w; cg += 0.7f * w; cb += w; }
                }
                if (shim > 0.01f) {
                    float band = 0.5f + 0.5f * sinf(2.0f * th - 5.0f * t), s = 0.38f * shim;
                    cr += (0.478f * band + 0.2f * (1.0f - band)) * s;
                    cg += (0.361f * band + 0.839f * (1.0f - band)) * s;
                    cb += s;
                }
                float m = in * blob * rip * 0.85f;
                cr *= m; cg *= m; cb *= m;
            }
            float h = 1.0f - r / (b * 2.1f);
            if (h > 0.0f) { h = h * h * h * (0.32f + 0.25f * E) * (0.35f + 0.65f * blob); cr += 0.184f * h; cg += 0.42f * h; cb += h; }
            if (ring > 0.01f) {
                float rr = fabsf(r - ring_r), g1 = 1.0f - rr / 0.06f, g2 = 1.0f - rr / 0.42f;
                float v = (g1 > 0.0f ? g1 * g1 * 0.95f : 0.0f) + (g2 > 0.0f ? g2 * g2 * 0.18f : 0.0f);
                v *= ring_a;
                cr += 0.42f * v; cg += 0.64f * v; cb += v;
            }
            if (grey > 0.01f) {
                float lum = 0.3f * cr + 0.59f * cg + 0.11f * cb;
                cr += (lum * 0.70f - cr) * grey; cg += (lum * 0.82f - cg) * grey; cb += (lum * 1.05f - cb) * grey;
            }
            px[0] = va_aces(cr) * o->fade; px[1] = va_aces(cg) * o->fade; px[2] = va_aces(cb) * o->fade;
        }
    }
}

typedef struct { const va_orb_t *o; int X0, Y0, X1, Y1; float cs; } va_up_t;
static void va_up_rows(int y0, int y1, void *ctx) {
    const va_up_t *u = (const va_up_t *)ctx;
    const int gw = u->o->gw;
    for (int yy = u->Y0 + y0; yy < u->Y0 + y1; yy++) {
        float fy = (float)(yy - u->Y0) / u->cs;
        int j = (int)fy;
        float wy = fy - (float)j;
        const float *r0 = &va_grid[(size_t)j * gw * 3], *r1 = &va_grid[(size_t)(j + 1) * gw * 3];
        uint32_t *dst = &backbuf[yy * PW];
        for (int xx = u->X0; xx < u->X1; xx++) {
            float fx = (float)(xx - u->X0) / u->cs;
            int i = (int)fx;
            float wx = fx - (float)i;
            const float *a = &r0[i * 3], *b = &r0[i * 3 + 3], *c = &r1[i * 3], *d = &r1[i * 3 + 3];
            float w00 = (1 - wx) * (1 - wy), w10 = wx * (1 - wy), w01 = (1 - wx) * wy, w11 = wx * wy;
            float vr = a[0] * w00 + b[0] * w10 + c[0] * w01 + d[0] * w11;
            float vg = a[1] * w00 + b[1] * w10 + c[1] * w01 + d[1] * w11;
            float vb = a[2] * w00 + b[2] * w10 + c[2] * w01 + d[2] * w11;
            if (vr + vg + vb < 0.004f) continue;
            uint32_t p = dst[xx];
            int dith = bayer4[yy & 3][xx & 3];
            int pr = (int)((p >> 16) & 255) + (int)(vr * 255.0f + dith * 0.06f);
            int pg = (int)((p >> 8) & 255) + (int)(vg * 255.0f + dith * 0.06f);
            int pb = (int)(p & 255) + (int)(vb * 255.0f + dith * 0.06f);
            dst[xx] = 0xFF000000u | ((uint32_t)(pr > 255 ? 255 : pr) << 16) | ((uint32_t)(pg > 255 ? 255 : pg) << 8) | (uint32_t)(pb > 255 ? 255 : pb);
        }
    }
}

static void va_draw_orb(float cx, float cy, float R, float fade) {
    va_orb_t o;
    float t = (float)(frame_ms - va_t0) / 1000.0f;
    o.cx = cx; o.cy = cy; o.R = R; o.t = t; o.fade = fade;
    o.E = va_p[1] * (0.18f + 0.82f * va_lv);
    for (int k = 0; k < 5; k++) {
        float a = va_ph * (0.9f + 0.37f * k) + k * 1.2566f, sp = 0.36f + 0.10f * (k & 1) + 0.12f * o.E;
        o.bx[k] = sp * cosf(a) * (k == 3 ? 0.8f : 1.0f);
        o.by[k] = sp * sinf(a * 1.17f + 0.6f * k) * 0.9f;
        o.bs[k] = (k == 3 ? 0.42f : 0.62f + 0.08f * k) * (1.0f + 0.12f * o.E);
    }
    o.bx[4] = 0.0f; o.by[4] = 0.0f; o.bs[4] = 0.95f;
    float half = R * 2.2f;
    int gx0 = (int)(cx - half), gy0 = (int)(cy - half);
    int gw = (int)(2.0f * half) / VA_CELL + 2, gh = gw;
    if (gw > VA_GRID_MAX) gw = gh = VA_GRID_MAX;
    /* keep the expanded area on screen */
    while (gx0 < 0) { gx0 += VA_CELL; gw--; }
    while (gy0 < 0) { gy0 += VA_CELL; gh--; }
    while (gx0 + (gw - 1) * VA_CELL > W) gw--;
    while (gy0 + (gh - 1) * VA_CELL > H) gh--;
    if (gw < 2 || gh < 2) return;
    o.gx0 = gx0; o.gy0 = gy0; o.gw = gw; o.gh = gh;
    par_for(gh, va_orb_rows, &o);
    va_up_t u = {&o, gx0 * SS, gy0 * SS, (gx0 + (gw - 1) * VA_CELL) * SS, (gy0 + (gh - 1) * VA_CELL) * SS, (float)(VA_CELL * SS)};
    par_for(u.Y1 - u.Y0, va_up_rows, &u);
}

/* Thin ring touching only its own pixels (row spans), logical units */
static void va_ring(float cx, float cy, float r, float t, uint32_t col, float a) {
    if (a < 1.0f) return;
    cx *= SS; cy *= SS; r *= SS; t *= SS;
    float ro = r + t * 0.5f + 1.0f, ri = r - t * 0.5f - 1.0f;
    int y0 = (int)floorf(cy - ro), y1 = (int)ceilf(cy + ro);
    if (y0 < 0) y0 = 0;
    if (y1 > cv_h) y1 = cv_h;
    for (int yy = y0; yy < y1; yy++) {
        float dy = (float)yy + 0.5f - cy, xo2 = ro * ro - dy * dy, xi2 = ri * ri - dy * dy;
        if (xo2 <= 0.0f) continue;
        float xo = sqrtf(xo2), xi = xi2 > 0.0f ? sqrtf(xi2) : 0.0f;
        for (int side = -1; side <= 1; side += 2) {
            int xa = (int)floorf(side < 0 ? cx - xo : cx + xi), xb = (int)ceilf(side < 0 ? cx - xi : cx + xo);
            for (int xx = xa; xx <= xb; xx++) {
                float dx = (float)xx + 0.5f - cx, d = sqrtf(dx * dx + dy * dy);
                float cov = t * 0.5f + 0.5f - fabsf(d - r);
                if (cov <= 0.0f) continue;
                blend_px(xx, yy, col, (uint8_t)((cov > 1.0f ? 1.0f : cov) * a));
            }
        }
    }
}

static inline float va_hash(int k, int salt) {
    uint32_t h = (uint32_t)k * 2654435761u ^ (uint32_t)salt * 2246822519u;
    h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
    return (float)(h & 0xFFFF) / 65535.0f;
}

static void va_draw_sonar_and_dust(float cx, float cy, float R, float fade) {
    float t = (float)(frame_ms - va_t0) / 1000.0f, s = va_p[5];
    float E = 0.18f + 0.82f * va_lv;
    if (s > 0.01f) {
        for (int k = 0; k < 3; k++) {
            float ph = fmodf(t / 2.6f + k / 3.0f, 1.0f);
            float a = (1.0f - ph) * (1.0f - ph) * ph * 4.0f * (34.0f + 46.0f * E) * s * fade;
            va_ring(cx, cy, R * (1.08f + 1.15f * ph), 1.0f, VA_COL_CYAN, a);
        }
    }
    float dust = (0.4f * va_p[1] + 0.6f * s) * fade;
    if (dust < 0.02f) return;
    for (int k = 0; k < 26; k++) {
        float life = fmodf(t * (0.07f + 0.07f * va_hash(k, 1)) + va_hash(k, 2), 1.0f);
        float x = cx + R * ((va_hash(k, 3) * 2.0f - 1.0f) * 1.5f + 0.08f * sinf(t * 0.9f + (float)k));
        float y = cy + R * (0.9f - 2.5f * life);
        float a = sinf(life * 3.14159f) * (40.0f + 50.0f * E) * dust;
        draw_circle_f(x, y, 0.7f + 0.8f * va_hash(k, 4), (k & 1) ? VA_COL_CYAN : COL_WHITE, (uint8_t)(a > 255.0f ? 255.0f : a));
    }
}

static void va_draw_text(float fade, float shake) {
    static const char *labels[5] = {"Connecting to phone\xE2\x80\xA6", "Listening\xE2\x80\xA6", "Thinking\xE2\x80\xA6",
                                    "Responding\xE2\x80\xA6", "Connect your phone via ApacheOS Link"};
    const char *s = labels[va_state < 0 ? 0 : va_state];
    float in = (float)(frame_ms - va_state_t0) / 250.0f;
    if (frame_ms < va_state_t0) in = 0.0f;
    in = in < 0.0f ? 0.0f : in > 1.0f ? 1.0f : in;
    float w = text_wf_tracked(FONT_VA_LABEL, s, VA_LABEL_TRACK);
    splash_text(FONT_VA_LABEL, VA_ORB_CX - w * 0.5f + shake, (float)VA_LABEL_CY, s, COL_WHITE, (int)(VA_LABEL_A * fade * (0.35f + 0.65f * in)), VA_LABEL_TRACK, -1.0f);
    if (!va_text[0] || va_state == VA_ERROR) return;

    /* live transcript: the newest words that fit, each fading in as it arrives */
    const char *ws[40];
    int wl[40], n = 0;
    for (const char *p = va_text; *p && n < 40;) {
        while (*p == ' ') p++;
        const char *e = p;
        while (*e && *e != ' ') e++;
        if (e == p) break;
        ws[n] = p; wl[n] = (int)(e - p); n++;
        p = e;
    }
    float sp = text_wf(FONT_VA_WORDS, " ") + 2.0f, ww[40], total = 0.0f;
    int first = n;
    char buf[64];
    for (int i = n - 1; i >= 0; i--) {
        snprintf(buf, sizeof(buf), "%.*s", wl[i] < 63 ? wl[i] : 63, ws[i]);
        ww[i] = text_wf(FONT_VA_WORDS, buf);
        if (total + ww[i] + (first < n ? sp : 0.0f) > VA_WORDS_MAX_W) break;
        total += ww[i] + (first < n ? sp : 0.0f);
        first = i;
    }
    float x = VA_ORB_CX - total * 0.5f;
    for (int i = first; i < n; i++) {
        snprintf(buf, sizeof(buf), "%.*s", wl[i] < 63 ? wl[i] : 63, ws[i]);
        float a = (float)(frame_ms - va_word_t0[i]) / VA_WORD_FADE_MS;
        a = a < 0.0f ? 0.0f : a > 1.0f ? 1.0f : a;
        splash_text(FONT_VA_WORDS, x, (float)VA_WORDS_CY - 6.0f * (1.0f - a), buf, COL_WHITE, (int)(VA_WORDS_A * fade * a), 0.0f, -1.0f);
        x += ww[i] + sp;
    }
}

typedef struct { float k; } va_mix_t;
static void va_mix_rows(int i0, int i1, void *ctx) {
    uint32_t a = (uint32_t)(((const va_mix_t *)ctx)->k * 256.0f);
    for (int i = i0 * PW; i < i1 * PW; i++) backbuf[i] = mix_px(va_sharp[i], va_soft[i], a > 255 ? 255 : a) | 0xFF000000u;
}

/* One overlay frame; owns the screen while va_on */
static void va_frame(void) {
    float dt = (float)(frame_ms - va_last_ms) / 1000.0f;
    if (dt > 0.1f) dt = 0.1f;
    va_last_ms = frame_ms;
    if (call_screen_on()) { va_abort(); return; }
    va_sync(dt);

    float pin = (float)(frame_ms - va_t0) / VA_MORPH_MS;
    pin = pin > 1.0f ? 1.0f : pin;
    float m = va_spring(pin), pos = 1.0f - (1.0f - pin) * (1.0f - pin) * (1.0f - pin), bg = ease_out_quart(pin);
    if (va_closing) {
        float pc = (float)(frame_ms - va_close_t0) / VA_MORPH_MS;
        if (pc >= 1.0f) { va_on = 0; force_full = 1; return; }
        float e = 1.0f - pc * pc * (3.0f - 2.0f * pc);
        m = va_m_close * e; pos *= e; bg *= e;
    }

    /* backdrop: sharp screen easing into the blurred, dimmed copy */
    int settled = bg >= 1.0f;
    if (settled) memcpy(backbuf, va_soft, sizeof(backbuf));
    else { va_mix_t mx = {bg}; par_for(PH, va_mix_rows, &mx); }

    float shake = 0.0f;
    if (va_state == VA_ERROR && frame_ms >= va_state_t0) {
        float k = (float)(frame_ms - va_state_t0) / 450.0f;
        if (k < 1.0f) shake = sinf(k * 6.2831853f * 3.5f) * 7.0f * (1.0f - k) * (1.0f - k);
    }
    float cx = VA_BTN_CX + (VA_ORB_CX - VA_BTN_CX) * pos + shake, cy = VA_BTN_CY + (VA_ORB_CY - VA_BTN_CY) * pos;
    float R = VA_BTN_R + (VA_ORB_R * va_p[0] * (1.0f + 0.10f * va_lv * va_p[1]) - VA_BTN_R) * m;
    float fade = pos < 0.0f ? 0.0f : pos;
    va_draw_sonar_and_dust(cx, cy, R, fade * fade);
    va_draw_orb(cx, cy, R, 0.25f + 0.75f * fade);
    va_draw_text(fade * fade, shake);

    /* the mic button stays put as the close control; a blue ripple marks the press that opened it */
    float press = (float)(frame_ms - va_t0) / (float)VA_PRESS_MS;
    if (!va_closing && press < 1.0f) {
        float e = ease_out_quart(press);
        va_ring((float)VA_BTN_CX, (float)VA_BTN_CY, VA_BTN_R + 16.0f * e, 2.0f, VA_COL_BLUE, 150.0f * (1.0f - press));
    }
    va_button_draw(va_btn_pressed() ? 0.95f : press < 1.0f && !va_closing ? 0.95f + 0.05f * press : 1.0f, 0.5f, pos, 255);

    if (!va_closing && touch_released) {
        float bx = (float)(press_x0 - VA_BTN_CX), by = (float)(press_y0 - VA_BTN_CY);
        float ox = (float)press_x0 - cx, oy = (float)press_y0 - cy, rr = R * 1.25f;
        if (bx * bx + by * by <= (float)((VA_BTN_R + 4) * (VA_BTN_R + 4)) || ox * ox + oy * oy > rr * rr) va_close();
    }
    touch_just_pressed = 0;
    touch_released = 0;
    present_fb();
}

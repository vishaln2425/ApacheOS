/*
 * Procedural Apache RTR 160 4V, built from published dimensions (metres; x forward, y up, z to the
 * rider's right). Included by car3d.c, which owns the vertex buffer, tri()/quad() and the shaders.
 * Spec basis: wheelbase 1357, length ~2050, height ~1105, seat ~800, ground clearance ~180,
 * 90/90-17 front and 130/70-17 rear tyres.
 */

enum {
    M_MATTE = 7, M_ALU = 8, M_CHROME = 9, M_DISC = 10, M_LED = 11, M_TAILL = 12, M_AMBER = 13,
    M_SEAT = 14, M_BFLOOR = 15, M_SCREEN = 17, M_STEEL = 18
};

typedef struct { float x, y, z; } V3;

static V3 V(float x, float y, float z) { V3 r = {x, y, z}; return r; }
static V3 vadd(V3 a, V3 b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }
static V3 vsub(V3 a, V3 b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 vmul(V3 a, float s) { return V(a.x * s, a.y * s, a.z * s); }
static float vdot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 vcross(V3 a, V3 b) { return V(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static float vlen(V3 a) { return sqrtf(vdot(a, a)); }
static V3 vnorm(V3 a)
{
    float l = vlen(a);
    return l > 1e-12f ? vmul(a, 1.0f / l) : V(0, 1, 0);
}
static V3 vlerp(V3 a, V3 b, float t) { return vadd(a, vmul(vsub(b, a), t)); }

static Vtx bv(V3 p, V3 n, float m, float u, float v)
{
    Vtx r;
    r.p[0] = p.x; r.p[1] = p.y; r.p[2] = p.z;
    r.n[0] = n.x; r.n[1] = n.y; r.n[2] = n.z;
    r.m = m; r.uv[0] = u; r.uv[1] = v;
    return r;
}

static void bquad(V3 a, V3 b, V3 c, V3 d, V3 na, V3 nb, V3 nc, V3 nd, float m)
{
    quad(bv(a, na, m, 0, 0), bv(b, nb, m, 0, 0), bv(c, nc, m, 0, 0), bv(d, nd, m, 0, 0), m);
}

/* ------------------------------------------------------------ primitives */

/* Flat plate: a planar star-shaped outline extruded by t along N (centred on the outline). */
static void plate(const V3 *pts, int n, V3 N, float t, float m)
{
    V3 c = V(0, 0, 0);
    for (int i = 0; i < n; i++) c = vadd(c, pts[i]);
    c = vmul(c, 1.0f / n);
    V3 h = vmul(N, t * 0.5f), nN = vmul(N, -1);
    V3 ct = vadd(c, h), cb = vsub(c, h);
    for (int i = 0; i < n; i++) {
        V3 a = pts[i], b = pts[(i + 1) % n];
        tri(bv(ct, N, m, 0, 0), bv(vadd(a, h), N, m, 0, 0), bv(vadd(b, h), N, m, 0, 0));
        tri(bv(cb, nN, m, 0, 0), bv(vsub(a, h), nN, m, 0, 0), bv(vsub(b, h), nN, m, 0, 0));
        V3 en = vnorm(vcross(vsub(b, a), N));
        if (vdot(en, vsub(vmul(vadd(a, b), 0.5f), c)) < 0) en = vmul(en, -1);
        bquad(vadd(a, h), vadd(b, h), vsub(b, h), vsub(a, h), en, en, en, en, m);
    }
}

/* Plate from an outline given in the side (x, y) plane, placed at lateral offset z. */
static void side_plate(const float (*xy)[2], int n, float z, float t, float m)
{
    V3 p[32];
    for (int i = 0; i < n && i < 32; i++) p[i] = V(xy[i][0], xy[i][1], z);
    plate(p, n, V(0, 0, z >= 0 ? 1.0f : -1.0f), t, m);
}

typedef struct { float r, a, m; } PP;

/* Surface of revolution of profile (r, a) about axis A through C; U marks angle 0. Profiles run so
 * that the outside is on the right of the direction of travel in (r, a); repeat a point for a crease. */
static void lathe(V3 C, V3 A, V3 U, const PP *pr, int np, int nseg, float t0, float t1, float uvR)
{
    V3 W = vcross(A, U);
    V3 pn[64];
    for (int k = 0; k < np; k++) {
        float nr = 0, na = 0;
        for (int d = -1; d <= 0; d++) {
            int a = k + d, b = k + d + 1;
            if (a < 0 || b >= np) continue;
            float dr = pr[b].r - pr[a].r, da = pr[b].a - pr[a].a, l = sqrtf(dr * dr + da * da);
            if (l < 1e-7f) continue;
            nr += da / l; na += -dr / l;
        }
        float l = sqrtf(nr * nr + na * na);
        pn[k] = l > 0 ? V(nr / l, na / l, 0) : V(1, 0, 0);
    }
    for (int k = 0; k < np - 1; k++) {
        float m = pr[k + 1].m;
        for (int s = 0; s < nseg; s++) {
            Vtx q[4];
            int kk[4] = {k, k + 1, k + 1, k}, ss[4] = {s, s, s + 1, s + 1};
            for (int i = 0; i < 4; i++) {
                float th = t0 + (t1 - t0) * ss[i] / nseg, cs = cosf(th), sn = sinf(th);
                V3 dir = vadd(vmul(U, cs), vmul(W, sn));
                const PP *p = &pr[kk[i]];
                V3 pos = vadd(C, vadd(vmul(A, p->a), vmul(dir, p->r)));
                V3 nrm = vadd(vmul(A, pn[kk[i]].y), vmul(dir, pn[kk[i]].x));
                q[i] = bv(pos, nrm, m, p->r * cs / uvR, p->r * sn / uvR);
            }
            quad(q[0], q[1], q[2], q[3], m);
        }
    }
    if (t1 - t0 < 6.2831f) {
        for (int e = 0; e < 2; e++) {
            float th = e ? t1 : t0, cs = cosf(th), sn = sinf(th);
            V3 dir = vadd(vmul(U, cs), vmul(W, sn));
            V3 tg = vadd(vmul(U, -sn), vmul(W, cs));
            V3 nrm = e ? tg : vmul(tg, -1);
            float cr = 0, ca = 0;
            for (int k = 0; k < np; k++) { cr += pr[k].r; ca += pr[k].a; }
            V3 cc = vadd(C, vadd(vmul(A, ca / np), vmul(dir, cr / np)));
            for (int k = 0; k < np; k++) {
                const PP *a = &pr[k], *b = &pr[(k + 1) % np];
                V3 pa = vadd(C, vadd(vmul(A, a->a), vmul(dir, a->r)));
                V3 pb = vadd(C, vadd(vmul(A, b->a), vmul(dir, b->r)));
                tri(bv(cc, nrm, pr[1].m, 0, 0), bv(pa, nrm, pr[1].m, 0, 0), bv(pb, nrm, pr[1].m, 0, 0));
            }
        }
    }
}

/* Closed cylinder-ish part along axis A: profile of (radius, axial) pairs from back to front. */
static void lathe_closed(V3 C, V3 A, const PP *pr, int np, int nseg)
{
    V3 U = fabsf(A.y) < 0.9f ? vnorm(vcross(V(0, 1, 0), A)) : vnorm(vcross(V(1, 0, 0), A));
    lathe(C, A, U, pr, np, nseg, 0, 6.2831853f, 1.0f);
}

static int spline(const V3 *c, int nc, int sub, V3 *out)
{
    int k = 0;
    for (int i = 0; i < nc - 1; i++) {
        V3 p0 = c[i > 0 ? i - 1 : i], p1 = c[i], p2 = c[i + 1], p3 = c[i + 2 < nc ? i + 2 : i + 1];
        for (int s = 0; s < sub; s++) {
            float t = (float)s / sub, t2 = t * t, t3 = t2 * t;
            V3 p = vmul(p1, 2.0f);
            p = vadd(p, vmul(vsub(p2, p0), t));
            p = vadd(p, vmul(vadd(vsub(vmul(p0, 2.0f), vmul(p1, 5.0f)), vsub(vmul(p2, 4.0f), p3)), t2));
            p = vadd(p, vmul(vadd(vsub(vmul(p1, 3.0f), p0), vsub(p3, vmul(p2, 3.0f))), t3));
            out[k++] = vmul(p, 0.5f);
        }
    }
    out[k++] = c[nc - 1];
    return k;
}

/* Round tube along a polyline, radius per point, parallel-transported frames, flat end caps. */
static void tube_r(const V3 *P, const float *R, int n, int ns, float m, int caps)
{
    V3 N0 = V(0, 0, 0), prevN = V(0, 0, 0);
    V3 ring[2][24], rn[2][24];
    for (int k = 0; k < n; k++) {
        V3 T = vnorm(vsub(P[k + 1 < n ? k + 1 : k], P[k > 0 ? k - 1 : k]));
        V3 Nf;
        if (k == 0) {
            Nf = vcross(T, V(0, 1, 0));
            if (vlen(Nf) < 0.2f) Nf = vcross(T, V(1, 0, 0));
            Nf = vnorm(Nf);
            N0 = Nf;
        } else {
            Nf = vnorm(vsub(prevN, vmul(T, vdot(prevN, T))));
        }
        prevN = Nf;
        V3 B = vcross(T, Nf);
        int cur = k & 1;
        for (int j = 0; j < ns; j++) {
            float a = 6.2831853f * j / ns;
            V3 d = vadd(vmul(Nf, cosf(a)), vmul(B, sinf(a)));
            ring[cur][j] = vadd(P[k], vmul(d, R[k]));
            rn[cur][j] = d;
        }
        if (k > 0) {
            int pv = cur ^ 1;
            for (int j = 0; j < ns; j++) {
                int j1 = (j + 1) % ns;
                bquad(ring[pv][j], ring[cur][j], ring[cur][j1], ring[pv][j1], rn[pv][j], rn[cur][j], rn[cur][j1], rn[pv][j1], m);
            }
        }
        if (caps && (k == 0 || k == n - 1)) {
            V3 cn = k == 0 ? vmul(T, -1) : T;
            for (int j = 0; j < ns; j++)
                tri(bv(P[k], cn, m, 0, 0), bv(ring[cur][j], cn, m, 0, 0), bv(ring[cur][(j + 1) % ns], cn, m, 0, 0));
        }
    }
    (void)N0;
}

static void tube(const V3 *ctrl, int nc, float r, int ns, float m)
{
    V3 P[512];
    float R[512];
    int n = spline(ctrl, nc, nc > 2 ? 8 : 1, P);
    for (int i = 0; i < n; i++) R[i] = r;
    tube_r(P, R, n, ns, m, 1);
}

static void tube2(V3 a, V3 b, float r, int ns, float m)
{
    V3 c[2] = {a, b};
    tube(c, 2, r, ns, m);
}

/* Superellipse loft: stations along a path, cross-sections spanned by the lateral axis S and the
 * in-plane perpendicular U. Two stations at one centre make a flat (creased) face. */
typedef struct { V3 c; float hw, hu, hd, e, m; } St;

#define LOFT_NR 28
static void loft(const St *st, int n, V3 S, int caps)
{
    static V3 P[160][LOFT_NR], D[160];
    for (int i = 0; i < n; i++) {
        int a = i, b = i;
        while (a > 0 && vlen(vsub(st[a].c, st[i].c)) < 1e-6f) a--;
        while (b < n - 1 && vlen(vsub(st[b].c, st[i].c)) < 1e-6f) b++;
        V3 d = vnorm(vsub(st[b].c, st[a].c));
        D[i] = d;
        V3 U = vcross(S, d);
        if (vlen(U) < 1e-4f) U = vcross(V(1, 0, 0), d);
        U = vnorm(U);
        if (U.y < -1e-3f || (fabsf(U.y) <= 1e-3f && U.x < 0)) U = vmul(U, -1);
        V3 Sl = vnorm(vcross(d, U));
        if (vdot(Sl, S) < 0) Sl = vmul(Sl, -1);
        for (int j = 0; j < LOFT_NR; j++) {
            float th = 6.2831853f * j / LOFT_NR, cs = cosf(th), sn = sinf(th);
            float pe = 2.0f / st[i].e;
            float lz = st[i].hw * (cs < 0 ? -1.0f : 1.0f) * powf(fabsf(cs), pe);
            float lu = (sn > 0 ? st[i].hu : st[i].hd) * (sn < 0 ? -1.0f : 1.0f) * powf(fabsf(sn), pe);
            P[i][j] = vadd(st[i].c, vadd(vmul(Sl, lz), vmul(U, lu)));
        }
    }
    for (int k = 0; k < n - 1; k++) {
        float m = st[k + 1].m;
        int flat = vlen(vsub(st[k + 1].c, st[k].c)) < 1e-6f;
        V3 nrm[2][LOFT_NR];
        for (int e = 0; e < 2; e++) {
            int i = k + e;
            if (flat) {
                float s0 = st[k].hw + st[k].hu, s1 = st[k + 1].hw + st[k + 1].hu;
                V3 fn = vmul(D[i], s1 > s0 ? -1.0f : 1.0f);
                for (int j = 0; j < LOFT_NR; j++) nrm[e][j] = fn;
                continue;
            }
            int lo = i, hi = i;
            if (i > 0 && vlen(vsub(st[i - 1].c, st[i].c)) >= 1e-6f) lo = i - 1;
            if (i < n - 1 && vlen(vsub(st[i + 1].c, st[i].c)) >= 1e-6f) hi = i + 1;
            for (int j = 0; j < LOFT_NR; j++) {
                V3 du = vsub(P[hi][j], P[lo][j]);
                V3 dv = vsub(P[i][(j + 1) % LOFT_NR], P[i][(j + LOFT_NR - 1) % LOFT_NR]);
                V3 nn = vcross(du, dv);
                if (vlen(nn) < 1e-12f) nn = vsub(P[i][j], st[i].c);
                nn = vnorm(nn);
                if (vdot(nn, vsub(P[i][j], st[i].c)) < 0) nn = vmul(nn, -1);
                nrm[e][j] = nn;
            }
        }
        for (int j = 0; j < LOFT_NR; j++) {
            int j1 = (j + 1) % LOFT_NR;
            bquad(P[k][j], P[k + 1][j], P[k + 1][j1], P[k][j1], nrm[0][j], nrm[1][j], nrm[1][j1], nrm[0][j1], m);
        }
    }
    if (caps) {
        for (int e = 0; e < 2; e++) {
            int i = e ? n - 1 : 0;
            V3 cn = e ? D[i] : vmul(D[i], -1);
            for (int j = 0; j < LOFT_NR; j++)
                tri(bv(st[i].c, cn, st[i].m, 0, 0), bv(P[i][j], cn, st[i].m, 0, 0), bv(P[i][(j + 1) % LOFT_NR], cn, st[i].m, 0, 0));
        }
    }
}

static St stn(float x, float y, float z, float hw, float hu, float hd, float e, float m)
{
    St s = {V(x, y, z), hw, hu, hd, e, m};
    return s;
}

/* Station from a top/bottom/half-width description (bodywork along x). */
static St stb(float x, float top, float bot, float hw, float e, float m)
{
    float h = (top - bot) * 0.5f;
    return stn(x, bot + h, 0, hw, h, h, e, m);
}

/* Flat ring with a wavy outer edge (brake disc petals, sprocket teeth) in the plane z = zc. */
static void wavy_disc(float xc, float yc, float zc, float ri, float ro, float amp, int waves, float t, float m)
{
    const int na = 144;
    V3 nz = V(0, 0, 1), mz = V(0, 0, -1);
    float h = t * 0.5f;
    for (int i = 0; i < na; i++) {
        float a0 = 6.2831853f * i / na, a1 = 6.2831853f * (i + 1) / na;
        float r0 = ro - amp * (0.5f + 0.5f * cosf(waves * a0)), r1 = ro - amp * (0.5f + 0.5f * cosf(waves * a1));
        V3 i0 = V(xc + ri * cosf(a0), yc + ri * sinf(a0), 0), i1 = V(xc + ri * cosf(a1), yc + ri * sinf(a1), 0);
        V3 o0 = V(xc + r0 * cosf(a0), yc + r0 * sinf(a0), 0), o1 = V(xc + r1 * cosf(a1), yc + r1 * sinf(a1), 0);
        for (int s = -1; s <= 1; s += 2) {
            float z = zc + s * h;
            V3 n = s > 0 ? nz : mz;
            V3 a = i0, b = o0, c = o1, d = i1;
            a.z = b.z = c.z = d.z = z;
            quad(bv(a, n, m, (a.x - xc) / ro, (a.y - yc) / ro), bv(b, n, m, (b.x - xc) / ro, (b.y - yc) / ro),
                 bv(c, n, m, (c.x - xc) / ro, (c.y - yc) / ro), bv(d, n, m, (d.x - xc) / ro, (d.y - yc) / ro), m);
        }
        V3 en0 = vnorm(V(cosf(a0), sinf(a0), 0)), en1 = vnorm(V(cosf(a1), sinf(a1), 0));
        bquad(V(o0.x, o0.y, zc - h), V(o1.x, o1.y, zc - h), V(o1.x, o1.y, zc + h), V(o0.x, o0.y, zc + h), en0, en1, en1, en0, m);
        bquad(V(i0.x, i0.y, zc - h), V(i1.x, i1.y, zc - h), V(i1.x, i1.y, zc + h), V(i0.x, i0.y, zc + h),
              vmul(en0, -1), vmul(en1, -1), vmul(en1, -1), vmul(en0, -1), m);
    }
}

/* ------------------------------------------------------------ bike parts */

#define B_RAKE 0.4451f /* 25.5 degrees */
#define B_FX 0.6785f
#define B_FR 0.297f
#define B_RX (-0.6785f)
#define B_RR 0.307f
#define B_RIM 0.2159f

static V3 fork_dir(void) { return V(-sinf(B_RAKE), cosf(B_RAKE), 0); }
static V3 fork_pt(float t, float z) { V3 d = fork_dir(); return V(B_FX + d.x * t, B_FR + d.y * t, z); }

static void bike_wheel(float xc, float yc, float R, float tw, float rw)
{
    V3 C = V(xc, yc, 0), A = V(0, 0, 1), U = V(1, 0, 0);
    float h = R - B_RIM;
    PP tyre[] = {
        {B_RIM + 0.004f, -rw * 0.95f, M_TIRE}, {B_RIM + 0.22f * h, -tw * 0.93f, M_TIRE}, {B_RIM + 0.50f * h, -tw, M_TIRE},
        {B_RIM + 0.74f * h, -tw * 0.94f, M_TIRE}, {B_RIM + 0.90f * h, -tw * 0.70f, M_TIRE}, {R - 0.004f, -tw * 0.32f, M_TIRE},
        {R, 0, M_TIRE}, {R - 0.004f, tw * 0.32f, M_TIRE}, {B_RIM + 0.90f * h, tw * 0.70f, M_TIRE},
        {B_RIM + 0.74f * h, tw * 0.94f, M_TIRE}, {B_RIM + 0.50f * h, tw, M_TIRE}, {B_RIM + 0.22f * h, tw * 0.93f, M_TIRE},
        {B_RIM + 0.004f, rw * 0.95f, M_TIRE},
    };
    lathe(C, A, U, tyre, (int)(sizeof tyre / sizeof tyre[0]), 72, 0, 6.2831853f, 1.0f);

    PP rim[] = {
        {0.196f, rw * 0.80f, M_TRIM}, {0.196f, -rw * 0.80f, M_TRIM}, {0.196f, -rw * 0.80f, M_TRIM},
        {B_RIM + 0.008f, -rw, M_TRIM}, {B_RIM + 0.008f, -rw, M_TRIM}, {B_RIM + 0.010f, -rw + 0.005f, M_TRIM},
        {B_RIM + 0.010f, rw - 0.005f, M_TRIM}, {B_RIM + 0.008f, rw, M_TRIM}, {B_RIM + 0.008f, rw, M_TRIM},
        {0.196f, rw * 0.80f, M_TRIM},
    };
    lathe(C, A, U, rim, (int)(sizeof rim / sizeof rim[0]), 72, 0, 6.2831853f, 1.0f);
    PP stripe[] = {{B_RIM + 0.0085f, -rw - 0.0006f, M_PAINT}, {B_RIM - 0.006f, -rw * 0.90f - 0.0006f, M_PAINT}};
    lathe(C, A, U, stripe, 2, 72, 0, 6.2831853f, 1.0f);
    PP stripe2[] = {{B_RIM - 0.006f, rw * 0.90f + 0.0006f, M_PAINT}, {B_RIM + 0.0085f, rw + 0.0006f, M_PAINT}};
    lathe(C, A, U, stripe2, 2, 72, 0, 6.2831853f, 1.0f);

    PP hub[] = {
        {0.001f, -0.068f, M_ALU}, {0.022f, -0.068f, M_ALU}, {0.022f, -0.068f, M_ALU}, {0.030f, -0.060f, M_TRIM},
        {0.052f, -0.050f, M_TRIM}, {0.056f, -0.030f, M_TRIM}, {0.056f, 0.030f, M_TRIM}, {0.052f, 0.050f, M_TRIM},
        {0.030f, 0.060f, M_TRIM}, {0.022f, 0.068f, M_TRIM}, {0.022f, 0.068f, M_ALU}, {0.001f, 0.068f, M_ALU},
    };
    lathe(C, A, U, hub, (int)(sizeof hub / sizeof hub[0]), 32, 0, 6.2831853f, 1.0f);

    for (int k = 0; k < 5; k++) {
        float th = 6.2831853f * k / 5 + 0.3f;
        for (int s = -1; s <= 1; s += 2) {
            float tr = th + s * 0.17f, th0 = th + s * 0.05f;
            St sp[4];
            for (int q = 0; q < 4; q++) {
                float t = q / 3.0f, r = 0.050f + t * 0.148f, a = th0 + (tr - th0) * t * t;
                sp[q] = stn(xc + r * cosf(a), yc + r * sinf(a), 0, 0.017f - 0.007f * t, 0.010f, 0.010f, 2.2f, M_TRIM);
            }
            loft(sp, 4, V(0, 0, 1), 1);
        }
    }
}

static void bike_fork(void)
{
    V3 d = fork_dir();
    for (int s = -1; s <= 1; s += 2) {
        float z = 0.095f * s;
        PP slider[] = {{0.001f, -0.05f, M_MATTE}, {0.024f, -0.05f, M_MATTE}, {0.028f, -0.02f, M_MATTE}, {0.028f, 0.30f, M_MATTE},
                       {0.028f, 0.30f, M_ALU}, {0.022f, 0.31f, M_ALU}};
        lathe_closed(fork_pt(0, z), d, slider, 6, 28);
        PP stanch[] = {{0.0185f, 0.30f, M_CHROME}, {0.0185f, 0.715f, M_CHROME}, {0.0185f, 0.715f, M_MATTE}, {0.020f, 0.72f, M_MATTE},
                       {0.020f, 0.75f, M_ALU}, {0.016f, 0.765f, M_ALU}, {0.001f, 0.765f, M_ALU}};
        lathe_closed(fork_pt(0, z), d, stanch, 7, 28);
        V3 bc = fork_pt(0.0f, z);
        tube2(vadd(bc, V(0, 0, -0.02f * s)), vadd(bc, V(0, 0, 0.035f * s)), 0.017f, 16, M_ALU);
    }
    V3 off = vmul(V(-cosf(B_RAKE), -sinf(B_RAKE), 0), 0.035f);
    float tc[2] = {0.50f, 0.70f};
    for (int k = 0; k < 2; k++) {
        V3 c = vadd(fork_pt(tc[k], 0), vmul(off, 0.5f));
        St cl[] = {stn(c.x, c.y, -0.125f, 0.016f, 0.050f, 0.050f, 5.0f, k ? M_ALU : M_MATTE),
                   stn(c.x, c.y, 0.125f, 0.016f, 0.050f, 0.050f, 5.0f, k ? M_ALU : M_MATTE)};
        loft(cl, 2, d, 1);
    }
    PP head[] = {{0.028f, 0.47f, M_MATTE}, {0.028f, 0.73f, M_MATTE}};
    lathe_closed(vadd(fork_pt(0, 0), off), d, head, 2, 20);
}

static void bike_bars(void)
{
    V3 tc = fork_pt(0.70f, 0);
    float bx = tc.x - 0.01f, by = tc.y + 0.05f;
    for (int s = -1; s <= 1; s += 2) {
        tube2(V(tc.x - 0.005f, tc.y, 0.045f * s), V(bx, by, 0.045f * s), 0.014f, 12, M_ALU);
        V3 bar[] = {V(bx, by, 0), V(bx - 0.01f, by + 0.005f, 0.14f * s), V(bx - 0.05f, by + 0.02f, 0.29f * s),
                    V(bx - 0.065f, by + 0.024f, 0.36f * s)};
        tube(bar, 4, 0.011f, 14, M_MATTE);
        V3 g0 = V(bx - 0.044f, by + 0.018f, 0.255f * s), g1 = V(bx - 0.066f, by + 0.024f, 0.365f * s);
        tube2(g0, g1, 0.0175f, 16, M_TIRE);
        tube2(g1, vadd(g1, V(-0.003f, 0.001f, 0.018f * s)), 0.016f, 16, M_ALU);
        St sw[] = {stn(bx - 0.04f, by + 0.016f, 0.205f * s, 0.024f, 0.028f, 0.022f, 3.0f, M_MATTE),
                   stn(bx - 0.042f, by + 0.016f, 0.245f * s, 0.024f, 0.028f, 0.022f, 3.0f, M_MATTE)};
        loft(sw, 2, V(1, 0, 0), 1);
        V3 lv[] = {V(bx - 0.03f, by + 0.02f, 0.235f * s), V(bx + 0.03f, by + 0.015f, 0.27f * s), V(bx + 0.02f, by + 0.012f, 0.36f * s)};
        tube(lv, 3, 0.0055f, 8, M_ALU);
        V3 ms[] = {V(bx - 0.035f, by + 0.03f, 0.22f * s), V(bx - 0.05f, by + 0.09f, 0.25f * s), V(bx - 0.06f, by + 0.14f, 0.29f * s)};
        tube(ms, 3, 0.006f, 8, M_MATTE);
        float mx = bx - 0.062f, my = by + 0.165f, mz = 0.32f * s;
        St mh[] = {stn(mx + 0.022f, my, mz, 0.040f, 0.010f, 0.010f, 2.5f, M_MATTE), stn(mx + 0.012f, my, mz, 0.062f, 0.034f, 0.034f, 2.6f, M_MATTE),
                   stn(mx - 0.004f, my, mz, 0.066f, 0.038f, 0.038f, 2.6f, M_MATTE), stn(mx - 0.004f, my, mz, 0.060f, 0.033f, 0.033f, 2.6f, M_GLASS)};
        loft(mh, 4, V(0, 0, 1), 1);
    }
    St cl[] = {stn(tc.x + 0.06f, tc.y + 0.075f, 0, 0.075f, 0.044f, 0.040f, 4.0f, M_MATTE), stn(tc.x + 0.02f, tc.y + 0.09f, 0, 0.085f, 0.048f, 0.044f, 4.0f, M_MATTE),
               stn(tc.x + 0.01f, tc.y + 0.092f, 0, 0.085f, 0.048f, 0.044f, 4.0f, M_MATTE), stn(tc.x + 0.01f, tc.y + 0.092f, 0, 0.074f, 0.038f, 0.034f, 4.0f, M_SCREEN)};
    loft(cl, 4, V(0, 0, 1), 1);
}

static void bike_headlamp(void)
{
    St cw[] = {
        stb(0.44f, 0.95f, 0.74f, 0.10f, 2.6f, M_PAINT), stb(0.52f, 0.955f, 0.745f, 0.12f, 2.8f, M_PAINT),
        stb(0.585f, 0.935f, 0.755f, 0.115f, 3.0f, M_PAINT), stb(0.625f, 0.905f, 0.770f, 0.098f, 3.2f, M_PAINT),
        stb(0.640f, 0.888f, 0.780f, 0.086f, 3.4f, M_TRIM), stb(0.640f, 0.888f, 0.780f, 0.086f, 3.4f, M_TRIM),
    };
    loft(cw, 6, V(0, 0, 1), 1);
    PP lens[] = {{0.001f, 0.0f, M_TRIM}, {0.034f, 0.0f, M_TRIM}, {0.034f, 0.0f, M_TRIM}, {0.034f, 0.010f, M_TRIM},
                 {0.034f, 0.010f, M_LED}, {0.026f, 0.014f, M_LED}, {0.001f, 0.016f, M_LED}};
    lathe_closed(V(0.640f, 0.832f, 0), V(1, 0, 0), lens, 7, 28);
    for (int s = -1; s <= 1; s += 2) {
        V3 drl[] = {V(0.6415f, 0.874f, 0.040f * s), V(0.6415f, 0.881f, 0.048f * s), V(0.6415f, 0.866f, 0.080f * s),
                    V(0.6415f, 0.806f, 0.077f * s), V(0.6415f, 0.802f, 0.071f * s), V(0.6415f, 0.858f, 0.071f * s)};
        plate(drl, 6, V(1, 0, 0), 0.006f, M_LED);
    }
    V3 vis[] = {V(0.625f, 0.915f, -0.085f), V(0.625f, 0.915f, 0.085f), V(0.53f, 1.02f, 0.07f), V(0.52f, 1.03f, 0), V(0.53f, 1.02f, -0.07f)};
    plate(vis, 5, vnorm(V(0.74f, 0.67f, 0)), 0.004f, M_GLASS);
    for (int s = -1; s <= 1; s += 2) {
        tube2(V(0.53f, 0.83f, 0.15f * s), V(0.55f, 0.83f, 0.21f * s), 0.006f, 8, M_MATTE);
        PP ind[] = {{0.001f, -0.012f, M_AMBER}, {0.014f, -0.010f, M_AMBER}, {0.016f, 0.012f, M_AMBER}, {0.012f, 0.030f, M_AMBER}, {0.001f, 0.034f, M_AMBER}};
        lathe_closed(V(0.55f, 0.83f, 0.21f * s), vnorm(V(0.9f, 0, 0.35f * s)), ind, 5, 16);
    }
}

static void bike_tank(void)
{
    St tk[] = {
        stb(0.47f, 0.905f, 0.80f, 0.05f, 2.4f, M_PAINT), stb(0.44f, 0.945f, 0.77f, 0.10f, 2.6f, M_PAINT),
        stb(0.36f, 0.982f, 0.745f, 0.16f, 2.8f, M_PAINT), stb(0.22f, 0.997f, 0.735f, 0.195f, 3.0f, M_PAINT),
        stb(0.08f, 0.985f, 0.74f, 0.19f, 3.0f, M_PAINT), stb(-0.04f, 0.94f, 0.76f, 0.16f, 2.8f, M_PAINT),
        stb(-0.11f, 0.885f, 0.775f, 0.12f, 2.6f, M_PAINT), stb(-0.145f, 0.85f, 0.79f, 0.07f, 2.4f, M_PAINT),
    };
    loft(tk, 8, V(0, 0, 1), 1);
    PP cap[] = {{0.001f, 0, M_ALU}, {0.040f, 0, M_ALU}, {0.040f, 0.008f, M_ALU}, {0.030f, 0.012f, M_ALU}, {0.001f, 0.012f, M_ALU}};
    lathe_closed(V(0.24f, 0.990f, 0), vnorm(V(0.05f, 1, 0)), cap, 5, 24);

    for (int s = -1; s <= 1; s += 2) {
        const float sh[][2] = {{0.16f, 0.93f}, {0.36f, 0.915f}, {0.585f, 0.835f}, {0.555f, 0.79f},
                               {0.40f, 0.69f}, {0.24f, 0.655f}, {0.12f, 0.70f}, {0.10f, 0.82f}};
        const float vt[][2] = {{0.26f, 0.845f}, {0.47f, 0.815f}, {0.43f, 0.76f}, {0.31f, 0.72f}, {0.22f, 0.76f}};
        const float lo[][2] = {{0.12f, 0.70f}, {0.24f, 0.655f}, {0.40f, 0.69f}, {0.36f, 0.705f}, {0.24f, 0.68f}, {0.14f, 0.72f}};
        V3 p[16];
        V3 N = vnorm(V(0.16f, 0, (float)s));
        for (int i = 0; i < 8; i++) p[i] = V(sh[i][0], sh[i][1], s * (0.208f - 0.16f * (sh[i][0] - 0.10f)));
        plate(p, 8, N, 0.016f, M_PAINT);
        for (int i = 0; i < 5; i++) p[i] = V(vt[i][0], vt[i][1], s * (0.217f - 0.16f * (vt[i][0] - 0.10f)));
        plate(p, 5, N, 0.005f, M_MATTE);
        for (int i = 0; i < 6; i++) p[i] = V(lo[i][0], lo[i][1], s * (0.2175f - 0.16f * (lo[i][0] - 0.10f)));
        plate(p, 6, N, 0.005f, M_TRIM);
    }
}

static void bike_frame(void)
{
    for (int s = -1; s <= 1; s += 2) {
        V3 spar[] = {V(0.43f, 0.86f, 0.03f * s), V(0.30f, 0.80f, 0.09f * s), V(0.10f, 0.745f, 0.11f * s),
                     V(-0.10f, 0.715f, 0.115f * s), V(-0.17f, 0.60f, 0.12f * s), V(-0.18f, 0.44f, 0.12f * s)};
        tube(spar, 6, 0.017f, 12, M_MATTE);
        V3 down[] = {V(0.445f, 0.80f, 0.03f * s), V(0.43f, 0.62f, 0.07f * s), V(0.38f, 0.36f, 0.085f * s), V(0.30f, 0.205f, 0.09f * s),
                     V(0.12f, 0.185f, 0.09f * s), V(-0.10f, 0.20f, 0.10f * s), V(-0.17f, 0.28f, 0.11f * s), V(-0.18f, 0.44f, 0.12f * s)};
        tube(down, 8, 0.016f, 12, M_MATTE);
        V3 rail[] = {V(-0.10f, 0.715f, 0.115f * s), V(-0.40f, 0.755f, 0.10f * s), V(-0.70f, 0.80f, 0.08f * s), V(-0.88f, 0.83f, 0.06f * s)};
        tube(rail, 4, 0.013f, 10, M_MATTE);
        V3 strut[] = {V(-0.18f, 0.46f, 0.12f * s), V(-0.35f, 0.62f, 0.11f * s), V(-0.55f, 0.775f, 0.09f * s)};
        tube(strut, 3, 0.012f, 10, M_MATTE);
        const float pv[][2] = {{-0.11f, 0.53f}, {-0.25f, 0.52f}, {-0.27f, 0.37f}, {-0.18f, 0.32f}, {-0.10f, 0.36f}};
        side_plate(pv, 5, 0.128f * s, 0.008f, M_MATTE);
        const float fp[][2] = {{-0.03f, 0.40f}, {-0.15f, 0.43f}, {-0.19f, 0.36f}, {-0.12f, 0.30f}, {-0.05f, 0.31f}};
        side_plate(fp, 5, 0.14f * s, 0.008f, M_ALU);
        tube2(V(-0.10f, 0.325f, 0.14f * s), V(-0.10f, 0.325f, 0.25f * s), 0.013f, 12, M_TIRE);
        const float pp[][2] = {{-0.25f, 0.52f}, {-0.30f, 0.53f}, {-0.43f, 0.43f}, {-0.43f, 0.385f}, {-0.39f, 0.39f}};
        side_plate(pp, 5, 0.135f * s, 0.008f, M_ALU);
        tube2(V(-0.415f, 0.405f, 0.135f * s), V(-0.415f, 0.405f, 0.215f * s), 0.011f, 12, M_MATTE);
        const float sp[][2] = {{-0.12f, 0.735f}, {-0.42f, 0.775f}, {-0.50f, 0.725f}, {-0.37f, 0.585f}, {-0.21f, 0.545f}, {-0.14f, 0.60f}};
        side_plate(sp, 6, 0.138f * s, 0.012f, M_MATTE);
        const float sa[][2] = {{-0.20f, 0.72f}, {-0.40f, 0.755f}, {-0.44f, 0.73f}, {-0.30f, 0.67f}};
        side_plate(sa, 4, 0.145f * s, 0.004f, M_PAINT);
    }
    tube2(V(-0.18f, 0.42f, -0.15f), V(-0.18f, 0.42f, 0.15f), 0.012f, 12, M_ALU);
    tube2(V(0.10f, 0.33f, 0.20f), V(-0.08f, 0.335f, 0.20f), 0.007f, 8, M_ALU);
    tube2(V(0.13f, 0.345f, -0.20f), V(-0.07f, 0.37f, -0.19f), 0.007f, 8, M_ALU);
}

static void bike_engine(void)
{
    St cc[] = {
        stn(0.25f, 0.40f, 0, 0.06f, 0.06f, 0.06f, 3.0f, M_MATTE), stn(0.21f, 0.39f, 0, 0.11f, 0.12f, 0.12f, 3.5f, M_MATTE),
        stn(0.05f, 0.38f, 0, 0.125f, 0.14f, 0.14f, 3.5f, M_MATTE), stn(-0.10f, 0.40f, 0, 0.12f, 0.13f, 0.13f, 3.5f, M_MATTE),
        stn(-0.15f, 0.42f, 0, 0.08f, 0.09f, 0.08f, 3.0f, M_MATTE),
    };
    loft(cc, 5, V(0, 0, 1), 1);
    PP rc[] = {{0.001f, 0, M_ALU}, {0.105f, 0, M_ALU}, {0.105f, 0.020f, M_ALU}, {0.095f, 0.032f, M_ALU}, {0.095f, 0.032f, M_MATTE},
               {0.060f, 0.036f, M_MATTE}, {0.060f, 0.036f, M_ALU}, {0.001f, 0.040f, M_ALU}};
    lathe_closed(V(0.01f, 0.37f, 0.115f), V(0, 0, 1), rc, 8, 40);
    PP lc[] = {{0.001f, 0, M_MATTE}, {0.090f, 0, M_MATTE}, {0.090f, 0.018f, M_MATTE}, {0.080f, 0.030f, M_ALU}, {0.040f, 0.036f, M_ALU},
               {0.040f, 0.036f, M_MATTE}, {0.001f, 0.038f, M_MATTE}};
    lathe_closed(V(0.11f, 0.40f, -0.115f), V(0, 0, -1), lc, 7, 40);

    V3 base = V(0.10f, 0.47f, 0), ax = vnorm(V(0.4226f, 0.9063f, 0));
    St cy[160];
    int n = 0;
    cy[n++] = (St){base, 0.055f, 0.055f, 0.055f, 4.0f, M_MATTE};
    for (int f = 0; f < 7; f++) {
        float t0 = 0.012f + f * 0.022f, w = 0.0065f;
        V3 c0 = vadd(base, vmul(ax, t0)), c1 = vadd(base, vmul(ax, t0 + w));
        cy[n++] = (St){c0, 0.055f, 0.055f, 0.055f, 4.0f, M_MATTE};
        cy[n++] = (St){c0, 0.098f, 0.088f, 0.080f, 4.5f, M_ALU};
        cy[n++] = (St){c1, 0.098f, 0.088f, 0.080f, 4.5f, M_ALU};
        cy[n++] = (St){c1, 0.055f, 0.055f, 0.055f, 4.0f, M_ALU};
    }
    float th = 0.17f;
    cy[n++] = (St){vadd(base, vmul(ax, th)), 0.055f, 0.055f, 0.055f, 4.0f, M_MATTE};
    cy[n++] = (St){vadd(base, vmul(ax, th)), 0.105f, 0.095f, 0.090f, 5.0f, M_ALU};
    cy[n++] = (St){vadd(base, vmul(ax, th + 0.045f)), 0.105f, 0.095f, 0.090f, 5.0f, M_ALU};
    cy[n++] = (St){vadd(base, vmul(ax, th + 0.045f)), 0.090f, 0.080f, 0.075f, 4.5f, M_MATTE};
    cy[n++] = (St){vadd(base, vmul(ax, th + 0.085f)), 0.085f, 0.072f, 0.070f, 4.0f, M_MATTE};
    cy[n++] = (St){vadd(base, vmul(ax, th + 0.095f)), 0.060f, 0.050f, 0.050f, 3.0f, M_MATTE};
    loft(cy, n, V(0, 0, 1), 1);

    St oc[] = {stn(0.405f, 0.59f, 0, 0.115f, 0.065f, 0.065f, 6.0f, M_MATTE), stn(0.435f, 0.585f, 0, 0.115f, 0.065f, 0.065f, 6.0f, M_MATTE),
               stn(0.435f, 0.585f, 0, 0.100f, 0.052f, 0.052f, 6.0f, M_ALU)};
    loft(oc, 3, V(0, 0, 1), 1);
    St ab[] = {stn(0.00f, 0.63f, 0, 0.07f, 0.07f, 0.06f, 3.0f, M_MATTE), stn(-0.16f, 0.64f, 0, 0.10f, 0.08f, 0.07f, 3.0f, M_MATTE)};
    loft(ab, 2, V(0, 0, 1), 1);
    St pan[] = {stn(0.33f, 0.27f, 0, 0.05f, 0.04f, 0.03f, 2.5f, M_MATTE), stn(0.26f, 0.22f, 0, 0.13f, 0.05f, 0.025f, 3.0f, M_MATTE),
                stn(0.05f, 0.205f, 0, 0.13f, 0.045f, 0.02f, 3.0f, M_MATTE), stn(-0.05f, 0.215f, 0, 0.09f, 0.04f, 0.02f, 2.5f, M_MATTE)};
    loft(pan, 4, V(0, 0, 1), 1);
}

static void bike_exhaust(void)
{
    V3 h[] = {V(0.275f, 0.655f, 0.02f), V(0.335f, 0.60f, 0.04f), V(0.36f, 0.45f, 0.06f), V(0.32f, 0.27f, 0.075f), V(0.20f, 0.20f, 0.085f),
              V(0.02f, 0.18f, 0.105f), V(-0.12f, 0.20f, 0.135f), V(-0.20f, 0.25f, 0.16f)};
    tube(h, 8, 0.019f, 14, M_STEEL);
    V3 a = V(-0.17f, 0.245f, 0.145f), b = V(-0.53f, 0.51f, 0.150f), d = vnorm(vsub(b, a));
    float ts[] = {0.0f, 0.06f, 0.14f, 0.40f, 0.78f, 0.90f, 0.90f, 0.97f, 1.0f, 1.0f};
    float hs[] = {0.025f, 0.055f, 0.068f, 0.072f, 0.070f, 0.066f, 0.062f, 0.062f, 0.058f, 0.040f};
    float ms[] = {M_MATTE, M_MATTE, M_MATTE, M_MATTE, M_MATTE, M_MATTE, M_CHROME, M_CHROME, M_CHROME, M_STEEL};
    St mf[10];
    float L = vlen(vsub(b, a));
    for (int i = 0; i < 10; i++) mf[i] = (St){vadd(a, vmul(d, ts[i] * L)), hs[i] * 0.78f, hs[i] * 0.92f, hs[i] * 0.95f, 2.6f, ms[i]};
    loft(mf, 10, V(0, 0, 1), 1);
    V3 sp[] = {vadd(a, vmul(d, 0.18f * L)), vadd(a, vmul(d, 0.72f * L)), vadd(a, vmul(d, 0.72f * L)), vadd(a, vmul(d, 0.18f * L))};
    V3 up = vnorm(vcross(V(0, 0, 1), d));
    if (up.y < 0) up = vmul(up, -1);
    sp[0] = vadd(sp[0], vmul(up, 0.05f)); sp[1] = vadd(sp[1], vmul(up, 0.06f));
    sp[2] = vsub(sp[2], vmul(up, 0.03f)); sp[3] = vsub(sp[3], vmul(up, 0.04f));
    for (int i = 0; i < 4; i++) sp[i].z = 0.150f + 0.054f;
    plate(sp, 4, V(0, 0, 1), 0.006f, M_ALU);
}

static void bike_seat_tail(void)
{
    St rs[] = {stb(-0.10f, 0.79f, 0.74f, 0.07f, 2.6f, M_SEAT), stb(-0.16f, 0.80f, 0.73f, 0.12f, 3.0f, M_SEAT),
               stb(-0.28f, 0.802f, 0.73f, 0.15f, 3.2f, M_SEAT), stb(-0.38f, 0.805f, 0.735f, 0.15f, 3.2f, M_SEAT),
               stb(-0.44f, 0.81f, 0.74f, 0.13f, 3.0f, M_SEAT), stb(-0.465f, 0.80f, 0.75f, 0.09f, 2.6f, M_SEAT)};
    loft(rs, 6, V(0, 0, 1), 1);
    St ps[] = {stb(-0.43f, 0.84f, 0.80f, 0.06f, 2.6f, M_SEAT), stb(-0.46f, 0.875f, 0.80f, 0.095f, 3.0f, M_SEAT),
               stb(-0.58f, 0.89f, 0.81f, 0.10f, 3.2f, M_SEAT), stb(-0.72f, 0.905f, 0.83f, 0.075f, 3.0f, M_SEAT),
               stb(-0.80f, 0.905f, 0.85f, 0.04f, 2.6f, M_SEAT)};
    loft(ps, 5, V(0, 0, 1), 1);
    St tl[] = {stb(-0.36f, 0.78f, 0.66f, 0.13f, 2.8f, M_PAINT), stb(-0.50f, 0.82f, 0.70f, 0.125f, 3.0f, M_PAINT),
               stb(-0.65f, 0.855f, 0.755f, 0.105f, 3.0f, M_PAINT), stb(-0.80f, 0.885f, 0.80f, 0.075f, 2.8f, M_PAINT),
               stb(-0.92f, 0.915f, 0.845f, 0.048f, 2.6f, M_PAINT), stb(-0.965f, 0.925f, 0.865f, 0.034f, 2.4f, M_TRIM),
               stb(-0.965f, 0.925f, 0.865f, 0.034f, 2.4f, M_TRIM)};
    loft(tl, 7, V(0, 0, 1), 1);
    V3 tlp[] = {V(-0.9665f, 0.917f, -0.028f), V(-0.9665f, 0.917f, 0.028f), V(-0.9665f, 0.900f, 0.031f),
                V(-0.9665f, 0.874f, 0.005f), V(-0.9665f, 0.874f, -0.005f), V(-0.9665f, 0.900f, -0.031f)};
    plate(tlp, 6, V(-1, 0, 0), 0.004f, M_TAILL);
    for (int s = -1; s <= 1; s += 2) {
        V3 gr[] = {V(-0.50f, 0.83f, 0.125f * s), V(-0.62f, 0.865f, 0.115f * s), V(-0.73f, 0.885f, 0.09f * s), V(-0.77f, 0.88f, 0.055f * s)};
        tube(gr, 4, 0.011f, 10, M_MATTE);
        tube2(V(-0.52f, 0.84f, 0.13f * s), V(-0.52f, 0.78f, 0.12f * s), 0.010f, 8, M_MATTE);
    }
    const float tt[][2] = {{-0.86f, 0.785f}, {-0.91f, 0.785f}, {-1.025f, 0.665f}, {-1.035f, 0.585f}, {-1.005f, 0.585f}, {-0.995f, 0.66f}};
    side_plate(tt, 6, 0.0f, 0.11f, M_MATTE);
    V3 np[] = {V(-1.040f, 0.690f, -0.10f), V(-1.040f, 0.690f, 0.10f), V(-1.020f, 0.560f, 0.10f), V(-1.020f, 0.560f, -0.10f)};
    plate(np, 4, vnorm(V(-1, -0.155f, 0)), 0.006f, M_TRIM);
    for (int s = -1; s <= 1; s += 2) {
        tube2(V(-0.96f, 0.71f, 0.05f * s), V(-0.97f, 0.71f, 0.12f * s), 0.006f, 8, M_MATTE);
        PP ind[] = {{0.001f, -0.010f, M_AMBER}, {0.013f, -0.008f, M_AMBER}, {0.015f, 0.012f, M_AMBER}, {0.011f, 0.030f, M_AMBER}, {0.001f, 0.032f, M_AMBER}};
        lathe_closed(V(-0.97f, 0.71f, 0.12f * s), vnorm(V(-0.9f, 0, 0.35f * s)), ind, 5, 16);
    }
}

static void bike_rear(void)
{
    V3 piv = V(-0.18f, 0.42f, 0), ax = V(B_RX, B_RR, 0), d = vnorm(vsub(ax, piv));
    float L = vlen(vsub(ax, piv));
    for (int s = -1; s <= 1; s += 2) {
        float z = s < 0 ? -0.098f : 0.092f;
        St sa[5];
        for (int i = 0; i < 5; i++) {
            float t = i / 4.0f;
            V3 c = vadd(piv, vmul(d, t * (L + 0.03f)));
            c.z = z;
            sa[i] = (St){c, 0.017f, 0.040f - 0.014f * t, 0.040f - 0.014f * t, 4.5f, M_MATTE};
        }
        loft(sa, 5, V(0, 0, 1), 1);
        tube2(V(ax.x - 0.03f, ax.y, z + 0.018f * s), V(ax.x + 0.02f, ax.y, z + 0.018f * s), 0.012f, 10, M_ALU);
    }
    tube2(V(-0.27f, 0.40f, -0.098f), V(-0.27f, 0.40f, 0.092f), 0.018f, 12, M_MATTE);
    tube2(V(-0.29f, 0.41f, 0), V(-0.13f, 0.68f, 0), 0.020f, 14, M_ALU);
    V3 hx[400];
    int nh = 0;
    V3 s0 = V(-0.27f, 0.445f, 0), s1 = V(-0.16f, 0.63f, 0), sd = vnorm(vsub(s1, s0));
    V3 sn = vnorm(vcross(sd, V(0, 0, 1))), sb = V(0, 0, 1);
    for (int i = 0; i <= 240; i++) {
        float t = i / 240.0f, a = t * 6.2831853f * 7.5f;
        hx[nh++] = vadd(vlerp(s0, s1, t), vadd(vmul(sn, 0.033f * cosf(a)), vmul(sb, 0.033f * sinf(a))));
    }
    float hr[400];
    for (int i = 0; i < nh; i++) hr[i] = 0.0065f;
    tube_r(hx, hr, nh, 8, M_PAINT, 1);

    PP hug[] = {{0.334f, -0.072f, M_MATTE}, {0.338f, -0.060f, M_MATTE}, {0.340f, 0.0f, M_MATTE}, {0.338f, 0.060f, M_MATTE}, {0.334f, 0.072f, M_MATTE},
                {0.330f, 0.060f, M_MATTE}, {0.332f, 0.0f, M_MATTE}, {0.330f, -0.060f, M_MATTE}, {0.334f, -0.072f, M_MATTE}};
    lathe(V(B_RX, B_RR, 0), V(0, 0, 1), V(1, 0, 0), hug, 9, 24, 0.55f, 1.75f, 1.0f);

    wavy_disc(B_RX, B_RR, 0.078f, 0.055f, 0.100f, 0.006f, 10, 0.005f, M_DISC);
    St rcal[] = {stn(B_RX + 0.08f, B_RR - 0.03f, 0.078f, 0.024f, 0.022f, 0.022f, 4.0f, M_MATTE),
                 stn(B_RX + 0.10f, B_RR - 0.065f, 0.078f, 0.024f, 0.022f, 0.022f, 4.0f, M_MATTE)};
    loft(rcal, 2, V(0, 0, 1), 1);

    V3 cf = V(0.0f, 0.37f, -0.118f), cr = V(B_RX, B_RR, -0.118f);
    float r1 = 0.038f, r2 = 0.098f;
    wavy_disc(cr.x, cr.y, cr.z, 0.045f, r2 + 0.006f, 0.008f, 41, 0.005f, M_STEEL);
    wavy_disc(cf.x, cf.y, cf.z, 0.010f, r1 + 0.005f, 0.006f, 14, 0.008f, M_STEEL);
    V3 D = vsub(cr, cf);
    float Ld = sqrtf(D.x * D.x + D.y * D.y), phi = atan2f(D.y, D.x), beta = acosf((r1 - r2) / Ld);
    float au = phi + beta, al = phi - beta;
    V3 path[200];
    int np = 0;
    for (int i = 0; i <= 20; i++) {
        float a = au + (2 * 3.14159265f - 2 * beta) * i / 20.0f;
        path[np++] = V(cf.x + r1 * cosf(a), cf.y + r1 * sinf(a), cf.z);
    }
    for (int i = 0; i <= 36; i++) {
        float a = al + 2 * beta * i / 36.0f;
        path[np++] = V(cr.x + r2 * cosf(a), cr.y + r2 * sinf(a), cr.z);
    }
    path[np++] = path[0];
    float pr[200];
    for (int i = 0; i < np; i++) pr[i] = 0.0075f;
    tube_r(path, pr, np, 6, M_STEEL, 0);
    V3 nu = V(cosf(al), sinf(al), 0);
    V3 g0 = vadd(cf, vmul(nu, r1 + 0.015f)), g1 = vadd(cr, vmul(nu, r2 + 0.015f));
    V3 gd = vnorm(vsub(g1, g0));
    V3 gp[] = {vadd(g0, vmul(gd, 0.05f)), vadd(g0, vmul(gd, 0.40f)), vadd(vadd(g0, vmul(gd, 0.40f)), vmul(nu, 0.035f)),
               vadd(vadd(g0, vmul(gd, 0.05f)), vmul(nu, 0.035f))};
    for (int i = 0; i < 4; i++) gp[i].z = -0.128f;
    plate(gp, 4, V(0, 0, -1), 0.004f, M_MATTE);
}

static void bike_front_extra(void)
{
    PP fen[] = {{0.322f, -0.056f, M_PAINT}, {0.328f, -0.050f, M_PAINT}, {0.333f, -0.028f, M_PAINT}, {0.334f, 0.0f, M_PAINT}, {0.333f, 0.028f, M_PAINT},
                {0.328f, 0.050f, M_PAINT}, {0.322f, 0.056f, M_PAINT}, {0.318f, 0.048f, M_MATTE}, {0.320f, 0.0f, M_MATTE}, {0.318f, -0.048f, M_MATTE},
                {0.322f, -0.056f, M_MATTE}};
    lathe(V(B_FX, B_FR, 0), V(0, 0, 1), V(1, 0, 0), fen, 11, 28, 0.38f, 2.05f, 1.0f);
    wavy_disc(B_FX, B_FR, -0.063f, 0.068f, 0.135f, 0.007f, 12, 0.005f, M_DISC);
    float ca = 2.55f, cr = 0.112f;
    St cal[] = {stn(B_FX + cr * cosf(ca - 0.3f), B_FR + cr * sinf(ca - 0.3f), -0.066f, 0.026f, 0.026f, 0.024f, 4.0f, M_MATTE),
                stn(B_FX + cr * cosf(ca + 0.3f), B_FR + cr * sinf(ca + 0.3f), -0.066f, 0.026f, 0.026f, 0.024f, 4.0f, M_MATTE)};
    loft(cal, 2, V(0, 0, 1), 1);
}

static void build_bike(void)
{
    bike_wheel(B_FX, B_FR, B_FR, 0.045f, 0.032f);
    bike_wheel(B_RX, B_RR, B_RR, 0.065f, 0.045f);
    bike_front_extra();
    bike_fork();
    bike_bars();
    bike_headlamp();
    bike_tank();
    bike_frame();
    bike_engine();
    bike_exhaust();
    bike_seat_tail();
    bike_rear();
}

static void build_bike_floor(void)
{
    const float e = 3.0f;
    Vtx c[4];
    float xs[4] = {-e, e, e, -e}, zs[4] = {-e, -e, e, e};
    for (int q = 0; q < 4; q++) {
        c[q].p[0] = xs[q]; c[q].p[1] = 0.0f; c[q].p[2] = zs[q];
        c[q].n[0] = 0; c[q].n[1] = 1; c[q].n[2] = 0;
        c[q].uv[0] = c[q].uv[1] = 0;
    }
    quad(c[0], c[1], c[2], c[3], M_BFLOOR);
}

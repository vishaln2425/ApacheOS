/*
 * Procedural studio car rendered on the GPU (PowerVR GE8100 on the tablet via the stock
 * vendor EGL/GLES driver; OpenGL through CGL in the macOS preview). The image is rendered
 * offscreen with 4x MSAA, resolved, and read back so the software UI can composite it.
 */
#include "car3d.h"

#include <dlfcn.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__APPLE__)
#define GL_SILENCE_DEPRECATION
#include <OpenGL/OpenGL.h>
#define CAR3D_GPU 1
#elif defined(__ANDROID__)
#include <EGL/egl.h>
#define CAR3D_GPU 1
#else
#define CAR3D_GPU 0
#endif

#if CAR3D_GPU

typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef unsigned int GLbitfield;
typedef int GLint;
typedef int GLsizei;
typedef float GLfloat;
typedef unsigned char GLboolean;
typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;

#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_ARRAY_BUFFER 0x8892
#define GL_STATIC_DRAW 0x88E4
#define GL_FLOAT 0x1406
#define GL_TRIANGLES 0x0004
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_RENDERBUFFER 0x8D41
#define GL_RGBA8 0x8058
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_DEPTH_BUFFER_BIT 0x0100
#define GL_DEPTH_TEST 0x0B71
#define GL_BLEND 0x0BE2
#define GL_CULL_FACE 0x0B44
#define GL_ONE 1
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_NEAREST 0x2600
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_MAX_SAMPLES 0x8D57
#define GL_RENDERER 0x1F01
#define GL_LEQUAL 0x0203
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_UNSIGNED_SHORT 0x1403
#define GL_PIXEL_PACK_BUFFER 0x88EB
#define GL_STREAM_READ 0x88E1
#define GL_MAP_READ_BIT 0x0001

#define GL_FUNCS(X)                                                                         \
    X(GLuint, CreateShader, (GLenum))                                                       \
    X(void, ShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *))          \
    X(void, CompileShader, (GLuint))                                                        \
    X(void, GetShaderiv, (GLuint, GLenum, GLint *))                                         \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *))                       \
    X(GLuint, CreateProgram, (void))                                                        \
    X(void, AttachShader, (GLuint, GLuint))                                                 \
    X(void, BindAttribLocation, (GLuint, GLuint, const GLchar *))                           \
    X(void, LinkProgram, (GLuint))                                                          \
    X(void, GetProgramiv, (GLuint, GLenum, GLint *))                                        \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *))                      \
    X(void, UseProgram, (GLuint))                                                           \
    X(GLint, GetUniformLocation, (GLuint, const GLchar *))                                  \
    X(void, Uniform3f, (GLint, GLfloat, GLfloat, GLfloat))                                  \
    X(void, UniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat *))                 \
    X(void, GenBuffers, (GLsizei, GLuint *))                                                \
    X(void, BindBuffer, (GLenum, GLuint))                                                   \
    X(void, BufferData, (GLenum, GLsizeiptr, const void *, GLenum))                         \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) \
    X(void, EnableVertexAttribArray, (GLuint))                                              \
    X(void, GenFramebuffers, (GLsizei, GLuint *))                                           \
    X(void, BindFramebuffer, (GLenum, GLuint))                                              \
    X(void, GenRenderbuffers, (GLsizei, GLuint *))                                          \
    X(void, BindRenderbuffer, (GLenum, GLuint))                                             \
    X(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))                        \
    X(void, RenderbufferStorageMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei))    \
    X(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint))                      \
    X(GLenum, CheckFramebufferStatus, (GLenum))                                             \
    X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei))                                     \
    X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))                               \
    X(void, Clear, (GLbitfield))                                                            \
    X(void, Enable, (GLenum))                                                               \
    X(void, Disable, (GLenum))                                                              \
    X(void, DepthFunc, (GLenum))                                                            \
    X(void, DepthMask, (GLboolean))                                                         \
    X(void, BlendFunc, (GLenum, GLenum))                                                    \
    X(void, DrawArrays, (GLenum, GLint, GLsizei))                                           \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *))           \
    X(void, GetIntegerv, (GLenum, GLint *))                                                 \
    X(void, Finish, (void))                                                                 \
    X(void, DrawElements, (GLenum, GLsizei, GLenum, const void *))                          \
    X(const unsigned char *, GetString, (GLenum))

#define DECL(ret, name, args) ret(*name) args;
static struct { GL_FUNCS(DECL) } gl;
#undef DECL

typedef struct {
    float p[3], n[3], m, uv[2];
} Vtx;

enum { M_PAINT = 0, M_GLASS = 1, M_TIRE = 2, M_RIM = 3, M_TRIM = 4, M_FLOOR = 5, M_BODY = 6 };

static Vtx *verts;
static int nverts, cap_verts;
static int floor_verts, body_end;
static unsigned short *indices;
static int nindices, cap_indices;
static GLuint ibo;

static void push_index(int i)
{
    if (nindices == cap_indices) {
        cap_indices = cap_indices ? cap_indices * 2 : 65536;
        indices = realloc(indices, (size_t)cap_indices * sizeof *indices);
    }
    indices[nindices++] = (unsigned short)i;
}

static int fb_w, fb_h, ready, failed;
static GLuint prog, vbo, fbo_ms, fbo_res, rb_col_ms, rb_dep_ms, rb_col_res;
static GLint u_mvp, u_model, u_eye, u_paint;
static unsigned char *readback;
static GLuint pbo[2];
static int pbo_ok, pbo_cur, pbo_primed;
static void *(*p_MapBufferRange)(GLenum, ptrdiff_t, GLsizeiptr, GLbitfield);
static GLboolean (*p_UnmapBuffer)(GLenum);
static uint32_t *image;
static char renderer_name[96] = "none";

#if defined(__APPLE__)
static CGLContextObj cgl_ctx;
#else
static EGLDisplay egl_dpy;
static EGLSurface egl_surf;
static EGLContext egl_ctx;
static EGLBoolean (*p_eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
#endif

/* ---------------------------------------------------------------- geometry */

static void push_vtx(const Vtx *v)
{
    if (nverts == cap_verts) {
        cap_verts = cap_verts ? cap_verts * 2 : 65536;
        verts = realloc(verts, (size_t)cap_verts * sizeof(Vtx));
    }
    verts[nverts++] = *v;
}

static void sub3(float *o, const float *a, const float *b) { o[0] = a[0] - b[0]; o[1] = a[1] - b[1]; o[2] = a[2] - b[2]; }

static void cross3(float *o, const float *a, const float *b)
{
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}

static float norm3(float *v)
{
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-9f) { v[0] /= l; v[1] /= l; v[2] /= l; }
    return l;
}

/* Emits a triangle wound so that it faces along its vertex normals (gl_FrontFacing = outside). */
static void tri(Vtx a, Vtx b, Vtx c)
{
    float e1[3], e2[3], gn[3];
    sub3(e1, b.p, a.p);
    sub3(e2, c.p, a.p);
    cross3(gn, e1, e2);
    if (norm3(gn) < 1e-10f) return;
    float avg = (a.n[0] + b.n[0] + c.n[0]) * gn[0] + (a.n[1] + b.n[1] + c.n[1]) * gn[1] + (a.n[2] + b.n[2] + c.n[2]) * gn[2];
    push_vtx(&a);
    if (avg >= 0) { push_vtx(&b); push_vtx(&c); }
    else { push_vtx(&c); push_vtx(&b); }
}

static void quad(Vtx a, Vtx b, Vtx c, Vtx d, float m)
{
    a.m = b.m = c.m = d.m = m;
    tri(a, b, c);
    tri(a, c, d);
}

static float smooth01(float e0, float e1, float x)
{
    float t = (x - e0) / (e1 - e0);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}

#define HALF_LEN 2.35f
#define HALF_WID 0.93f
#define WHEEL_R 0.365f
#define WHEEL_X_F 1.40f
#define WHEEL_X_R (-1.45f)

static float plan_half_width(float u)
{
    float p = u > 0 ? 4.0f : 5.5f;
    float t = fabsf(u) / HALF_LEN;
    if (t >= 1) return 0.002f;
    float w = HALF_WID * powf(1 - powf(t, p), 1 / p);
    return w < 0.002f ? 0.002f : w;
}

#define ARCH_R 0.47f

static float body_top(float u);

static float body_bottom(float u)
{
    float y = 0.23f + 0.11f * smooth01(1.75f, 2.35f, fabsf(u));
    const float wx[2] = {WHEEL_X_F, WHEEL_X_R};
    for (int k = 0; k < 2; k++) {
        float d = fabsf(u - wx[k]);
        if (d < ARCH_R) y = fmaxf(y, fminf(WHEEL_R + 0.9f * sqrtf(ARCH_R * ARCH_R - d * d), body_top(u) - 0.08f));
    }
    return y;
}

static float body_top(float u)
{
    if (u > 1.0f) {
        float t = (u - 1.0f) / 1.35f;
        return 0.86f - 0.25f * powf(t, 1.6f);
    }
    if (u > -1.7f) return 0.86f + 0.05f * smooth01(1.0f, -1.7f, u);
    float t = (-1.7f - u) / 0.65f;
    return 0.91f - 0.12f * t * t;
}

static float roof_top(float u, float yt)
{
    const float uf = 1.06f, ur1 = 0.10f, ur2 = -0.58f, ub = -1.86f, peak = 1.35f;
    if (u >= uf || u <= ub) return yt;
    if (u > ur1) {
        float t = (uf - u) / (uf - ur1);
        return yt + (peak - yt) * (1 - powf(1 - t, 1.7f));
    }
    if (u > ur2) {
        float t = (ur1 - u) / (ur1 - ur2);
        return peak - 0.02f * t * t;
    }
    float t = (ur2 - u) / (ur2 - ub);
    float y0 = peak - 0.02f;
    return y0 - (y0 - yt) * powf(t, 1.5f);
}

enum { SEG_BOTTOM, SEG_CORNER, SEG_SIDE, SEG_SHOULDER, SEG_DECK, SEG_GH_SIDE, SEG_ROOF };
static const int seg_count[7] = {5, 4, 12, 6, 3, 8, 7};
#define NR 45
#define NS 132

static void ring(float u, float *zs, float *ys, int *seg)
{
    float W = plan_half_width(u);
    float yb = body_bottom(u), yt = body_top(u);
    if (yt < yb + 0.08f) yt = yb + 0.08f;
    float rb = fminf(fminf(0.10f, W * 0.5f), (yt - yb) * 0.3f), rt = fminf(0.13f, W * 0.5f);
    float z0 = W * 0.95f;
    float yr = roof_top(u, yt);
    float gh = smooth01(0.0f, 0.10f, yr - yt);
    float wg = 0.80f * W;
    float wr = wg * (1.0f - 0.22f * gh);
    int k = 0;

    zs[k] = 0; ys[k] = yb; seg[k++] = SEG_BOTTOM;
    for (int i = 1; i < seg_count[SEG_BOTTOM]; i++) {
        float t = (float)i / (seg_count[SEG_BOTTOM] - 1);
        zs[k] = t * (z0 - rb); ys[k] = yb; seg[k++] = SEG_BOTTOM;
    }
    for (int i = 1; i <= seg_count[SEG_CORNER]; i++) {
        float a = -1.5707963f + 1.5707963f * i / seg_count[SEG_CORNER];
        zs[k] = z0 - rb + rb * cosf(a); ys[k] = yb + rb + rb * sinf(a); seg[k++] = SEG_CORNER;
    }
    for (int i = 1; i <= seg_count[SEG_SIDE]; i++) {
        float t = (float)i / seg_count[SEG_SIDE];
        zs[k] = z0 + (W - z0) * (1 - (1 - t) * (1 - t));
        ys[k] = (yb + rb) + ((yt - rt) - (yb + rb)) * t;
        seg[k++] = SEG_SIDE;
    }
    for (int i = 1; i <= seg_count[SEG_SHOULDER]; i++) {
        float a = 1.5707963f * i / seg_count[SEG_SHOULDER];
        zs[k] = W - rt + rt * cosf(a); ys[k] = yt - rt + rt * sinf(a); seg[k++] = SEG_SHOULDER;
    }
    float zsh = W - rt;
    for (int i = 1; i <= seg_count[SEG_DECK]; i++) {
        float t = (float)i / seg_count[SEG_DECK];
        float z = zsh + (wg - zsh) * t;
        zs[k] = z; ys[k] = yt + 0.035f * t; seg[k++] = SEG_DECK;
    }
    float yg0 = yt + 0.035f;
    float ytop = fmaxf(yr, yg0);
    for (int i = 1; i <= seg_count[SEG_GH_SIDE]; i++) {
        float t = (float)i / seg_count[SEG_GH_SIDE];
        zs[k] = wg + (wr - wg) * t + 0.035f * sinf(3.14159f * t) * gh;
        ys[k] = yg0 + (ytop - yg0) * t;
        seg[k++] = SEG_GH_SIDE;
    }
    float crown = 0.035f + 0.015f * gh;
    for (int i = 1; i <= seg_count[SEG_ROOF]; i++) {
        float t = (float)i / seg_count[SEG_ROOF];
        float z = wr * (1 - t);
        float q = wr > 1e-4f ? z / wr : 0;
        zs[k] = z; ys[k] = ytop + crown * (1 - q * q); seg[k++] = SEG_ROOF;
    }
}

static void build_body(void)
{
    static float G[NS][NR][3];
    static int SEG[NR];
    static float N[NS][NR][3];
    static float U[NS], GH[NS];
    float zs[NR], ys[NR];
    for (int i = 0; i < NS; i++) {
        float s = -1.0f + 2.0f * i / (NS - 1);
        float u = HALF_LEN * sinf(s * 1.5707963f);
        U[i] = u;
        ring(u, zs, ys, SEG);
        GH[i] = roof_top(u, body_top(u)) - body_top(u);
        for (int j = 0; j < NR; j++) { G[i][j][0] = u; G[i][j][1] = ys[j]; G[i][j][2] = zs[j]; }
    }
    for (int i = 0; i < NS; i++)
        for (int j = 0; j < NR; j++) {
            int i0 = i > 0 ? i - 1 : i, i1 = i < NS - 1 ? i + 1 : i;
            int j0 = j > 0 ? j - 1 : j, j1 = j < NR - 1 ? j + 1 : j;
            float du[3], dv[3], n[3];
            sub3(du, G[i1][j], G[i0][j]);
            sub3(dv, G[i][j1], G[i][j0]);
            cross3(n, du, dv);
            if (norm3(n) < 1e-8f) { n[0] = U[i] > 0 ? 1.0f : -1.0f; n[1] = 0; n[2] = 0; }
            if (j == 0 || j == NR - 1) { n[2] = 0; norm3(n); }
            if (i == 0 || i == NS - 1) {
                float ex = U[i] > 0 ? 1.0f : -1.0f;
                n[0] = 0.85f * ex + 0.15f * n[0]; n[2] *= 0.15f; norm3(n);
            }
            memcpy(N[i][j], n, sizeof n);
        }

    for (int side = 1; side >= -1; side -= 2) {
        int base = nverts;
        for (int i = 0; i < NS; i++)
            for (int j = 0; j < NR; j++) {
                Vtx v;
                v.p[0] = G[i][j][0]; v.p[1] = G[i][j][1]; v.p[2] = G[i][j][2] * side;
                v.n[0] = N[i][j][0]; v.n[1] = N[i][j][1]; v.n[2] = N[i][j][2] * side;
                v.m = M_BODY;
                v.uv[0] = (float)j;
                v.uv[1] = GH[i] > 0.08f ? 1.0f : 0.0f;
                push_vtx(&v);
            }
        for (int i = 0; i < NS - 1; i++)
            for (int j = 0; j < NR - 1; j++) {
                int a = base + i * NR + j, b = a + NR, c = b + 1, d = a + 1;
                if (side > 0) { push_index(a); push_index(b); push_index(c); push_index(a); push_index(c); push_index(d); }
                else { push_index(a); push_index(c); push_index(b); push_index(a); push_index(d); push_index(c); }
            }
    }
}

static void build_wheel(float xc, float side)
{
    static const float prof[][3] = {
        {0.000f, -0.125f, M_TRIM}, {0.230f, -0.125f, M_TIRE}, {0.310f, -0.123f, M_TIRE},
        {0.348f, -0.112f, M_TIRE}, {0.362f, -0.088f, M_TIRE}, {0.365f, 0.000f, M_TIRE},
        {0.362f, 0.088f, M_TIRE}, {0.348f, 0.112f, M_TIRE}, {0.312f, 0.124f, M_TIRE},
        {0.276f, 0.128f, M_RIM}, {0.262f, 0.124f, M_RIM}, {0.250f, 0.108f, M_RIM},
        {0.160f, 0.096f, M_RIM}, {0.060f, 0.102f, M_RIM}, {0.000f, 0.106f, M_RIM},
    };
    const int np = (int)(sizeof prof / sizeof prof[0]);
    const int na = 40;
    float zc = (plan_half_width(xc) - 0.145f) * side;
    float pn[16][2];
    for (int k = 0; k < np; k++) {
        float nr = 0, nz = 0;
        for (int d = -1; d <= 0; d++) {
            int a = k + d, b = k + d + 1;
            if (a < 0 || b >= np) continue;
            float dr = prof[b][0] - prof[a][0], dz = prof[b][1] - prof[a][1];
            float l = sqrtf(dr * dr + dz * dz);
            if (l < 1e-6f) continue;
            nr += dz / l; nz += -dr / l;
        }
        float l = sqrtf(nr * nr + nz * nz);
        pn[k][0] = l > 0 ? nr / l : 0;
        pn[k][1] = l > 0 ? nz / l : 1;
    }
    for (int k = 0; k < np - 1; k++)
        for (int a = 0; a < na; a++) {
            Vtx v[4];
            int kk[4] = {k, k + 1, k + 1, k};
            int aa[4] = {a, a, a + 1, a + 1};
            for (int q = 0; q < 4; q++) {
                float ang = 6.2831853f * aa[q] / na;
                float r = prof[kk[q]][0], zl = prof[kk[q]][1];
                float c = cosf(ang), s = sinf(ang);
                v[q].p[0] = xc + r * c;
                v[q].p[1] = WHEEL_R + r * s;
                v[q].p[2] = zc + side * zl;
                v[q].n[0] = pn[kk[q]][0] * c;
                v[q].n[1] = pn[kk[q]][0] * s;
                v[q].n[2] = side * pn[kk[q]][1];
                v[q].uv[0] = r * c / 0.262f;
                v[q].uv[1] = r * s / 0.262f;
            }
            quad(v[0], v[1], v[2], v[3], prof[k + 1][2]);
        }
}

static void build_floor(void)
{
    const float e = 5.0f;
    Vtx c[4];
    float xs[4] = {-e, e, e, -e}, zs[4] = {-e, -e, e, e};
    for (int q = 0; q < 4; q++) {
        c[q].p[0] = xs[q]; c[q].p[1] = 0.0f; c[q].p[2] = zs[q];
        c[q].n[0] = 0; c[q].n[1] = 1; c[q].n[2] = 0;
        c[q].uv[0] = c[q].uv[1] = 0;
    }
    quad(c[0], c[1], c[2], c[3], M_FLOOR);
}

/* ---------------------------------------------------------------- shaders */

static const char *vs_src =
    "attribute vec3 aPos; attribute vec3 aNrm; attribute float aMat; attribute vec2 aUV;\n"
    "uniform mat4 uMVP; uniform mat4 uModel;\n"
    "varying vec3 vObj; varying vec3 vN; varying vec3 vW; varying float vMat; varying vec2 vUV;\n"
    "void main() {\n"
    "  vObj = aPos; vW = (uModel * vec4(aPos, 1.0)).xyz; vN = (uModel * vec4(aNrm, 0.0)).xyz;\n"
    "  vMat = aMat; vUV = aUV; gl_Position = uMVP * vec4(aPos, 1.0);\n"
    "}\n";

static const char *fs_src =
    "varying vec3 vObj; varying vec3 vN; varying vec3 vW; varying float vMat; varying vec2 vUV;\n"
    "uniform vec3 uEye; uniform vec3 uPaint;\n"
    "vec3 env(vec3 d) {\n"
    "  float up = d.y;\n"
    "  vec3 c = mix(vec3(0.010, 0.012, 0.016), vec3(0.10, 0.11, 0.13), smoothstep(-0.05, 0.7, up));\n"
    "  c += vec3(0.85, 0.9, 1.0) * 0.6 * exp(-abs(up - 0.02) * 22.0);\n"
    "  float top = smoothstep(0.50, 0.70, up);\n"
    "  float strip = smoothstep(0.30, 0.22, abs(d.z)) + smoothstep(0.09, 0.05, abs(abs(d.z) - 0.58));\n"
    "  c += vec3(2.8) * top * min(strip, 1.0);\n"
    "  float az = atan(d.x, d.z);\n"
    "  float side = smoothstep(0.16, 0.08, abs(abs(az) - 1.75)) * smoothstep(-0.05, 0.12, up) * smoothstep(0.65, 0.35, up);\n"
    "  c += vec3(1.5, 1.55, 1.6) * side;\n"
    "  c = mix(c, vec3(0.010), smoothstep(-0.02, -0.20, up));\n"
    "  return c;\n"
    "}\n"
    "void main() {\n"
    "  int m = int(vMat + 0.5);\n"
    "  vec3 p = vObj;\n"
    "  if (m == 5) {\n"
    "    vec2 q = vec2(p.x + 0.03, p.z);\n"
    "    vec2 dq = abs(q) - vec2(2.10, 0.74);\n"
    "    float d = length(max(dq, 0.0)) + min(max(dq.x, dq.y), 0.0) - 0.22;\n"
    "    float a = 0.80 * (1.0 - smoothstep(-0.45, 0.85, d));\n"
    "    vec2 s = vec2(1.0, 1.7);\n"
    "    float w = 0.0;\n"
    "    w = max(w, 1.0 - smoothstep(0.02, 0.42, length((q - vec2(1.40, 0.76)) * s)));\n"
    "    w = max(w, 1.0 - smoothstep(0.02, 0.42, length((q - vec2(1.40, -0.77)) * s)));\n"
    "    w = max(w, 1.0 - smoothstep(0.02, 0.42, length((q - vec2(-1.45, 0.78)) * s)));\n"
    "    w = max(w, 1.0 - smoothstep(0.02, 0.42, length((q - vec2(-1.45, -0.78)) * s)));\n"
    "    a = max(a, 0.92 * w);\n"
    "    a *= 1.0 - smoothstep(3.0, 4.6, length(q));\n"
    "    gl_FragColor = vec4(0.0, 0.0, 0.0, a);\n"
    "    return;\n"
    "  }\n"
    "  if (m == 6) {\n"
    "    float jf = vUV.x;\n"
    "    bool gh = vUV.y > 0.5;\n"
    "    m = 0;\n"
    "    if (jf <= 8.0) m = 4;\n"
    "    else if (jf > 29.0 && jf <= 37.0 && gh) {\n"
    "      if (p.x > -0.30 && p.x < -0.18) m = 4;\n"
    "      else if (p.x > -1.50 && p.x < 0.97) m = 1;\n"
    "    } else if (jf > 37.0 && gh && (p.x > 0.14 || p.x < -0.76)) {\n"
    "      m = jf <= 38.0 ? 4 : 1;\n"
    "    }\n"
    "  }\n"
    "  bool body = (m == 0 || m == 4);\n"
    "  float az = abs(p.z);\n"
    
    "  if (!gl_FrontFacing) { gl_FragColor = vec4(0.006, 0.006, 0.008, 1.0); return; }\n"
    "  vec3 emis = vec3(0.0);\n"
    "  if (body && p.x > 1.98 && p.y > 0.53 && p.y < 0.625 && az > 0.40 && az < 0.82) {\n"
    "    m = 4;\n"
    "    float ly = 0.592 + 0.05 * (az - 0.40);\n"
    "    if (abs(p.y - ly) < 0.0095) emis = vec3(2.4, 2.6, 3.0);\n"
    "    if (az > 0.71 && az < 0.79 && p.y > 0.545 && p.y < ly - 0.02) emis = vec3(0.9, 1.0, 1.15);\n"
    "  }\n"
    "  if (body && p.x < -2.05 && p.y > 0.735 && p.y < 0.79) {\n"
    "    m = 4; emis = vec3(2.6, 0.12, 0.08) * (0.55 + 0.45 * smoothstep(0.25, 0.75, az));\n"
    "  }\n"
    "  if (body && p.x > 2.05 && p.y < 0.43) m = 4;\n"
    "  if (body && p.x < -2.0 && p.y < 0.40) m = 4;\n"
    "  vec3 n = normalize(vN);\n"
    "  vec3 v = normalize(uEye - vW);\n"
    "  vec3 r = reflect(-v, n);\n"
    "  vec3 L = normalize(vec3(-0.35, 0.85, 0.45));\n"
    "  float cv = clamp(dot(n, v), 0.0, 1.0);\n"
    "  float fr = pow(1.0 - cv, 5.0);\n"
    "  vec3 amb = mix(vec3(0.025), vec3(0.20, 0.21, 0.23), n.y * 0.5 + 0.5);\n"
    "  float dif = max(dot(n, L), 0.0);\n"
    "  vec3 er = env(r);\n"
    "  vec3 col;\n"
    "  if (m == 0) {\n"
    "    col = uPaint * (amb + 0.85 * dif) + uPaint * er * 0.55 + (0.045 + 0.955 * fr) * er\n"
    "        + vec3(1.0) * pow(max(dot(r, L), 0.0), 350.0) * 2.5;\n"
    "  } else if (m == 1) {\n"
    "    col = vec3(0.006, 0.008, 0.012) + (0.05 + 0.95 * fr) * er * 0.95;\n"
    "  } else if (m == 4) {\n"
    "    col = vec3(0.012) * (amb + dif) + (0.04 + 0.96 * fr) * er * 0.65;\n"
    "  } else if (m == 2) {\n"
    "    col = vec3(0.028) * (amb * 2.0 + dif) + 0.025 * er;\n"
    "  } else {\n"
    "    float rr = length(vUV);\n"
    "    float ang = atan(vUV.y, vUV.x);\n"
    "    float sp = cos(ang * 10.0);\n"
    "    float spoke = smoothstep(0.50 + 0.30 * rr, 0.60 + 0.30 * rr, sp);\n"
    "    float metal = max(spoke, max(1.0 - smoothstep(0.22, 0.25, rr), smoothstep(0.88, 0.91, rr)));\n"
    "    vec3 mc = vec3(0.20, 0.21, 0.23) * (amb + 0.6 * dif) + er * vec3(0.46, 0.48, 0.52);\n"
    "    vec3 gc = vec3(0.035) * (amb + dif);\n"
    "    col = mix(gc, mc, metal);\n"
    "  }\n"
    "  col = col * 1.15 + emis;\n"
    "  col = (col * (2.51 * col + 0.03)) / (col * (2.43 * col + 0.59) + 0.14);\n"
    "  col = pow(clamp(col, 0.0, 1.0), vec3(1.0 / 2.2));\n"
    "  gl_FragColor = vec4(col, 1.0);\n"
    "}\n";

/* ---------------------------------------------------------------- GL setup */

static void *get_proc(void *lib, const char *name)
{
    void *p = lib ? dlsym(lib, name) : NULL;
#if defined(__APPLE__)
    if (!p) p = dlsym(RTLD_DEFAULT, name);
#else
    static void *(*egl_proc)(const char *);
    if (!egl_proc) egl_proc = (void *(*)(const char *))dlsym(RTLD_DEFAULT, "eglGetProcAddress");
    if (!p && egl_proc) p = egl_proc(name);
#endif
    return p;
}

static int load_gl(void *lib)
{
#define LOAD(ret, name, args)                                       \
    gl.name = (ret(*) args)get_proc(lib, "gl" #name);               \
    if (!gl.name) { fprintf(stderr, "car3d: missing gl" #name "\n"); return -1; }
    GL_FUNCS(LOAD)
#undef LOAD
    return 0;
}

static int create_context(void)
{
#if defined(__APPLE__)
    CGLPixelFormatAttribute attrs[] = {kCGLPFAAccelerated, kCGLPFAAllowOfflineRenderers, (CGLPixelFormatAttribute)0};
    CGLPixelFormatObj pf;
    GLint npf = 0;
    if (CGLChoosePixelFormat(attrs, &pf, &npf) != kCGLNoError || !pf) return -1;
    CGLError e = CGLCreateContext(pf, NULL, &cgl_ctx);
    CGLDestroyPixelFormat(pf);
    if (e != kCGLNoError) return -1;
    CGLSetCurrentContext(cgl_ctx);
    return load_gl(NULL);
#else
    void *le = dlopen("/vendor/lib/egl/libEGL_mtk.so", RTLD_NOW | RTLD_GLOBAL);
    void *lg = dlopen("/vendor/lib/egl/libGLESv2_mtk.so", RTLD_NOW | RTLD_GLOBAL);
    if (!le || !lg) { fprintf(stderr, "car3d: vendor GPU driver not found (%s)\n", dlerror()); return -1; }
    EGLDisplay (*GetDisplay)(EGLNativeDisplayType) = dlsym(le, "eglGetDisplay");
    EGLBoolean (*Initialize)(EGLDisplay, EGLint *, EGLint *) = dlsym(le, "eglInitialize");
    EGLBoolean (*ChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *) = dlsym(le, "eglChooseConfig");
    EGLSurface (*CreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *) = dlsym(le, "eglCreatePbufferSurface");
    EGLContext (*CreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *) = dlsym(le, "eglCreateContext");
    p_eglMakeCurrent = dlsym(le, "eglMakeCurrent");
    if (!GetDisplay || !Initialize || !ChooseConfig || !CreatePbufferSurface || !CreateContext || !p_eglMakeCurrent) return -1;
    egl_dpy = GetDisplay(EGL_DEFAULT_DISPLAY);
    if (!Initialize(egl_dpy, NULL, NULL)) return -1;
    const EGLint cfg_attr[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                               EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    if (!ChooseConfig(egl_dpy, cfg_attr, &cfg, 1, &n) || n < 1) return -1;
    const EGLint pb_attr[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    egl_surf = CreatePbufferSurface(egl_dpy, cfg, pb_attr);
    const EGLint ctx_attr[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    egl_ctx = CreateContext(egl_dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (egl_surf == EGL_NO_SURFACE || egl_ctx == EGL_NO_CONTEXT) return -1;
    if (!p_eglMakeCurrent(egl_dpy, egl_surf, egl_surf, egl_ctx)) return -1;
    return load_gl(lg);
#endif
}

static void make_current(void)
{
#if defined(__APPLE__)
    CGLSetCurrentContext(cgl_ctx);
#else
    p_eglMakeCurrent(egl_dpy, egl_surf, egl_surf, egl_ctx);
#endif
}

static GLuint compile(GLenum type, const char *src)
{
#if defined(__APPLE__)
    const char *hdr = "#version 120\n";
#else
    const char *hdr = "#version 100\nprecision highp float;\n";
#endif
    const char *parts[2] = {hdr, src};
    GLuint s = gl.CreateShader(type);
    gl.ShaderSource(s, 2, parts, NULL);
    gl.CompileShader(s);
    GLint ok = 0;
    gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        gl.GetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "car3d: shader error: %s\n", log);
        return 0;
    }
    return s;
}

int car3d_init(int w, int h)
{
    if (ready) return 0;
    if (failed) return -1;
    failed = 1;
    if (create_context() < 0) return -1;

    GLuint vs = compile(GL_VERTEX_SHADER, vs_src), fs = compile(GL_FRAGMENT_SHADER, fs_src);
    if (!vs || !fs) return -1;
    prog = gl.CreateProgram();
    gl.AttachShader(prog, vs);
    gl.AttachShader(prog, fs);
    gl.BindAttribLocation(prog, 0, "aPos");
    gl.BindAttribLocation(prog, 1, "aNrm");
    gl.BindAttribLocation(prog, 2, "aMat");
    gl.BindAttribLocation(prog, 3, "aUV");
    gl.LinkProgram(prog);
    GLint ok = 0;
    gl.GetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        gl.GetProgramInfoLog(prog, sizeof log, NULL, log);
        fprintf(stderr, "car3d: link error: %s\n", log);
        return -1;
    }
    u_mvp = gl.GetUniformLocation(prog, "uMVP");
    u_model = gl.GetUniformLocation(prog, "uModel");
    u_eye = gl.GetUniformLocation(prog, "uEye");
    u_paint = gl.GetUniformLocation(prog, "uPaint");

    nverts = 0;
    build_floor();
    floor_verts = nverts;
    build_body();
    body_end = nverts;
    build_wheel(WHEEL_X_F, 1.0f);
    build_wheel(WHEEL_X_F, -1.0f);
    build_wheel(WHEEL_X_R, 1.0f);
    build_wheel(WHEEL_X_R, -1.0f);
    gl.GenBuffers(1, &vbo);
    gl.BindBuffer(GL_ARRAY_BUFFER, vbo);
    gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)nverts * (GLsizeiptr)sizeof(Vtx), verts, GL_STATIC_DRAW);
    gl.GenBuffers(1, &ibo);
    gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
    gl.BufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)nindices * (GLsizeiptr)sizeof *indices, indices, GL_STATIC_DRAW);
    free(verts);
    free(indices);
    verts = NULL;
    indices = NULL;
    cap_verts = cap_indices = 0;

    fb_w = w;
    fb_h = h;
    GLint max_samples = 0;
    gl.GetIntegerv(GL_MAX_SAMPLES, &max_samples);
    int samples = max_samples >= 4 ? 4 : max_samples;
    gl.GenFramebuffers(1, &fbo_ms);
    gl.GenRenderbuffers(1, &rb_col_ms);
    gl.GenRenderbuffers(1, &rb_dep_ms);
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo_ms);
    gl.BindRenderbuffer(GL_RENDERBUFFER, rb_col_ms);
    gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, w, h);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb_col_ms);
    gl.BindRenderbuffer(GL_RENDERBUFFER, rb_dep_ms);
    gl.RenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT24, w, h);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rb_dep_ms);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "car3d: MSAA framebuffer incomplete\n");
        return -1;
    }
    gl.GenFramebuffers(1, &fbo_res);
    gl.GenRenderbuffers(1, &rb_col_res);
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo_res);
    gl.BindRenderbuffer(GL_RENDERBUFFER, rb_col_res);
    gl.RenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rb_col_res);
    if (gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return -1;

    readback = malloc((size_t)w * h * 4);
#if !defined(__APPLE__)
    p_MapBufferRange = get_proc(NULL, "glMapBufferRange");
    p_UnmapBuffer = get_proc(NULL, "glUnmapBuffer");
    if (p_MapBufferRange && p_UnmapBuffer && !getenv("CAR3D_SYNC_READ")) {
        gl.GenBuffers(2, pbo);
        for (int i = 0; i < 2; i++) {
            gl.BindBuffer(GL_PIXEL_PACK_BUFFER, pbo[i]);
            gl.BufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)w * h * 4, NULL, GL_STREAM_READ);
        }
        gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        pbo_ok = 1;
    }
#endif
    image = malloc((size_t)w * h * 4);
    snprintf(renderer_name, sizeof renderer_name, "%s", (const char *)gl.GetString(GL_RENDERER));
    fprintf(stderr, "car3d: %s, %d vertices, %d triangles, %dx MSAA, %dx%d\n", renderer_name, nverts,
            (nindices + (nverts - body_end) + floor_verts) / 3, samples, w, h);
    failed = 0;
    ready = 1;
    return 0;
}

/* ---------------------------------------------------------------- render */

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static void mat_mul(float *o, const float *a, const float *b)
{
    float r[16];
    for (int c = 0; c < 4; c++)
        for (int k = 0; k < 4; k++)
            r[c * 4 + k] = a[k] * b[c * 4] + a[4 + k] * b[c * 4 + 1] + a[8 + k] * b[c * 4 + 2] + a[12 + k] * b[c * 4 + 3];
    memcpy(o, r, sizeof r);
}

static void convert_rgba(const unsigned char *rgba)
{
    for (int y = 0; y < fb_h; y++) {
        const uint32_t *src = (const uint32_t *)(rgba + (size_t)(fb_h - 1 - y) * fb_w * 4);
        uint32_t *dst = image + (size_t)y * fb_w;
        for (int x = 0; x < fb_w; x++) {
            uint32_t p = src[x];
            dst[x] = (p & 0xFF00FF00u) | ((p & 0xFFu) << 16) | ((p >> 16) & 0xFFu);
        }
    }
}

static int read_async(void)
{
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, pbo[pbo_cur]);
    gl.ReadPixels(0, 0, fb_w, fb_h, GL_RGBA, GL_UNSIGNED_BYTE, (void *)0);
    int take = pbo_primed ? pbo_cur ^ 1 : pbo_cur;
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, pbo[take]);
    const unsigned char *mapped = p_MapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)fb_w * fb_h * 4, GL_MAP_READ_BIT);
    if (mapped) convert_rgba(mapped);
    p_UnmapBuffer(GL_PIXEL_PACK_BUFFER);
    gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    pbo_cur ^= 1;
    pbo_primed = 1;
    return mapped != NULL;
}

const uint32_t *car3d_render(float yaw_deg, float pitch_deg, int async)
{
    if (!ready) return NULL;
    make_current();

    float yaw = yaw_deg * 3.14159265f / 180.0f, pitch = pitch_deg * 3.14159265f / 180.0f;
    float cy = cosf(yaw), sy = sinf(yaw);
    float model[16] = {cy, 0, -sy, 0, 0, 1, 0, 0, sy, 0, cy, 0, 0, 0, 0, 1};

    const float dist = 8.3f, tgt_y = 0.60f;
    float eye[3] = {0, tgt_y + dist * sinf(pitch), dist * cosf(pitch)};
    float f[3] = {0 - eye[0], tgt_y - eye[1], 0 - eye[2]};
    norm3(f);
    float up[3] = {0, 1, 0}, s[3], u[3];
    cross3(s, f, up);
    norm3(s);
    cross3(u, s, f);
    float view[16] = {s[0], u[0], -f[0], 0, s[1], u[1], -f[1], 0, s[2], u[2], -f[2], 0,
                      -(s[0] * eye[0] + s[1] * eye[1] + s[2] * eye[2]),
                      -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]),
                      (f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2]), 1};
    float aspect = (float)fb_w / fb_h, fov = 26.0f * 3.14159265f / 180.0f;
    float ft = 1.0f / tanf(fov * 0.5f), zn = 2.0f, zf = 30.0f;
    float proj[16] = {ft / aspect, 0, 0, 0, 0, ft, 0, 0, 0, 0, (zf + zn) / (zn - zf), -1, 0, 0, 2 * zf * zn / (zn - zf), 0};
    float vm[16], mvp[16];
    mat_mul(vm, view, model);
    mat_mul(mvp, proj, vm);

    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo_ms);
    gl.Viewport(0, 0, fb_w, fb_h);
    gl.ClearColor(0, 0, 0, 0);
    gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    gl.Disable(GL_CULL_FACE);
    gl.Enable(GL_DEPTH_TEST);
    gl.DepthFunc(GL_LEQUAL);
    gl.UseProgram(prog);
    gl.UniformMatrix4fv(u_mvp, 1, 0, mvp);
    gl.UniformMatrix4fv(u_model, 1, 0, model);
    gl.Uniform3f(u_eye, eye[0], eye[1], eye[2]);
    gl.Uniform3f(u_paint, 0.016f, 0.050f, 0.165f);
    gl.BindBuffer(GL_ARRAY_BUFFER, vbo);
    gl.VertexAttribPointer(0, 3, GL_FLOAT, 0, sizeof(Vtx), (const void *)offsetof(Vtx, p));
    gl.VertexAttribPointer(1, 3, GL_FLOAT, 0, sizeof(Vtx), (const void *)offsetof(Vtx, n));
    gl.VertexAttribPointer(2, 1, GL_FLOAT, 0, sizeof(Vtx), (const void *)offsetof(Vtx, m));
    gl.VertexAttribPointer(3, 2, GL_FLOAT, 0, sizeof(Vtx), (const void *)offsetof(Vtx, uv));
    for (int i = 0; i < 4; i++) gl.EnableVertexAttribArray((GLuint)i);

    static int prof = -1;
    if (prof < 0) prof = getenv("CAR3D_PROFILE") != NULL;
    double t0 = prof ? now_ms() : 0;
    gl.Enable(GL_BLEND);
    gl.BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    gl.DepthMask(0);
    gl.DrawArrays(GL_TRIANGLES, 0, floor_verts);
    gl.DepthMask(1);
    gl.Disable(GL_BLEND);
    gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
    gl.DrawElements(GL_TRIANGLES, nindices, GL_UNSIGNED_SHORT, (const void *)0);
    gl.DrawArrays(GL_TRIANGLES, body_end, nverts - body_end);

    double t1 = 0, t2 = 0;
    if (prof) { gl.Finish(); t1 = now_ms(); }
    gl.BindFramebuffer(GL_READ_FRAMEBUFFER, fbo_ms);
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_res);
    gl.BlitFramebuffer(0, 0, fb_w, fb_h, 0, 0, fb_w, fb_h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo_res);
    if (prof) { gl.Finish(); t2 = now_ms(); }
    int done = 0;
    if (pbo_ok && async) done = read_async();
    if (!done) {
        pbo_primed = 0;
        gl.ReadPixels(0, 0, fb_w, fb_h, GL_RGBA, GL_UNSIGNED_BYTE, readback);
        convert_rgba(readback);
    }
    if (prof) {
        static int n;
        static double sd, sb, sr;
        double t3 = now_ms();
        sd += t1 - t0; sb += t2 - t1; sr += t3 - t2;
        if (++n == 60) {
            fprintf(stderr, "car3d profile: draw %.1f ms, resolve %.1f ms, readback %.1f ms\n", sd / n, sb / n, sr / n);
            n = 0; sd = sb = sr = 0;
        }
    }
    return image;
}

const char *car3d_renderer(void) { return renderer_name; }

#else

int car3d_init(int w, int h)
{
    (void)w; (void)h;
    return -1;
}

const uint32_t *car3d_render(float yaw_deg, float pitch_deg, int async)
{
    (void)yaw_deg; (void)pitch_deg; (void)async;
    return NULL;
}

const char *car3d_renderer(void) { return "none"; }

#endif

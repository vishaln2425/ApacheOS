/*
 * gpu-probe: proves the PowerVR GE8100 works under ApacheOS.
 * Built against bionic (Android NDK, API 28) and run through /system/bin/linker,
 * it loads the stock vendor EGL/GLES driver directly (no SurfaceFlinger, no
 * Android init), renders a lit spinning cube into an offscreen pbuffer, reports
 * the renderer string and frame rate, and can blit the result onto /dev/fb0.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <GLES2/gl2.h>

#define EGL_LIB "/vendor/lib/egl/libEGL_mtk.so"
#define GLES_LIB "/vendor/lib/egl/libGLESv2_mtk.so"

typedef struct {
    EGLDisplay (*GetDisplay)(EGLNativeDisplayType);
    EGLBoolean (*Initialize)(EGLDisplay, EGLint *, EGLint *);
    const char *(*QueryString)(EGLDisplay, EGLint);
    EGLBoolean (*ChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
    EGLSurface (*CreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *);
    EGLContext (*CreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *);
    EGLBoolean (*MakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
    EGLint (*GetError)(void);
    EGLBoolean (*Terminate)(EGLDisplay);
    EGLBoolean (*GetConfigs)(EGLDisplay, EGLConfig *, EGLint, EGLint *);
    EGLBoolean (*GetConfigAttrib)(EGLDisplay, EGLConfig, EGLint, EGLint *);
} Egl;

typedef struct {
    const GLubyte *(*GetString)(GLenum);
    GLuint (*CreateShader)(GLenum);
    void (*ShaderSource)(GLuint, GLsizei, const GLchar *const *, const GLint *);
    void (*CompileShader)(GLuint);
    void (*GetShaderiv)(GLuint, GLenum, GLint *);
    void (*GetShaderInfoLog)(GLuint, GLsizei, GLsizei *, GLchar *);
    GLuint (*CreateProgram)(void);
    void (*AttachShader)(GLuint, GLuint);
    void (*BindAttribLocation)(GLuint, GLuint, const GLchar *);
    void (*LinkProgram)(GLuint);
    void (*UseProgram)(GLuint);
    GLint (*GetUniformLocation)(GLuint, const GLchar *);
    void (*UniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat *);
    void (*VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void *);
    void (*EnableVertexAttribArray)(GLuint);
    void (*Viewport)(GLint, GLint, GLsizei, GLsizei);
    void (*ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
    void (*Clear)(GLbitfield);
    void (*Enable)(GLenum);
    void (*DrawArrays)(GLenum, GLint, GLsizei);
    void (*Finish)(void);
    void (*ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);
    GLenum (*GetError)(void);
    void (*GenFramebuffers)(GLsizei, GLuint *);
    void (*BindFramebuffer)(GLenum, GLuint);
    void (*GenTextures)(GLsizei, GLuint *);
    void (*BindTexture)(GLenum, GLuint);
    void (*TexParameteri)(GLenum, GLenum, GLint);
    void (*TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
    void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    void (*GenRenderbuffers)(GLsizei, GLuint *);
    void (*BindRenderbuffer)(GLenum, GLuint);
    void (*RenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
    void (*FramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
    GLenum (*CheckFramebufferStatus)(GLenum);
} Gl;

static Egl egl;
static Gl gl;

static void *must_sym(void *lib, const char *name)
{
    void *p = dlsym(lib, name);
    if (!p) {
        fprintf(stderr, "missing symbol %s: %s\n", name, dlerror());
        exit(2);
    }
    return p;
}

static void load_driver(void)
{
    void *le = dlopen(EGL_LIB, RTLD_NOW | RTLD_GLOBAL);
    if (!le) { fprintf(stderr, "dlopen %s: %s\n", EGL_LIB, dlerror()); exit(2); }
    void *lg = dlopen(GLES_LIB, RTLD_NOW | RTLD_GLOBAL);
    if (!lg) { fprintf(stderr, "dlopen %s: %s\n", GLES_LIB, dlerror()); exit(2); }

    egl.GetDisplay = must_sym(le, "eglGetDisplay");
    egl.Initialize = must_sym(le, "eglInitialize");
    egl.QueryString = must_sym(le, "eglQueryString");
    egl.ChooseConfig = must_sym(le, "eglChooseConfig");
    egl.CreatePbufferSurface = must_sym(le, "eglCreatePbufferSurface");
    egl.CreateContext = must_sym(le, "eglCreateContext");
    egl.MakeCurrent = must_sym(le, "eglMakeCurrent");
    egl.GetError = must_sym(le, "eglGetError");
    egl.Terminate = must_sym(le, "eglTerminate");
    egl.GetConfigs = must_sym(le, "eglGetConfigs");
    egl.GetConfigAttrib = must_sym(le, "eglGetConfigAttrib");

    gl.GetString = must_sym(lg, "glGetString");
    gl.CreateShader = must_sym(lg, "glCreateShader");
    gl.ShaderSource = must_sym(lg, "glShaderSource");
    gl.CompileShader = must_sym(lg, "glCompileShader");
    gl.GetShaderiv = must_sym(lg, "glGetShaderiv");
    gl.GetShaderInfoLog = must_sym(lg, "glGetShaderInfoLog");
    gl.CreateProgram = must_sym(lg, "glCreateProgram");
    gl.AttachShader = must_sym(lg, "glAttachShader");
    gl.BindAttribLocation = must_sym(lg, "glBindAttribLocation");
    gl.LinkProgram = must_sym(lg, "glLinkProgram");
    gl.UseProgram = must_sym(lg, "glUseProgram");
    gl.GetUniformLocation = must_sym(lg, "glGetUniformLocation");
    gl.UniformMatrix4fv = must_sym(lg, "glUniformMatrix4fv");
    gl.VertexAttribPointer = must_sym(lg, "glVertexAttribPointer");
    gl.EnableVertexAttribArray = must_sym(lg, "glEnableVertexAttribArray");
    gl.Viewport = must_sym(lg, "glViewport");
    gl.ClearColor = must_sym(lg, "glClearColor");
    gl.Clear = must_sym(lg, "glClear");
    gl.Enable = must_sym(lg, "glEnable");
    gl.DrawArrays = must_sym(lg, "glDrawArrays");
    gl.Finish = must_sym(lg, "glFinish");
    gl.ReadPixels = must_sym(lg, "glReadPixels");
    gl.GetError = must_sym(lg, "glGetError");
    gl.GenFramebuffers = must_sym(lg, "glGenFramebuffers");
    gl.BindFramebuffer = must_sym(lg, "glBindFramebuffer");
    gl.GenTextures = must_sym(lg, "glGenTextures");
    gl.BindTexture = must_sym(lg, "glBindTexture");
    gl.TexParameteri = must_sym(lg, "glTexParameteri");
    gl.TexImage2D = must_sym(lg, "glTexImage2D");
    gl.FramebufferTexture2D = must_sym(lg, "glFramebufferTexture2D");
    gl.GenRenderbuffers = must_sym(lg, "glGenRenderbuffers");
    gl.BindRenderbuffer = must_sym(lg, "glBindRenderbuffer");
    gl.RenderbufferStorage = must_sym(lg, "glRenderbufferStorage");
    gl.FramebufferRenderbuffer = must_sym(lg, "glFramebufferRenderbuffer");
    gl.CheckFramebufferStatus = must_sym(lg, "glCheckFramebufferStatus");
}

static GLuint shader(GLenum type, const char *src)
{
    GLuint s = gl.CreateShader(type);
    gl.ShaderSource(s, 1, &src, NULL);
    gl.CompileShader(s);
    GLint ok = 0;
    gl.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        gl.GetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "shader compile failed: %s\n", log);
        exit(3);
    }
    return s;
}

static void mat_mul(float *o, const float *a, const float *b)
{
    float r[16];
    for (int c = 0; c < 4; c++)
        for (int rr = 0; rr < 4; rr++)
            r[c * 4 + rr] = a[0 * 4 + rr] * b[c * 4 + 0] + a[1 * 4 + rr] * b[c * 4 + 1] +
                            a[2 * 4 + rr] * b[c * 4 + 2] + a[3 * 4 + rr] * b[c * 4 + 3];
    memcpy(o, r, sizeof r);
}

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int blit_to_fb(const uint8_t *rgba, int w, int h)
{
    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0) fd = open("/dev/graphics/fb0", O_RDWR);
    if (fd < 0) { perror("open fb0"); return -1; }
    struct fb_var_screeninfo vi;
    struct fb_fix_screeninfo fi;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vi) || ioctl(fd, FBIOGET_FSCREENINFO, &fi)) { perror("fb ioctl"); close(fd); return -1; }
    size_t size = (size_t)fi.line_length * vi.yres_virtual;
    uint8_t *fb = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fb == MAP_FAILED) { perror("mmap fb0"); close(fd); return -1; }
    int bpp = vi.bits_per_pixel / 8;
    int cw = w < (int)vi.xres ? w : (int)vi.xres;
    int ch = h < (int)vi.yres ? h : (int)vi.yres;
    uint8_t *base = fb + (size_t)vi.yoffset * fi.line_length + (size_t)vi.xoffset * bpp;
    for (int y = 0; y < ch; y++) {
        const uint8_t *src = rgba + (size_t)(h - 1 - y) * w * 4;
        uint8_t *dst = base + (size_t)y * fi.line_length;
        for (int x = 0; x < cw; x++) {
            uint32_t r = src[x * 4], g = src[x * 4 + 1], b = src[x * 4 + 2];
            if (bpp == 4) {
                uint32_t px = (r << vi.red.offset) | (g << vi.green.offset) | (b << vi.blue.offset) |
                              (vi.transp.length ? (0xFFu << vi.transp.offset) : 0);
                memcpy(dst + x * 4, &px, 4);
            } else if (bpp == 2) {
                uint16_t px = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                memcpy(dst + x * 2, &px, 2);
            }
        }
    }
    vi.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
    ioctl(fd, FBIOPAN_DISPLAY, &vi);
    printf("fb0: %ux%u %dbpp, blitted %dx%d\n", vi.xres, vi.yres, vi.bits_per_pixel, cw, ch);
    munmap(fb, size);
    close(fd);
    return 0;
}

static const float cube[] = {
#define F(nx, ny, nz, a, b, c, d) a, nx, ny, nz, b, nx, ny, nz, c, nx, ny, nz, a, nx, ny, nz, c, nx, ny, nz, d, nx, ny, nz
#define P(x, y, z) x, y, z
    F(0, 0, 1, P(-1, -1, 1), P(1, -1, 1), P(1, 1, 1), P(-1, 1, 1)),
    F(0, 0, -1, P(1, -1, -1), P(-1, -1, -1), P(-1, 1, -1), P(1, 1, -1)),
    F(1, 0, 0, P(1, -1, 1), P(1, -1, -1), P(1, 1, -1), P(1, 1, 1)),
    F(-1, 0, 0, P(-1, -1, -1), P(-1, -1, 1), P(-1, 1, 1), P(-1, 1, -1)),
    F(0, 1, 0, P(-1, 1, 1), P(1, 1, 1), P(1, 1, -1), P(-1, 1, -1)),
    F(0, -1, 0, P(-1, -1, -1), P(1, -1, -1), P(1, -1, 1), P(-1, -1, 1)),
#undef F
#undef P
};

int main(int argc, char **argv)
{
    int w = 1024, h = 600, frames = 300, to_fb = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--fb")) to_fb = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &w, &h);
    }

    if (access("/dev/dri/renderD128", R_OK | W_OK) != 0) {
        perror("/dev/dri/renderD128");
        return 1;
    }
    load_driver();

    EGLDisplay dpy = egl.GetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint maj = 0, min = 0;
    if (!egl.Initialize(dpy, &maj, &min)) {
        fprintf(stderr, "eglInitialize failed: 0x%x\n", egl.GetError());
        return 4;
    }
    printf("EGL %d.%d  vendor=%s  version=%s\n", maj, min, egl.QueryString(dpy, EGL_VENDOR),
           egl.QueryString(dpy, EGL_VERSION));

    EGLConfig all[64];
    EGLint nall = 0;
    egl.GetConfigs(dpy, all, 64, &nall);
    printf("%d EGL configs:\n", nall);
    for (int i = 0; i < nall; i++) {
        EGLint r, g, b, a, d, st, rt, ms;
        egl.GetConfigAttrib(dpy, all[i], EGL_RED_SIZE, &r);
        egl.GetConfigAttrib(dpy, all[i], EGL_GREEN_SIZE, &g);
        egl.GetConfigAttrib(dpy, all[i], EGL_BLUE_SIZE, &b);
        egl.GetConfigAttrib(dpy, all[i], EGL_ALPHA_SIZE, &a);
        egl.GetConfigAttrib(dpy, all[i], EGL_DEPTH_SIZE, &d);
        egl.GetConfigAttrib(dpy, all[i], EGL_SURFACE_TYPE, &st);
        egl.GetConfigAttrib(dpy, all[i], EGL_RENDERABLE_TYPE, &rt);
        egl.GetConfigAttrib(dpy, all[i], EGL_SAMPLES, &ms);
        printf("  #%d rgba%d%d%d%d depth%d samples%d surf=0x%x api=0x%x\n", i, r, g, b, a, d, ms, st, rt);
    }

    const EGLint pb_cfg[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                             EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_DEPTH_SIZE, 16, EGL_NONE};
    const EGLint any_cfg[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                              EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    EGLSurface surf = EGL_NO_SURFACE;
    int use_pbuffer = egl.ChooseConfig(dpy, pb_cfg, &cfg, 1, &n) && n > 0;
    if (!use_pbuffer && !(egl.ChooseConfig(dpy, any_cfg, &cfg, 1, &n) && n > 0)) {
        fprintf(stderr, "no ES2 config: 0x%x\n", egl.GetError());
        return 5;
    }
    if (use_pbuffer) {
        const EGLint pb_attr[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE};
        surf = egl.CreatePbufferSurface(dpy, cfg, pb_attr);
    }
    const EGLint ctx_attr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext ctx = egl.CreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (ctx == EGL_NO_CONTEXT || !egl.MakeCurrent(dpy, surf, surf, ctx)) {
        fprintf(stderr, "context/make-current failed (pbuffer=%d): 0x%x\n", use_pbuffer, egl.GetError());
        return 6;
    }
    printf("render target: %s\n", use_pbuffer ? "pbuffer" : "surfaceless + FBO");

    GLuint fbo, tex, depth;
    gl.GenFramebuffers(1, &fbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl.GenTextures(1, &tex);
    gl.BindTexture(GL_TEXTURE_2D, tex);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    gl.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    gl.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    gl.GenRenderbuffers(1, &depth);
    gl.BindRenderbuffer(GL_RENDERBUFFER, depth);
    gl.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, w, h);
    gl.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    GLenum fs = gl.CheckFramebufferStatus(GL_FRAMEBUFFER);
    if (fs != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "FBO incomplete: 0x%x\n", fs);
        return 7;
    }
    printf("GL_VENDOR=%s\nGL_RENDERER=%s\nGL_VERSION=%s\n", gl.GetString(GL_VENDOR), gl.GetString(GL_RENDERER),
           gl.GetString(GL_VERSION));

    GLuint prog = gl.CreateProgram();
    gl.AttachShader(prog, shader(GL_VERTEX_SHADER,
        "attribute vec3 p; attribute vec3 n; uniform mat4 mvp; uniform mat4 m; varying vec3 vn;"
        "void main(){ vn = mat3(m) * n; gl_Position = mvp * vec4(p, 1.0); }"));
    gl.AttachShader(prog, shader(GL_FRAGMENT_SHADER,
        "precision mediump float; varying vec3 vn;"
        "void main(){ vec3 l = normalize(vec3(0.4, 0.8, 0.6)); float d = max(dot(normalize(vn), l), 0.0);"
        "gl_FragColor = vec4(vec3(0.10, 0.45, 0.95) * (0.25 + 0.75 * d), 1.0); }"));
    gl.BindAttribLocation(prog, 0, "p");
    gl.BindAttribLocation(prog, 1, "n");
    gl.LinkProgram(prog);
    gl.UseProgram(prog);
    GLint u_mvp = gl.GetUniformLocation(prog, "mvp"), u_m = gl.GetUniformLocation(prog, "m");
    gl.VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, cube);
    gl.VertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, cube + 3);
    gl.EnableVertexAttribArray(0);
    gl.EnableVertexAttribArray(1);
    gl.Enable(GL_DEPTH_TEST);
    gl.Viewport(0, 0, w, h);

    float aspect = (float)w / h, f = 1.0f / tanf(0.5f), zn = 1.0f, zf = 20.0f;
    float proj[16] = {f / aspect, 0, 0, 0, 0, f, 0, 0, 0, 0, (zf + zn) / (zn - zf), -1, 0, 0, 2 * zf * zn / (zn - zf), 0};

    double t0 = now_s();
    for (int i = 0; i < frames; i++) {
        float a = i * 0.03f, b = i * 0.017f;
        float ry[16] = {cosf(a), 0, -sinf(a), 0, 0, 1, 0, 0, sinf(a), 0, cosf(a), 0, 0, 0, 0, 1};
        float rx[16] = {1, 0, 0, 0, 0, cosf(b), sinf(b), 0, 0, -sinf(b), cosf(b), 0, 0, 0, 0, 1};
        float model[16], mv[16], mvp[16];
        mat_mul(model, ry, rx);
        memcpy(mv, model, sizeof mv);
        mv[14] = -5.0f;
        mat_mul(mvp, proj, mv);
        gl.ClearColor(0.02f, 0.04f, 0.10f, 1.0f);
        gl.Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        gl.UniformMatrix4fv(u_m, 1, GL_FALSE, model);
        gl.UniformMatrix4fv(u_mvp, 1, GL_FALSE, mvp);
        gl.DrawArrays(GL_TRIANGLES, 0, 36);
        gl.Finish();
    }
    double dt = now_s() - t0;
    printf("rendered %d frames %dx%d in %.3fs = %.1f fps (GPU only)\n", frames, w, h, dt, frames / dt);

    uint8_t *px = malloc((size_t)w * h * 4);
    double r0 = now_s();
    gl.ReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    printf("glReadPixels %dx%d: %.2f ms, gl error 0x%x\n", w, h, (now_s() - r0) * 1000, gl.GetError());

    FILE *o = fopen("/tmp/gpu_probe.ppm", "wb");
    if (o) {
        fprintf(o, "P6\n%d %d\n255\n", w, h);
        for (int y = h - 1; y >= 0; y--)
            for (int x = 0; x < w; x++) fwrite(px + ((size_t)y * w + x) * 4, 1, 3, o);
        fclose(o);
        printf("frame saved to /tmp/gpu_probe.ppm\n");
    }
    if (to_fb) blit_to_fb(px, w, h);
    free(px);
    egl.Terminate(dpy);
    printf("GPU OK\n");
    return 0;
}

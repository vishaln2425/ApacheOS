/*
 * Debug shim (LD_PRELOAD) for bionic programs: prints Android log calls and
 * file opens to stderr, since ApacheOS has no logd to receive them.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static const char prio_ch[] = "??VDIWEFS";

static void emit(int prio, const char *tag, const char *msg)
{
    char p = (prio >= 0 && prio < (int)sizeof prio_ch - 1) ? prio_ch[prio] : '?';
    fprintf(stderr, "%c/%s: %s\n", p, tag ? tag : "-", msg ? msg : "");
}

int __android_log_write(int prio, const char *tag, const char *text)
{
    emit(prio, tag, text);
    return 1;
}

int __android_log_buf_write(int buf, int prio, const char *tag, const char *text)
{
    (void)buf;
    emit(prio, tag, text);
    return 1;
}

int __android_log_vprint(int prio, const char *tag, const char *fmt, va_list ap)
{
    char b[1024];
    vsnprintf(b, sizeof b, fmt, ap);
    emit(prio, tag, b);
    return 1;
}

int __android_log_print(int prio, const char *tag, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = __android_log_vprint(prio, tag, fmt, ap);
    va_end(ap);
    return r;
}

int __android_log_buf_print(int buf, int prio, const char *tag, const char *fmt, ...)
{
    (void)buf;
    va_list ap;
    va_start(ap, fmt);
    int r = __android_log_vprint(prio, tag, fmt, ap);
    va_end(ap);
    return r;
}

void __android_log_assert(const char *cond, const char *tag, const char *fmt, ...)
{
    char b[1024] = "";
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(b, sizeof b, fmt, ap);
        va_end(ap);
    }
    fprintf(stderr, "ASSERT/%s: %s %s\n", tag ? tag : "-", cond ? cond : "", b);
    __builtin_trap();
}

int __android_log_is_loggable(int prio, const char *tag, int def)
{
    (void)prio; (void)tag; (void)def;
    return 1;
}

int open(const char *path, int flags, ...)
{
    static int (*real)(const char *, int, ...);
    if (!real) real = dlsym(RTLD_NEXT, "open");
    int mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    int fd = real(path, flags, mode);
    int e = errno;
    fprintf(stderr, "open(%s) = %d%s%s\n", path, fd, fd < 0 ? " " : "", fd < 0 ? strerror(e) : "");
    errno = e;
    return fd;
}

int __open_2(const char *path, int flags)
{
    return open(path, flags);
}

int openat(int dirfd, const char *path, int flags, ...)
{
    static int (*real)(int, const char *, int, ...);
    if (!real) real = dlsym(RTLD_NEXT, "openat");
    int mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    int fd = real(dirfd, path, flags, mode);
    int e = errno;
    fprintf(stderr, "openat(%s) = %d%s%s\n", path, fd, fd < 0 ? " " : "", fd < 0 ? strerror(e) : "");
    errno = e;
    return fd;
}

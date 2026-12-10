#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
static int fd = -1;
static void ev(int t, int c, int v) { struct input_event e; memset(&e, 0, sizeof(e)); e.type = t; e.code = c; e.value = v; write(fd, &e, sizeof(e)); }
static void pos(int x, int y) { ev(EV_ABS, ABS_MT_POSITION_X, 600 - y); ev(EV_ABS, ABS_MT_POSITION_Y, x); }
static void down(int x, int y) { ev(EV_ABS, ABS_MT_TRACKING_ID, 1); pos(x, y); ev(EV_KEY, BTN_TOUCH, 1); ev(EV_SYN, SYN_REPORT, 0); }
static void up(void) { ev(EV_ABS, ABS_MT_TRACKING_ID, -1); ev(EV_KEY, BTN_TOUCH, 0); ev(EV_SYN, SYN_REPORT, 0); }
int main(int argc, char **argv) {
    char path[32], name[64];
    for (int i = 0; i < 8 && fd < 0; i++) {
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int f = open(path, O_RDWR);
        if (f < 0) continue;
        memset(name, 0, sizeof(name));
        ioctl(f, EVIOCGNAME(sizeof(name) - 1), name);
        if (strstr(name, "mtk-tpd") || strstr(name, "gt9") || strstr(name, "touch")) fd = f; else close(f);
    }
    if (fd < 0) { fprintf(stderr, "no touch device\n"); return 1; }
    if (argc >= 4 && !strcmp(argv[1], "tap")) {
        down(atoi(argv[2]), atoi(argv[3])); usleep(90000); up();
    } else if (argc >= 6 && !strcmp(argv[1], "drag")) {
        int x0 = atoi(argv[2]), y0 = atoi(argv[3]), x1 = atoi(argv[4]), y1 = atoi(argv[5]);
        int ms = argc >= 7 ? atoi(argv[6]) : 600, steps = ms / 16;
        down(x0, y0); usleep(30000);
        for (int i = 1; i <= steps; i++) { pos(x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps); ev(EV_SYN, SYN_REPORT, 0); usleep(16000); }
        usleep(60000); up();
    } else { fprintf(stderr, "touch tap X Y | touch drag X0 Y0 X1 Y1 [ms]\n"); return 1; }
    return 0;
}

/*
 * ApacheOS map mirror receiver (apacheos-mirror)
 * - Listens on TCP :5301 for the phone's raw H.264 Annex-B map stream (RTR Dash)
 * - Decodes it with FFmpeg libavcodec into double-buffered YUV420 in /tmp/mirror_frame for apacheos-ui
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>

#include "mirror_shm.h"

static volatile sig_atomic_t g_run = 1;

static void on_sig(int s) { (void)s; g_run = 0; }

static mirror_shm_t *g_mir = NULL;

static void mirror_publish(AVFrame *f, struct SwsContext **sws, int *sws_key) {
    int w = f->width, h = f->height, fmt = f->format;
    int ow = w & ~1, oh = h & ~1;
    if (ow > MIRROR_MAX_DIM || oh > MIRROR_MAX_DIM) {
        float s = (float)MIRROR_MAX_DIM / (float)(ow > oh ? ow : oh);
        ow = ((int)(ow * s)) & ~1;
        oh = ((int)(oh * s)) & ~1;
    }
    uint32_t nb = g_mir->cur ^ 1;
    uint8_t *y = g_mir->buf[nb];
    uint8_t *u = y + ow * oh;
    uint8_t *v = u + (ow / 2) * (oh / 2);
    if ((fmt == AV_PIX_FMT_YUV420P || fmt == AV_PIX_FMT_YUVJ420P) && ow == (w & ~1) && oh == (h & ~1)) {
        for (int r = 0; r < oh; r++) memcpy(y + r * ow, f->data[0] + r * f->linesize[0], (size_t)ow);
        for (int r = 0; r < oh / 2; r++) {
            memcpy(u + r * (ow / 2), f->data[1] + r * f->linesize[1], (size_t)(ow / 2));
            memcpy(v + r * (ow / 2), f->data[2] + r * f->linesize[2], (size_t)(ow / 2));
        }
    } else {
        int key = (w << 20) ^ (h << 8) ^ fmt ^ (ow << 4);
        if (!*sws || *sws_key != key) {
            if (*sws) sws_freeContext(*sws);
            *sws = sws_getContext(w, h, (enum AVPixelFormat)fmt, ow, oh, AV_PIX_FMT_YUV420P, SWS_FAST_BILINEAR, NULL, NULL, NULL);
            *sws_key = key;
        }
        if (!*sws) return;
        uint8_t *dst[4] = { y, u, v, NULL };
        int dst_ls[4] = { ow, ow / 2, ow / 2, 0 };
        sws_scale(*sws, (const uint8_t * const *)f->data, f->linesize, 0, h, dst, dst_ls);
    }
    g_mir->w[nb] = (uint32_t)ow;
    g_mir->h[nb] = (uint32_t)oh;
    __sync_synchronize();
    g_mir->cur = nb;
    g_mir->active = 1;
    __sync_fetch_and_add(&g_mir->seq, 1);
}

/* The sender repeats the last frame every ~66 ms, so seconds of silence means the link is dead
 * (Wi-Fi dropped mid-ride and no FIN/RST ever arrives). */
#define MIRROR_IDLE_MS 4000

static void mirror_serve(int cfd, int lfd) {
    const AVCodec *codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    /* Two frame threads: one frame of decode latency instead of three */
    ctx->thread_count = 2;
    ctx->thread_type = FF_THREAD_FRAME;
    ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    ctx->flags2 |= AV_CODEC_FLAG2_FAST;
    if (avcodec_open2(ctx, codec, NULL) < 0) { avcodec_free_context(&ctx); close(cfd); return; }
    AVCodecParserContext *parser = av_parser_init(AV_CODEC_ID_H264);
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    struct SwsContext *sws = NULL;
    int sws_key = 0;
    static uint8_t in[65536 + AV_INPUT_BUFFER_PADDING_SIZE];
    unsigned frames = 0, total = 0;
    time_t t0 = time(NULL), tstart = t0;

    while (g_run) {
        struct pollfd pf[2] = { { .fd = cfd, .events = POLLIN }, { .fd = lfd, .events = POLLIN } };
        int pr = poll(pf, 2, MIRROR_IDLE_MS);
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (pr == 0) { printf("mirror: no data for %d ms, dropping link\n", MIRROR_IDLE_MS); break; }
        if (pf[1].revents & POLLIN) { printf("mirror: phone reconnected, dropping old link\n"); break; }
        if (!(pf[0].revents & (POLLIN | POLLHUP | POLLERR))) continue;
        ssize_t n = read(cfd, in, 65536);
        if (n <= 0) { if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue; break; }
        memset(in + n, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        uint8_t *p = in;
        int rem = (int)n;
        while (rem > 0) {
            uint8_t *out = NULL;
            int out_sz = 0;
            int used = av_parser_parse2(parser, ctx, &out, &out_sz, p, rem, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
            if (used < 0) break;
            p += used;
            rem -= used;
            if (out_sz <= 0) continue;
            pkt->data = out;
            pkt->size = out_sz;
            if (avcodec_send_packet(ctx, pkt) < 0) continue;
            while (avcodec_receive_frame(ctx, frame) == 0) {
                mirror_publish(frame, &sws, &sws_key);
                frames++;
                total++;
            }
        }
        time_t now = time(NULL);
        if (now - t0 >= 5) {
            printf("mirror: %ux%u  %.1f fps\n", g_mir->w[g_mir->cur], g_mir->h[g_mir->cur], frames / (double)(now - t0));
            frames = 0;
            t0 = now;
        }
    }
    printf("mirror: stream ended, %u frames in %ld s\n", total, (long)(time(NULL) - tstart));
    g_mir->active = 0;
    if (sws) sws_freeContext(sws);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    av_parser_close(parser);
    avcodec_free_context(&ctx);
    close(cfd);
}

static int run_mirror(int port) {
    int fd = open(MIRROR_SHM_PATH, O_RDWR | O_CREAT, 0666);
    if (fd < 0 || ftruncate(fd, sizeof(mirror_shm_t)) < 0) { perror("mirror shm"); return 1; }
    g_mir = mmap(NULL, sizeof(mirror_shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (g_mir == MAP_FAILED) { perror("mmap mirror"); return 1; }
    g_mir->active = 0;
    g_mir->magic = MIRROR_MAGIC;

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = INADDR_ANY };
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(lfd, 4) < 0) { perror("mirror listen"); return 1; }
    printf("mirror: listening on :%d (shm %s)\n", port, MIRROR_SHM_PATH);
    fflush(stdout);
    while (g_run) {
        struct sockaddr_in peer;
        socklen_t pl = sizeof(peer);
        int cfd = accept(lfd, (struct sockaddr *)&peer, &pl);
        if (cfd < 0) { if (errno == EINTR) continue; break; }
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        int ka_idle = 3, ka_intvl = 1, ka_cnt = 3;
        setsockopt(cfd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
        setsockopt(cfd, IPPROTO_TCP, TCP_KEEPIDLE, &ka_idle, sizeof(ka_idle));
        setsockopt(cfd, IPPROTO_TCP, TCP_KEEPINTVL, &ka_intvl, sizeof(ka_intvl));
        setsockopt(cfd, IPPROTO_TCP, TCP_KEEPCNT, &ka_cnt, sizeof(ka_cnt));
        g_mir->peer_ip = peer.sin_addr.s_addr;
        printf("mirror: phone connected from %s\n", inet_ntoa(peer.sin_addr));
        fflush(stdout);
        mirror_serve(cfd, lfd);
        g_mir->peer_ip = 0;
        printf("mirror: phone disconnected\n");
        fflush(stdout);
    }
    close(lfd);
    return 0;
}

int main(int argc, char **argv) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);
    int port = argc >= 2 ? atoi(argv[1]) : 0;
    return run_mirror(port > 0 ? port : MIRROR_PORT);
}

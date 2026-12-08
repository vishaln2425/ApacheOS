/*
 * ApacheOS Android Auto Receiver (aa_receiver)
 * - Listens on TCP port 5277 (Wireless AA / USB RNDIS / ADB reverse) & /dev/usb_accessory (AOA)
 * - Performs AAP v1.6 handshake (Version, OpenSSL BIO TLS, Service Discovery, Video/Audio Focus)
 * - Decodes H.264 video via FFmpeg libavcodec + libswscale into /tmp/aa_frame (1024x600 BGRA32)
 * - Receives touch events on /tmp/aa_ctrl.sock and sends AAP InputReport TouchEvent to phone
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
#include <sys/un.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include "aa_shm.h"

#define AAP_PORT 5277
#define CH_CTRL  0
#define CH_INPUT 1
#define CH_SENS  2
#define CH_VIDEO 3
#define CH_AUDIO 4

#define FLAG_FIRST  0x01
#define FLAG_LAST   0x02
#define FLAG_BULK   0x03
#define FLAG_ENC    0x08

static volatile sig_atomic_t g_run = 1;
static aa_shm_t *g_shm = NULL;

static void on_sig(int s) { (void)s; g_run = 0; }

/* ---- Minimal Protobuf helpers ---- */
static size_t pb_varint(uint8_t *dst, uint64_t v) {
    size_t n = 0;
    while (v >= 0x80) { dst[n++] = (uint8_t)((v & 0x7f) | 0x80); v >>= 7; }
    dst[n++] = (uint8_t)v;
    return n;
}
static size_t pb_u32(uint8_t *dst, int field, uint64_t v) {
    size_t n = pb_varint(dst, ((uint64_t)field << 3) | 0);
    return n + pb_varint(dst + n, v);
}
static size_t pb_bytes(uint8_t *dst, int field, const void *src, size_t len) {
    size_t n = pb_varint(dst, ((uint64_t)field << 3) | 2);
    n += pb_varint(dst + n, len);
    memcpy(dst + n, src, len);
    return n + len;
}
static size_t pb_str(uint8_t *dst, int field, const char *s) {
    return pb_bytes(dst, field, s, strlen(s));
}

/* ---- H.264 Decoder ---- */
typedef struct {
    const AVCodec *codec;
    AVCodecContext *ctx;
    AVPacket *pkt;
    AVFrame *frame;
    struct SwsContext *sws;
    int sws_w, sws_h, sws_fmt;
} h264_dec_t;

static int h264_init(h264_dec_t *d) {
    memset(d, 0, sizeof(*d));
    d->codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!d->codec) return -1;
    d->ctx = avcodec_alloc_context3(d->codec);
    d->ctx->thread_count = 2;
    d->ctx->flags |= AV_CODEC_FLAG_LOW_DELAY;
    if (avcodec_open2(d->ctx, d->codec, NULL) < 0) return -1;
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    return 0;
}

static void h264_free(h264_dec_t *d) {
    if (d->sws) sws_freeContext(d->sws);
    if (d->frame) av_frame_free(&d->frame);
    if (d->pkt) av_packet_free(&d->pkt);
    if (d->ctx) avcodec_free_context(&d->ctx);
}

static void h264_decode(h264_dec_t *d, const uint8_t *nal, size_t len) {
    if (!nal || len == 0 || !g_shm) return;
    d->pkt->data = (uint8_t *)nal;
    d->pkt->size = (int)len;
    if (avcodec_send_packet(d->ctx, d->pkt) < 0) return;
    while (avcodec_receive_frame(d->ctx, d->frame) == 0) {
        int w = d->frame->width, h = d->frame->height, fmt = d->frame->format;
        if (w <= 0 || h <= 0) continue;
        if (!d->sws || d->sws_w != w || d->sws_h != h || d->sws_fmt != fmt) {
            if (d->sws) sws_freeContext(d->sws);
            d->sws = sws_getContext(w, h, (enum AVPixelFormat)fmt,
                                    AA_W, AA_H, AV_PIX_FMT_BGRA,
                                    SWS_BILINEAR, NULL, NULL, NULL);
            d->sws_w = w; d->sws_h = h; d->sws_fmt = fmt;
        }
        uint8_t *dst_planes[4] = { (uint8_t *)g_shm->pixels, NULL, NULL, NULL };
        int dst_stride[4] = { AA_W * 4, 0, 0, 0 };
        sws_scale(d->sws, (const uint8_t * const *)d->frame->data,
                  d->frame->linesize, 0, h, dst_planes, dst_stride);
        g_shm->width = AA_W;
        g_shm->height = AA_H;
        g_shm->active = 1;
        __sync_fetch_and_add(&g_shm->seq, 1);
    }
}

/* ---- OpenSSL Ephemeral Head-Unit Cert ---- */
static SSL_CTX *create_ssl_ctx(void) {
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx) return NULL;
    EVP_PKEY *pkey = EVP_RSA_gen(2048);
    X509 *x509 = X509_new();
    ASN1_INTEGER_set(X509_get_serialNumber(x509), 1);
    X509_gmtime_adj(X509_get_notBefore(x509), 0);
    X509_gmtime_adj(X509_get_notAfter(x509), 315360000L);
    X509_set_pubkey(x509, pkey);
    X509_NAME *name = X509_get_subject_name(x509);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, (const unsigned char *)"ApacheOS-AA", -1, -1, 0);
    X509_set_issuer_name(x509, name);
    X509_sign(x509, pkey, EVP_sha256());
    SSL_CTX_use_certificate(ctx, x509);
    SSL_CTX_use_PrivateKey(ctx, pkey);
    X509_free(x509);
    EVP_PKEY_free(pkey);
    return ctx;
}

/* ---- AAP Session ---- */
typedef struct {
    int fd;
    SSL *ssl;
    BIO *rbio, *wbio;
    int tls_ready;
    h264_dec_t dec;
} aa_sess_t;

static int write_exact(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, buf + off, len - off);
        if (w <= 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        off += (size_t)w;
    }
    return 0;
}

static int read_exact(int fd, uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t r = read(fd, buf + off, len - off);
        if (r <= 0) {
            if (r < 0 && errno == EINTR) continue;
            return -1;
        }
        off += (size_t)r;
    }
    return 0;
}

static int aap_send(aa_sess_t *s, uint8_t ch, uint16_t msg_type, const uint8_t *payload, size_t plen, int encrypt) {
    uint8_t plain[4096];
    if (2 + plen > sizeof(plain)) return -1;
    plain[0] = (uint8_t)(msg_type >> 8);
    plain[1] = (uint8_t)(msg_type & 0xff);
    if (plen) memcpy(plain + 2, payload, plen);
    size_t mlen = 2 + plen;

    const uint8_t *out_ptr = plain;
    size_t out_len = mlen;
    uint8_t enc_buf[8192];

    if (encrypt && s->tls_ready) {
        SSL_write(s->ssl, plain, (int)mlen);
        int n = BIO_read(s->wbio, enc_buf, sizeof(enc_buf));
        if (n <= 0) return -1;
        out_ptr = enc_buf;
        out_len = (size_t)n;
    }

    uint8_t hdr[4] = {
        ch,
        (uint8_t)(FLAG_BULK | (encrypt ? FLAG_ENC : 0)),
        (uint8_t)(out_len >> 8),
        (uint8_t)(out_len & 0xff)
    };
    if (write_exact(s->fd, hdr, 4) < 0) return -1;
    return write_exact(s->fd, out_ptr, out_len);
}

static void send_service_discovery(aa_sess_t *s) {
    uint8_t vcfg[64], vsink[128], ch_vid[160];
    size_t l = 0;
    /* VideoConfig: res=2 (1024x600 / 720p), fps=1 (30fps), margin=0, dpi=160 */
    l += pb_u32(vcfg + l, 1, 2);
    l += pb_u32(vcfg + l, 2, 1);
    l += pb_u32(vcfg + l, 3, 0);
    l += pb_u32(vcfg + l, 4, 0);
    l += pb_u32(vcfg + l, 5, 160);

    size_t sl = 0;
    sl += pb_u32(vsink + sl, 1, 3); /* MEDIA_CODEC_VIDEO_H264_BP */
    sl += pb_bytes(vsink + sl, 2, vcfg, l);

    size_t cv = 0;
    cv += pb_u32(ch_vid + cv, 1, CH_VIDEO);
    cv += pb_bytes(ch_vid + cv, 4, vsink, sl);

    /* Input channel: touch 1024x600 */
    uint8_t tcfg[32], ich[64], ch_in[96];
    size_t tl = pb_u32(tcfg, 1, AA_W);
    tl += pb_u32(tcfg + tl, 2, AA_H);
    size_t il = pb_bytes(ich, 2, tcfg, tl);
    size_t ci = pb_u32(ch_in, 1, CH_INPUT);
    ci += pb_bytes(ch_in + ci, 6, ich, il);

    /* Sensor channel: driving status + night mode */
    uint8_t sch[32], ch_sens[48];
    size_t s1 = pb_u32(sch, 1, 13); /* DRIVING_STATUS */
    s1 += pb_u32(sch + s1, 1, 10);  /* NIGHT_DATA */
    size_t cs = pb_u32(ch_sens, 1, CH_SENS);
    cs += pb_bytes(ch_sens + cs, 2, sch, s1);

    uint8_t resp[512];
    size_t r = 0;
    r += pb_bytes(resp + r, 1, ch_vid, cv);
    r += pb_bytes(resp + r, 1, ch_in, ci);
    r += pb_bytes(resp + r, 1, ch_sens, cs);
    r += pb_str(resp + r, 2, "ApacheOS");
    r += pb_str(resp + r, 3, "BMW iDrive X");
    r += pb_str(resp + r, 4, "1.0");
    r += pb_str(resp + r, 5, "TB-7305X");
    r += pb_str(resp + r, 6, "ApacheOS");
    r += pb_str(resp + r, 7, "1.0");
    aap_send(s, CH_CTRL, 0x0006, resp, r, 1);
}

static void send_touch(aa_sess_t *s, const aa_touch_pkt_t *tp) {
    if (!s || !s->tls_ready) return;
    uint8_t ptr[32], te[64], rep[96];
    size_t pl = pb_u32(ptr, 1, tp->x);
    pl += pb_u32(ptr + pl, 2, tp->y);
    pl += pb_u32(ptr + pl, 3, 0); /* pointer_id = 0 */
    uint32_t action = (tp->type == 0) ? 0 : (tp->type == 1) ? 1 : 2;
    size_t tl = pb_bytes(te, 1, ptr, pl);
    tl += pb_u32(te + tl, 2, 0);
    tl += pb_u32(te + tl, 3, action);
    size_t rl = pb_u32(rep, 1, 0);
    rl += pb_bytes(rep + rl, 3, te, tl);
    aap_send(s, CH_INPUT, 0x8001, rep, rl, 1);
}

static void handle_frame(aa_sess_t *s, uint8_t ch, uint8_t flags, const uint8_t *raw, size_t rlen) {
    static uint8_t dec_buf[262144];
    const uint8_t *msg = raw;
    size_t mlen = rlen;

    if ((flags & FLAG_ENC) && s->tls_ready) {
        BIO_write(s->rbio, raw, (int)rlen);
        int n = SSL_read(s->ssl, dec_buf, sizeof(dec_buf));
        if (n <= 0) return;
        msg = dec_buf;
        mlen = (size_t)n;
    }
    if (mlen < 2) return;
    uint16_t mtype = (uint16_t)((msg[0] << 8) | msg[1]);
    const uint8_t *pl = msg + 2;
    size_t plen = mlen - 2;

    if (ch == CH_CTRL) {
        if (mtype == 0x0001) {
            uint8_t vr[6] = {0, 1, 0, 6, 0, 0}; /* v1.6, STATUS_OK */
            aap_send(s, CH_CTRL, 0x0002, vr, sizeof(vr), 0);
        } else if (mtype == 0x0003) {
            BIO_write(s->rbio, pl, (int)plen);
            int r = SSL_do_handshake(s->ssl);
            uint8_t out[4096];
            int n = BIO_read(s->wbio, out, sizeof(out));
            if (n > 0) aap_send(s, CH_CTRL, 0x0003, out, (size_t)n, 0);
            if (r == 1) {
                s->tls_ready = 1;
                uint8_t ok[2] = {0x08, 0x00}; /* AuthComplete: status=0 */
                aap_send(s, CH_CTRL, 0x0004, ok, 2, 0);
            }
        } else if (mtype == 0x0005) {
            send_service_discovery(s);
        } else if (mtype == 0x000b) {
            aap_send(s, CH_CTRL, 0x000c, pl, plen, 1); /* PingResponse */
        } else if (mtype == 0x0012) {
            uint8_t vf[4] = {0x08, 0x01, 0x10, 0x00}; /* VIDEO_FOCUS_PROJECTED, unsolicited=false */
            aap_send(s, CH_CTRL, 0x0013, vf, 4, 1);
        } else if (mtype == 0x000d) {
            uint8_t nf[2] = {0x08, 0x01}; /* NAV_FOCUS_PROJECTED */
            aap_send(s, CH_CTRL, 0x000e, nf, 2, 1);
        }
    } else if (ch == CH_VIDEO) {
        if (mtype == 0x8000 || mtype == 0x0000) {
            if (mtype == 0x0000 && plen > 8) {
                /* Media with 8-byte timestamp */
                h264_decode(&s->dec, pl + 8, plen - 8);
                uint8_t ack[8];
                size_t al = pb_u32(ack, 1, 0);
                al += pb_u32(ack + al, 2, 1);
                aap_send(s, CH_VIDEO, 0x8004, ack, al, 1);
            } else {
                uint8_t sr[8];
                size_t sl = pb_u32(sr, 1, 2); /* STATUS_OK */
                sl += pb_u32(sr + sl, 2, 1);  /* max_unacked=1 */
                sl += pb_u32(sr + sl, 3, 0);  /* config_index=0 */
                aap_send(s, CH_VIDEO, 0x8003, sr, sl, 1);
            }
        } else if (mtype == 0x0001) {
            h264_decode(&s->dec, pl, plen);
            uint8_t ack[8];
            size_t al = pb_u32(ack, 1, 0);
            al += pb_u32(ack + al, 2, 1);
            aap_send(s, CH_VIDEO, 0x8004, ack, al, 1);
        } else if (mtype == 0x8001) {
            uint8_t vf[4] = {0x08, 0x01, 0x10, 0x00};
            aap_send(s, CH_CTRL, 0x0013, vf, 4, 1);
        }
    }
}

static void serve_client(int cfd, int touch_fd, SSL_CTX *ssl_ctx) {
    aa_sess_t s;
    memset(&s, 0, sizeof(s));
    s.fd = cfd;
    s.ssl = SSL_new(ssl_ctx);
    s.rbio = BIO_new(BIO_s_mem());
    s.wbio = BIO_new(BIO_s_mem());
    SSL_set_bio(s.ssl, s.rbio, s.wbio);
    SSL_set_accept_state(s.ssl);
    if (h264_init(&s.dec) < 0) {
        fprintf(stderr, "aa_receiver: h264_init failed\n");
        SSL_free(s.ssl);
        close(cfd);
        return;
    }

    uint8_t *reasm = malloc(1024 * 1024);
    size_t reasm_len = 0;

    while (g_run) {
        struct pollfd pfd[2] = {
            { .fd = cfd, .events = POLLIN },
            { .fd = touch_fd, .events = POLLIN }
        };
        int pr = poll(pfd, touch_fd >= 0 ? 2 : 1, 500);
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (touch_fd >= 0 && (pfd[1].revents & POLLIN)) {
            aa_touch_pkt_t tp;
            if (recv(touch_fd, &tp, sizeof(tp), 0) == sizeof(tp)) send_touch(&s, &tp);
        }
        if (pfd[0].revents & (POLLERR | POLLHUP)) break;
        if (pfd[0].revents & POLLIN) {
            uint8_t hdr[4];
            if (read_exact(cfd, hdr, 4) < 0) break;
            uint8_t ch = hdr[0], flags = hdr[1];
            uint16_t sz = (uint16_t)((hdr[2] << 8) | hdr[3]);
            if ((flags & 0x03) == FLAG_FIRST) {
                uint8_t tot[4];
                if (read_exact(cfd, tot, 4) < 0) break;
                reasm_len = 0;
            }
            if (sz > 0) {
                if (reasm_len + sz > 1024 * 1024) break;
                if (read_exact(cfd, reasm + reasm_len, sz) < 0) break;
                reasm_len += sz;
            }
            if ((flags & 0x03) == FLAG_BULK || (flags & 0x03) == FLAG_LAST) {
                handle_frame(&s, ch, flags, reasm, reasm_len);
                reasm_len = 0;
            }
        }
    }

    if (g_shm) g_shm->active = 0;
    free(reasm);
    h264_free(&s.dec);
    SSL_free(s.ssl);
    close(cfd);
}

static void run_demo_h264(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror("open demo h264"); return; }
    h264_dec_t dec;
    if (h264_init(&dec) < 0) { fclose(f); return; }
    AVCodecParserContext *parser = av_parser_init(AV_CODEC_ID_H264);
    uint8_t inbuf[4096 + AV_INPUT_BUFFER_PADDING_SIZE];
    memset(inbuf + 4096, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    while (g_run) {
        size_t n = fread(inbuf, 1, 4096, f);
        if (n == 0) { fseek(f, 0, SEEK_SET); continue; }
        uint8_t *p = inbuf;
        int rem = (int)n;
        while (rem > 0 && g_run) {
            uint8_t *out = NULL;
            int out_sz = 0;
            int len = av_parser_parse2(parser, dec.ctx, &out, &out_sz, p, rem,
                                       AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
            p += len; rem -= len;
            if (out_sz > 0) {
                h264_decode(&dec, out, (size_t)out_sz);
                usleep(33000);
            }
        }
    }
    av_parser_close(parser);
    h264_free(&dec);
    fclose(f);
}

int main(int argc, char **argv) {
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    int sfd = open(AA_SHM_PATH, O_RDWR | O_CREAT, 0666);
    if (sfd < 0 || ftruncate(sfd, sizeof(aa_shm_t)) < 0) { perror("aa_shm"); return 1; }
    g_shm = mmap(NULL, sizeof(aa_shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
    if (g_shm == MAP_FAILED) { perror("mmap"); return 1; }
    g_shm->magic = AA_SHM_MAGIC;
    g_shm->width = AA_W;
    g_shm->height = AA_H;
    g_shm->active = 0;

    if (argc >= 3 && strcmp(argv[1], "--demo-h264") == 0) {
        printf("aa_receiver: demo H.264 loop %s\n", argv[2]);
        run_demo_h264(argv[2]);
        g_shm->active = 0;
        return 0;
    }

    SSL_CTX *ssl_ctx = create_ssl_ctx();
    if (!ssl_ctx) { fprintf(stderr, "SSL_CTX failed\n"); return 1; }

    int tfd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (tfd >= 0) {
        struct sockaddr_un un = { .sun_family = AF_UNIX };
        snprintf(un.sun_path, sizeof(un.sun_path), "%s", AA_CTRL_SOCK);
        unlink(AA_CTRL_SOCK);
        if (bind(tfd, (struct sockaddr *)&un, sizeof(un)) < 0) { close(tfd); tfd = -1; }
    }

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(AAP_PORT), .sin_addr.s_addr = INADDR_ANY };
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(lfd, 2) < 0) {
        perror("listen 5277"); return 1;
    }
    printf("aa_receiver: listening on TCP :%d (shm %s)\n", AAP_PORT, AA_SHM_PATH);

    while (g_run) {
        struct pollfd p = { .fd = lfd, .events = POLLIN };
        if (poll(&p, 1, 500) > 0 && (p.revents & POLLIN)) {
            int cfd = accept(lfd, NULL, NULL);
            if (cfd >= 0) {
                int nd = 1;
                setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nd, sizeof(nd));
                printf("aa_receiver: phone connected!\n");
                serve_client(cfd, tfd, ssl_ctx);
                printf("aa_receiver: phone disconnected\n");
            }
        }
    }

    if (tfd >= 0) { close(tfd); unlink(AA_CTRL_SOCK); }
    close(lfd);
    SSL_CTX_free(ssl_ctx);
    return 0;
}

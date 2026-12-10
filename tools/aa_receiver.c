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
#include <termios.h>
#include <time.h>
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
#include "aa_cert.h"
#include "mirror_shm.h"

#define AAP_PORT 5277
#define CH_CTRL  0
#define CH_INPUT 1
#define CH_SENS  2
#define CH_VIDEO 3
#define CH_AUDIO 4
#define CH_SPEECH 5
#define CH_SYS_AUD 6
#define CH_AV_IN 7
#define CH_BT    8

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

/* ---- OpenSSL Head-Unit Cert ---- */
static SSL_CTX *create_ssl_ctx(void) {
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) return NULL;
    SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_max_proto_version(ctx, TLS1_2_VERSION);
    SSL_CTX_set_cipher_list(ctx, "ALL:@SECLEVEL=0");
    SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
    BIO *cbio = BIO_new_mem_buf(AA_CERT_PEM, -1);
    BIO *kbio = BIO_new_mem_buf(AA_KEY_PEM, -1);
    X509 *x509 = PEM_read_bio_X509(cbio, NULL, NULL, NULL);
    EVP_PKEY *pkey = PEM_read_bio_PrivateKey(kbio, NULL, NULL, NULL);
    if (!x509 || !pkey) {
        fprintf(stderr, "aa_receiver: failed to load AA_CERT_PEM/AA_KEY_PEM\n");
        ERR_print_errors_fp(stderr);
        return NULL;
    }
    SSL_CTX_use_certificate(ctx, x509);
    SSL_CTX_use_PrivateKey(ctx, pkey);
    X509_free(x509);
    EVP_PKEY_free(pkey);
    BIO_free(cbio);
    BIO_free(kbio);
    return ctx;
}

/* ---- AAP Session ---- */
#define MAX_CH 16
typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
} ch_reasm_t;

typedef struct {
    int rfd;
    int wfd;
    SSL *ssl;
    BIO *rbio, *wbio;
    int tls_ready;
    int quit;
    h264_dec_t dec;
    ch_reasm_t reasm[MAX_CH];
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
    if (write_exact(s->wfd, hdr, 4) < 0) return -1;
    return write_exact(s->wfd, out_ptr, out_len);
}

static void send_service_discovery(aa_sess_t *s) {
    uint8_t vcfg[64], vsink[128], ch_vid[160];
    size_t l = 0;
    /* VideoConfig: res=1 (800x480) or 2 (720p), fps=1 (30fps), margin=0, dpi=160 */
    l += pb_u32(vcfg + l, 1, 1);
    l += pb_u32(vcfg + l, 2, 1);
    l += pb_u32(vcfg + l, 3, 0);
    l += pb_u32(vcfg + l, 4, 0);
    l += pb_u32(vcfg + l, 5, 160);

    size_t sl = 0;
    sl += pb_u32(vsink + sl, 1, 3); /* AVStreamType::VIDEO */
    sl += pb_bytes(vsink + sl, 4, vcfg, l); /* video_configs = field 4 */

    size_t cv = 0;
    cv += pb_u32(ch_vid + cv, 1, CH_VIDEO);
    cv += pb_bytes(ch_vid + cv, 3, vsink, sl); /* av_channel = field 3 */

    /* Input channel: keycodes (HOME=3, BACK=4) + touch 800x480 */
    uint8_t tcfg[32], ich[64], ch_in[96];
    size_t tl = pb_u32(tcfg, 1, 800);
    tl += pb_u32(tcfg + tl, 2, 480);
    size_t il = pb_u32(ich, 1, 3);
    il += pb_u32(ich + il, 1, 4);
    il += pb_bytes(ich + il, 2, tcfg, tl);
    size_t ci = pb_u32(ch_in, 1, CH_INPUT);
    ci += pb_bytes(ch_in + ci, 4, ich, il); /* input_channel = field 4 */

    /* Audio channel: MEDIA 48kHz 16-bit 2ch */
    uint8_t acfg[32], asink[64], ch_aud[96];
    size_t al = pb_u32(acfg, 1, 48000);
    al += pb_u32(acfg + al, 2, 16);
    al += pb_u32(acfg + al, 3, 2);
    size_t asl = pb_u32(asink, 1, 1); /* AVStreamType::AUDIO */
    asl += pb_u32(asink + asl, 2, 3); /* AudioType::MEDIA */
    asl += pb_bytes(asink + asl, 3, acfg, al); /* audio_configs = field 3 */
    size_t ca = pb_u32(ch_aud, 1, CH_AUDIO);
    ca += pb_bytes(ch_aud + ca, 3, asink, asl); /* av_channel = field 3 */

    /* Speech (16kHz 16-bit 1ch) & System (16kHz 16-bit 1ch) audio channels */
    uint8_t scfg[32], ssink[64], ch_sp[96], syssink[64], ch_sy[96];
    size_t scl_a = pb_u32(scfg, 1, 16000);
    scl_a += pb_u32(scfg + scl_a, 2, 16);
    scl_a += pb_u32(scfg + scl_a, 3, 1);
    size_t ssl = pb_u32(ssink, 1, 1); /* AUDIO */
    ssl += pb_u32(ssink + ssl, 2, 1);  /* SPEECH */
    ssl += pb_bytes(ssink + ssl, 3, scfg, scl_a);
    size_t csp = pb_u32(ch_sp, 1, CH_SPEECH);
    csp += pb_bytes(ch_sp + csp, 3, ssink, ssl);

    size_t sysl = pb_u32(syssink, 1, 1); /* AUDIO */
    sysl += pb_u32(syssink + sysl, 2, 2); /* SYSTEM */
    sysl += pb_bytes(syssink + sysl, 3, scfg, scl_a);
    size_t csy = pb_u32(ch_sy, 1, CH_SYS_AUD);
    csy += pb_bytes(ch_sy + csy, 3, syssink, sysl);

    /* AVInput (mic 16kHz 16-bit 1ch) & Bluetooth channels */
    uint8_t avin[64], ch_avin[96], btd[64], ch_bt[96];
    size_t ail = pb_u32(avin, 1, 1); /* AVStreamType::AUDIO */
    ail += pb_bytes(avin + ail, 2, scfg, scl_a);
    ail += pb_u32(avin + ail, 3, 1);
    size_t cavi = pb_u32(ch_avin, 1, CH_AV_IN);
    cavi += pb_bytes(ch_avin + cavi, 5, avin, ail); /* av_input_channel = field 5 */

    size_t btl = pb_str(btd, 1, "00:11:22:33:44:55");
    btl += pb_u32(btd + btl, 2, 1); /* A2DP / HFP pairing */
    size_t cbt = pb_u32(ch_bt, 1, CH_BT);
    cbt += pb_bytes(ch_bt + cbt, 6, btd, btl); /* bluetooth_channel = field 6 */

    /* Sensor channel: driving status (13) + night mode (10) */
    uint8_t s1[16], s2[16], sch[48], ch_sens[64];
    size_t s1l = pb_u32(s1, 1, 13);
    size_t s2l = pb_u32(s2, 1, 10);
    size_t scl = pb_bytes(sch, 1, s1, s1l);
    scl += pb_bytes(sch + scl, 1, s2, s2l);
    size_t cs = pb_u32(ch_sens, 1, CH_SENS);
    cs += pb_bytes(ch_sens + cs, 2, sch, scl); /* sensor_channel = field 2 */

    uint8_t resp[1024];
    size_t r = 0;
    r += pb_bytes(resp + r, 1, ch_sens, cs);
    r += pb_bytes(resp + r, 1, ch_vid, cv);
    r += pb_bytes(resp + r, 1, ch_in, ci);
    r += pb_bytes(resp + r, 1, ch_aud, ca);
    r += pb_bytes(resp + r, 1, ch_sp, csp);
    r += pb_bytes(resp + r, 1, ch_sy, csy);
    r += pb_bytes(resp + r, 1, ch_avin, cavi);
    r += pb_bytes(resp + r, 1, ch_bt, cbt);
    r += pb_str(resp + r, 2, "ApacheOS");
    r += pb_str(resp + r, 3, "BMW iDrive X");
    r += pb_str(resp + r, 4, "2026");
    r += pb_str(resp + r, 5, "TB7305X");
    r += pb_u32(resp + r, 6, 1); /* left_hand_drive_vehicle = true */
    r += pb_str(resp + r, 7, "ApacheOS");
    r += pb_str(resp + r, 8, "iDrive X");
    r += pb_str(resp + r, 9, "1.0");
    r += pb_str(resp + r, 10, "1.0");
    r += pb_u32(resp + r, 11, 0); /* can_play_native_media_during_vr */
    r += pb_u32(resp + r, 12, 0); /* hide_clock */
    fprintf(stderr, "AAP tx ServiceDiscoveryResponse len=%zu\n", r);
    aap_send(s, CH_CTRL, 0x0006, resp, r, 1);
}

static void send_touch(aa_sess_t *s, const aa_touch_pkt_t *tp) {
    if (!s || !s->tls_ready) return;
    if (tp->type == 3) {
        /* KeyEvent: x = Android keycode, y = 1 (down) / 0 (up) */
        uint8_t ke[16], rep[32];
        size_t kl = pb_u32(ke, 1, tp->x);
        kl += pb_u32(ke + kl, 2, tp->y ? 1 : 0);
        kl += pb_u32(ke + kl, 3, 0);
        size_t rl = pb_u32(rep, 1, 0);
        rl += pb_bytes(rep + rl, 2, ke, kl);
        aap_send(s, CH_INPUT, 0x8001, rep, rl, 1);
        return;
    }
    /* Scale 1024x600 UI coordinates to 800x480 negotiated TouchConfig */
    uint32_t sx = (tp->x >= AA_W ? AA_W - 1 : tp->x) * 800u / AA_W;
    uint32_t sy = (tp->y >= AA_H ? AA_H - 1 : tp->y) * 480u / AA_H;
    uint8_t ptr[32], te[64], rep[96];
    size_t pl = pb_u32(ptr, 1, sx);
    pl += pb_u32(ptr + pl, 2, sy);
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
    static uint8_t dec_buf[1024 * 1024];
    const uint8_t *msg = raw;
    size_t mlen = rlen;

    if ((flags & FLAG_ENC) && s->tls_ready) {
        BIO_write(s->rbio, raw, (int)rlen);
        size_t total = 0;
        while (total < sizeof(dec_buf)) {
            int n = SSL_read(s->ssl, dec_buf + total, (int)(sizeof(dec_buf) - total));
            if (n <= 0) break;
            total += (size_t)n;
        }
        if (total == 0) return;
        msg = dec_buf;
        mlen = total;
    }
    if (mlen < 2) return;
    uint16_t mtype = (uint16_t)((msg[0] << 8) | msg[1]);
    const uint8_t *pl = msg + 2;
    size_t plen = mlen - 2;

    if (ch != CH_VIDEO || (mtype != 0x0000 && mtype != 0x0001)) {
        fprintf(stderr, "AAP rx ch=%u mtype=0x%04x len=%zu enc=%d\n", ch, mtype, plen, (flags & FLAG_ENC) ? 1 : 0);
    }

    if (ch == CH_CTRL) {
        if (mtype == 0x0001) {
            uint8_t vr[6] = {0, 1, 0, 6, 0, 0}; /* v1.6, STATUS_OK */
            aap_send(s, CH_CTRL, 0x0002, vr, sizeof(vr), 0);
        } else if (mtype == 0x0002) {
            /* Phone responded to VersionRequest -> initiate TLS ClientHello */
            int r = SSL_do_handshake(s->ssl);
            uint8_t out[4096];
            int n = BIO_read(s->wbio, out, sizeof(out));
            if (n > 0) aap_send(s, CH_CTRL, 0x0003, out, (size_t)n, 0);
            (void)r;
        } else if (mtype == 0x0003) {
            BIO_write(s->rbio, pl, (int)plen);
            int r = SSL_do_handshake(s->ssl);
            int serr = SSL_get_error(s->ssl, r);
            uint8_t out[4096];
            int n;
            while ((n = BIO_read(s->wbio, out, sizeof(out))) > 0) {
                aap_send(s, CH_CTRL, 0x0003, out, (size_t)n, 0);
            }
            if (r == 1) {
                s->tls_ready = 1;
                fprintf(stderr, "AAP TLS handshake complete!\n");
                uint8_t ok[2] = {0x08, 0x00}; /* AuthComplete: status=0 */
                aap_send(s, CH_CTRL, 0x0004, ok, 2, 0);
            } else if (serr != SSL_ERROR_WANT_READ && serr != SSL_ERROR_WANT_WRITE) {
                fprintf(stderr, "AAP TLS error r=%d serr=%d\n", r, serr);
                ERR_print_errors_fp(stderr);
            }
        } else if (mtype == 0x0005) {
            send_service_discovery(s);
        } else if (mtype == 0x000b) {
            aap_send(s, CH_CTRL, 0x000c, pl, plen, 1); /* PingResponse */
        } else if (mtype == 0x0012) {
            uint8_t req = (plen >= 2) ? pl[1] : 1;
            uint8_t state = (req == 4) ? 3 : 1; /* RELEASE->LOSS(3), else GAIN(1) */
            fprintf(stderr, "AAP AudioFocusRequest type=%u -> resp state=%u\n", req, state);
            uint8_t af[2] = {0x08, state};
            aap_send(s, CH_CTRL, 0x0013, af, 2, 1);
        } else if (mtype == 0x000d) {
            uint8_t nf[2] = {0x08, 0x01}; /* NAV_FOCUS_PROJECTED */
            aap_send(s, CH_CTRL, 0x000e, nf, 2, 1);
        } else if (mtype == 0x000f) {
            /* ByeByeRequest -> ByeByeResponse */
            aap_send(s, CH_CTRL, 0x0010, NULL, 0, 1);
            s->quit = 1;
        }
    } else if (mtype == 0x0007) {
        /* ChannelOpenRequest -> ChannelOpenResponse (STATUS_OK) */
        uint8_t ok[2] = {0x08, 0x00};
        aap_send(s, ch, 0x0008, ok, 2, 1);
    } else if (ch == CH_SENS) {
        if (mtype == 0x8001) {
            uint8_t ok[2] = {0x08, 0x00};
            aap_send(s, CH_SENS, 0x8002, ok, 2, 1);
            /* Send NightMode=true + DrivingStatus=0 */
            uint8_t ds[4] = {0x08, 0x00};
            uint8_t nm[4] = {0x08, 0x01};
            uint8_t ev[16];
            size_t el = pb_bytes(ev, 14, ds, 2);
            el += pb_bytes(ev + el, 11, nm, 2);
            aap_send(s, CH_SENS, 0x8003, ev, el, 1);
        }
    } else if (ch == CH_AUDIO || ch == CH_SPEECH || ch == CH_SYS_AUD) {
        if (mtype == 0x8000) {
            uint8_t sr[8];
            size_t sl = pb_u32(sr, 1, 2);
            sl += pb_u32(sr + sl, 2, 1);
            sl += pb_u32(sr + sl, 3, 0);
            aap_send(s, ch, 0x8003, sr, sl, 1);
        } else if (mtype == 0x0000 || mtype == 0x0001) {
            uint8_t ack[8];
            size_t al = pb_u32(ack, 1, 0);
            al += pb_u32(ack + al, 2, 1);
            aap_send(s, ch, 0x8004, ack, al, 1);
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
            aap_send(s, CH_VIDEO, 0x8008, vf, 4, 1);
        } else if (mtype == 0x8007) {
            uint8_t vf[4] = {0x08, 0x01, 0x10, 0x00}; /* VIDEO_FOCUS_PROJECTED */
            aap_send(s, CH_VIDEO, 0x8008, vf, 4, 1);
        }
    }
}

static void serve_client(int rfd, int wfd, int touch_fd, SSL_CTX *ssl_ctx) {
    aa_sess_t s;
    memset(&s, 0, sizeof(s));
    s.rfd = rfd;
    s.wfd = wfd;
    s.ssl = SSL_new(ssl_ctx);
    s.rbio = BIO_new(BIO_s_mem());
    s.wbio = BIO_new(BIO_s_mem());
    SSL_set_bio(s.ssl, s.rbio, s.wbio);
    SSL_set_connect_state(s.ssl);
    if (h264_init(&s.dec) < 0) {
        fprintf(stderr, "aa_receiver: h264_init failed\n");
        SSL_free(s.ssl);
        close(rfd);
        if (wfd != rfd) close(wfd);
        return;
    }

    /* Head unit initiates AAP VersionRequest (v1.6) */
    uint8_t vreq[4] = {0, 1, 0, 6};
    aap_send(&s, CH_CTRL, 0x0001, vreq, sizeof(vreq), 0);

    while (g_run && !s.quit) {
        struct pollfd pfd[2] = {
            { .fd = rfd, .events = POLLIN },
            { .fd = touch_fd, .events = POLLIN }
        };
        int pr = poll(pfd, touch_fd >= 0 ? 2 : 1, 500);
        if (pr < 0) { if (errno == EINTR) continue; fprintf(stderr, "poll err %d\n", errno); break; }
        if (touch_fd >= 0 && (pfd[1].revents & POLLIN)) {
            aa_touch_pkt_t tp;
            if (recv(touch_fd, &tp, sizeof(tp), 0) == sizeof(tp)) send_touch(&s, &tp);
        }
        if (pfd[0].revents & POLLIN) {
            uint8_t hdr[4];
            if (read_exact(rfd, hdr, 4) < 0) { fprintf(stderr, "read hdr EOF/err %d\n", errno); break; }
            uint8_t ch = hdr[0], flags = hdr[1];
            uint16_t sz = (uint16_t)((hdr[2] << 8) | hdr[3]);
            uint8_t frag = flags & 0x03;
            ch_reasm_t *cr = &s.reasm[ch < MAX_CH ? ch : 0];
            if (frag == FLAG_FIRST) {
                uint8_t tot[4];
                if (read_exact(rfd, tot, 4) < 0) break;
                cr->len = 0;
            } else if (frag == FLAG_BULK) {
                cr->len = 0;
            }
            if (sz > 0) {
                if (cr->len + sz > cr->cap) {
                    size_t ncap = cr->cap ? cr->cap : 65536;
                    while (ncap < cr->len + sz) ncap *= 2;
                    if (ncap > 4 * 1024 * 1024) break;
                    uint8_t *nb = realloc(cr->buf, ncap);
                    if (!nb) break;
                    cr->buf = nb;
                    cr->cap = ncap;
                }
                if (read_exact(rfd, cr->buf + cr->len, sz) < 0) break;
                cr->len += sz;
            }
            if (frag == FLAG_BULK || frag == FLAG_LAST) {
                handle_frame(&s, ch, flags, cr->buf, cr->len);
                cr->len = 0;
            }
        } else if (pfd[0].revents & (POLLERR | POLLHUP)) {
            fprintf(stderr, "poll revents=0x%x\n", pfd[0].revents);
            break;
        }
    }

    if (g_shm) g_shm->active = 0;
    for (int i = 0; i < MAX_CH; i++) free(s.reasm[i].buf);
    h264_free(&s.dec);
    SSL_free(s.ssl);
    close(rfd);
    if (wfd != rfd) close(wfd);
}

/* ---- Phone screen mirror: raw H.264 Annex-B over TCP -> double-buffered YUV420 shm ---- */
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
    setvbuf(stdout, NULL, _IOLBF, 0);

    if (argc >= 2 && strcmp(argv[1], "--mirror") == 0)
        return run_mirror(argc >= 3 ? atoi(argv[2]) : MIRROR_PORT);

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

    if (argc >= 3 && strcmp(argv[1], "--connect") == 0) {
        const char *host = argv[2];
        int port = (argc >= 4) ? atoi(argv[3]) : AAP_PORT;
        int cfd = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in dst = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
        if (inet_pton(AF_INET, host, &dst.sin_addr) != 1) {
            fprintf(stderr, "aa_receiver: invalid IP %s\n", host);
            return 1;
        }
        printf("aa_receiver: connecting to %s:%d...\n", host, port);
        if (connect(cfd, (struct sockaddr *)&dst, sizeof(dst)) < 0) {
            perror("connect");
            return 1;
        }
        int nd = 1;
        setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nd, sizeof(nd));
        printf("aa_receiver: connected to %s:%d!\n", host, port);
        serve_client(cfd, cfd, tfd, ssl_ctx);
        if (tfd >= 0) { close(tfd); unlink(AA_CTRL_SOCK); }
        SSL_CTX_free(ssl_ctx);
        return 0;
    }

    if (argc >= 3 && strcmp(argv[1], "--serial") == 0) {
        int sfd2 = open(argv[2], O_RDWR | O_NOCTTY);
        if (sfd2 < 0) { perror("open serial"); return 1; }
        struct termios tio;
        if (tcgetattr(sfd2, &tio) == 0) {
            cfmakeraw(&tio);
            tcsetattr(sfd2, TCSANOW, &tio);
        }
        fprintf(stderr, "aa_receiver: running AAP over serial %s\n", argv[2]);
        serve_client(sfd2, sfd2, tfd, ssl_ctx);
        if (tfd >= 0) { close(tfd); unlink(AA_CTRL_SOCK); }
        SSL_CTX_free(ssl_ctx);
        return 0;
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
                serve_client(cfd, cfd, tfd, ssl_ctx);
                printf("aa_receiver: phone disconnected\n");
            }
        }
    }

    if (tfd >= 0) { close(tfd); unlink(AA_CTRL_SOCK); }
    close(lfd);
    SSL_CTX_free(ssl_ctx);
    return 0;
}

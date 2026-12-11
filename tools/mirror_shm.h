#ifndef MIRROR_SHM_H
#define MIRROR_SHM_H

#include <stdint.h>

#define MIRROR_SHM_PATH "/tmp/mirror_frame"
#define MIRROR_MAGIC    0x4D495231u /* "MIR1" */
#define MIRROR_PORT     5301
#define MIRROR_CTRL_PORT 5303 /* UDP to the phone: pan/zoom/recentre/layout */
#define MIRROR_MAX_DIM  1600
#define MIRROR_BUF_SZ   (MIRROR_MAX_DIM * MIRROR_MAX_DIM * 3 / 2)

/*
 * Phone screen mirror, written by apacheos-mirror (tools/mirror_receiver.c), read by apacheos-ui.
 * Double-buffered planar YUV 4:2:0: buf[cur] holds Y (w*h), then U and V ((w/2)*(h/2) each).
 */
typedef struct {
    uint32_t magic;
    volatile uint32_t seq;
    volatile uint32_t cur;
    volatile uint32_t active;
    uint32_t w[2];
    uint32_t h[2];
    volatile uint32_t peer_ip; /* sender's IPv4, network order; 0 while disconnected */
    uint32_t pad;
    uint8_t buf[2][MIRROR_BUF_SZ];
} mirror_shm_t;

#endif

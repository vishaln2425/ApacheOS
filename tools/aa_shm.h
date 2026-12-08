#ifndef AA_SHM_H
#define AA_SHM_H

#include <stdint.h>

#define AA_SHM_PATH  "/tmp/aa_frame"
#define AA_CTRL_SOCK "/tmp/aa_ctrl.sock"
#define AA_SHM_MAGIC 0x41414652u /* "AAFR" */
#define AA_W 1024
#define AA_H 600

typedef struct {
    uint32_t magic;
    uint32_t seq;
    uint32_t width;
    uint32_t height;
    uint32_t active;
    uint32_t pixels[AA_W * AA_H];
} aa_shm_t;

typedef struct {
    uint8_t  type;   /* 0=down, 1=up, 2=move */
    uint8_t  pad[3];
    uint32_t x;      /* 0..1023 */
    uint32_t y;      /* 0..599 */
} aa_touch_pkt_t;

#endif

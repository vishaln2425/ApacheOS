#ifndef CAR3D_H
#define CAR3D_H

#include <stdint.h>

/* GPU-rendered vehicle model. Sizes are physical pixels. Returns 0 when a GPU context is up. */
int car3d_init(int w, int h);

/* Renders the car at the given orientation; returns a premultiplied ARGB image (w*h, top row first),
 * or NULL when no GPU is available. With async set, the readback is pipelined and the image
 * returned is the previous call's frame (one frame of latency, no GPU stall). */
const uint32_t *car3d_render(float yaw_deg, float pitch_deg, int async);

const char *car3d_renderer(void);

/* Which model the stage shows; the helmet falls back to the bike when helmet.frames is missing.
 * Returns 1 when the model changed. */
enum { CAR3D_BIKE, CAR3D_HELMET, CAR3D_MODELS };
int car3d_set_model(int model);

#endif

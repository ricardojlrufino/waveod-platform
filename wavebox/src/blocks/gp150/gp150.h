/* The GP-150's factory effects in C (V1.1.1, 48 kHz), each giving its module's output bit for bit. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define GP150_FRAMES 64

struct gp150_fx {
    uint32_t id;                                /* the preset id */
    const char *name;
    size_t size;                                /* of the state */
    void (*init)(void *state, const float *knobs);
    /* io: interleaved stereo, in place, up to GP150_FRAMES */
    void (*process)(void *state, float *io, int frames, const float *knobs, int enabled);
};

extern const struct gp150_fx gp150_uk45, gp150_uk45p, gp150_uk45jp, gp150_uk50, gp150_uk50p, gp150_uk50jp, gp150_ukslp, gp150_uk800, gp150_uk900;

static const struct gp150_fx *const gp150_ports[] = {
    &gp150_uk45, &gp150_uk45p, &gp150_uk45jp, &gp150_uk50, &gp150_uk50p, &gp150_uk50jp, &gp150_ukslp, &gp150_uk800, &gp150_uk900 };
#define GP150_PORTS ((int)(sizeof gp150_ports / sizeof gp150_ports[0]))

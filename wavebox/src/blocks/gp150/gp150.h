/* The GP-150's factory effects in C (V1.1.1, 48 kHz), each giving its module's output bit for bit. */
#pragma once
#include "engine/gp150/fx_host.h"      /* struct gp150_fx, and the list of ports (ports.c) */

extern const struct gp150_fx gp150_uk45, gp150_uk45p, gp150_uk45jp, gp150_uk50, gp150_uk50p, gp150_uk50jp, gp150_ukslp, gp150_uk800, gp150_uk900;

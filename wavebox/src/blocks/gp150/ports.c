/* The list of the C ports, for the engine (engine/gp150/fx_host.h). */
#include "blocks/gp150/gp150.h"

const struct gp150_fx *const gp150_ports[] = {
    &gp150_uk45, &gp150_uk45p, &gp150_uk45jp, &gp150_uk50, &gp150_uk50p, &gp150_uk50jp, &gp150_ukslp, &gp150_uk800, &gp150_uk900 };
const int gp150_port_count = (int)(sizeof gp150_ports / sizeof gp150_ports[0]);

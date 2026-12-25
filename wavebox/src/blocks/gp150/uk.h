/* What the GP-150's UK amps share: the FIR's taps at 48 kHz (before amp.h), the tapers' point. */
#pragma once
#include <stdint.h>

#define AMP_FIR_OWN
static const float AMP_FIR[20] = {      /* the pairs k and 39 - k */
    -0.000191314204f, 0.000497471716f, 0.00139504985f, 0.00247920421f, 0.00342610595f, 0.00359473098f,
    0.00221028086f, -0.00127886445f, -0.00678295735f, -0.0132582737f, -0.0186622962f, -0.0202687867f,
    -0.0153175257f, -0.00184732967f, 0.0205287617f, 0.0501641892f, 0.0834245086f, 0.115288086f, 0.140384838f,
    0.154214114f,
};
#include "blocks/amps/amp.h"      /* waveOD's */
#include "gp150.h"

/* the taper tables' point; the modules read past them outside 0..100 */
static inline int point(float knob)
{
    const int i = (int)knob;
    return i < 0 ? 0 : i > 100 ? 100 : i;
}

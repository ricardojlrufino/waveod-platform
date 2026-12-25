/*
 * The battery level the screen shows, from the voltage and the charger's status pin: a number that moves the way a
 * fuel gauge's does, not as the voltage jumps (the rules are OpenGP150's, written again here from what they do):
 *   - "calibrating" (GP_BATTERY_CALIBRATING) for the first 1.5 s, never a made-up 100 %;
 *   - the voltage is smoothed (4 s), faster just after boot and around a plug or unplug;
 *   - charging: the level holds for 3 s at the plug (the voltage jumps by the charger's drop, not the charge), is
 *     compensated for that drop, never goes above 99 and rises one point at most every 25 s;
 *   - 100 only when charging is over: the pin released, the voltage at 4.155 V or more for 6 s (or 4.185 V charging for
 *     3 minutes);
 *   - unplugged: the level holds for 3 s, then only falls: a point every 8 s, every second when it is over 2 above
 *     what the voltage says.
 * What it does not have: the power controller's flags (the pedal on USB power with no charging), so a plug is the pin.
 */
#pragma once

#include <stdint.h>

#define GP_BATTERY_CALIBRATING 255

/* every refresh of the screen; mv 0 = not read */
void gp_battery_step(int mv, int charging_pin, uint32_t now_ms);
int gp_battery_pct(void);               /* 0..100, or GP_BATTERY_CALIBRATING */
int gp_battery_charging(void);          /* actively charging: the "+" */
int gp_battery_full(void);              /* charging is over, on the charger */
/* the level for a loaded voltage and back, 0..100 */
int gp_battery_soc(int mv);
int gp_battery_mv(int pct);

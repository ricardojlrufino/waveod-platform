// box.h sem rádio: uma box com os dois amps, que aceita o que a tela manda.
#include <stdio.h>
#include <string.h>

#include "../src/box.h"

static BoxView v;
static uint32_t revision;

void boxOpen() {
  memset(&v, 0, sizeof v);
  v.link = BoxLink::On;
  v.active = v.playing = true;
  v.nmodels = v.nirs = 2;
  strcpy(v.models[0], "MasterOF");
  strcpy(v.models[1], "Walk");
  strcpy(v.irs[0], "Justice_IR");
  strcpy(v.irs[1], "WALK2N");
  v.amp[0] = {1, 1, true, false, false, -1, 0};
  v.amp[1] = {0, 0, true, false, false, 1, 0};
  v.gain = 0.3f;
  v.io = {false, "GP150", 7, {5, 6}};
  v.preset[0] = {false, "GP150", 7, {5, 6}};
  v.preset[1] = {true, "USB", 1, {1, 2}};
  v.ncards = 3;
  strcpy(v.cards[0], "PCH");
  strcpy(v.cards[1], "GP150");
  strcpy(v.cards[2], "USB");
  v.cpu = 83;
  v.uptime = 754;
  strcpy(v.ssid, "Casa");
  revision++;
}
void boxClose() {}
uint32_t boxRevision() { return revision; }
void boxRead(BoxView *out) { *out = v; }
void boxSet(const char *key, int amp, float value) {
  printf("box: %s %d %.2f\n", key, amp, value);
  if (!strcmp(key, "pan")) v.amp[amp].pan = value;
  else if (!strcmp(key, "level")) v.amp[amp].level = value;
  else if (!strcmp(key, "amute")) v.amp[amp].mute = value != 0;
  else if (!strcmp(key, "irbyp")) v.amp[amp].irbyp = value != 0;
  else if (!strcmp(key, "gain")) v.gain = value;
  else if (!strcmp(key, "mute")) v.mute = value != 0;
  revision++;
}
void boxIo(const BoxIo &io) {
  printf("box: audio %s %s in %d out %d,%d\n", io.iface ? "interface" : "sendreturn", io.card, io.in, io.out[0], io.out[1]);
  v.io = io;
  revision++;
}
void boxPower(bool on) {
  printf("box: power %d\n", on);
  v.active = v.playing = on;
  revision++;
}
void boxChain(const BoxAmp amp[2]) {
  printf("box: cadeia A %d %d %d, B %d %d %d\n", amp[0].model, amp[0].ir, amp[0].full, amp[1].model, amp[1].ir, amp[1].full);
  v.amp[0] = amp[0];
  v.amp[1] = amp[1];
  v.playing = true;
  revision++;
}

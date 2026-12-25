#include "vfx.h"

#include <ArduinoJson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
struct Spiram : ArduinoJson::Allocator {        // a memória interna fica para o rádio
  void *allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
  void deallocate(void *p) override { heap_caps_free(p); }
  void *reallocate(void *p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM); }
};
static Spiram memory;
#define DOC JsonDocument doc(&memory)
#else
#define DOC JsonDocument doc
#endif

static const struct { const char *slot; int menu; } slots[] = {{"PRE", 0}, {"WAH", 1}, {"DST", 2}, {"AMP", 4}, {"NR", 5},
                                                              {"EQ", 7},  {"MOD", 8}, {"DLY", 9}, {"RVB", 10}};

const char *vfxSlot(int menu) {
  for (const auto &s : slots)
    if (s.menu == menu) return s.slot;
  return nullptr;
}

// As fontes vão até U+00FF: aspas, travessões e afins viram os simples, o resto (emojis) sai.
void vfxText(char *to, size_t max, const char *from) {
  size_t n = 0;
  const uint8_t *p = (const uint8_t *)from;
  while (*p) {
    uint32_t c = *p++;
    int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
    if (more) c &= 0x3f >> more;
    while (more-- && (*p & 0xc0) == 0x80) c = c << 6 | (*p++ & 0x3f);
    const char *as = nullptr;
    char one[3] = {0};
    if (c == '\n' || (c >= ' ' && c < 0x7f)) one[0] = c, as = one;
    else if (c >= 0xa0 && c <= 0xff) one[0] = 0xc0 | c >> 6, one[1] = 0x80 | (c & 0x3f), as = one;
    else if (c == 0x2018 || c == 0x2019) as = "'";
    else if (c == 0x201c || c == 0x201d) as = "\"";
    else if (c >= 0x2010 && c <= 0x2015) as = "-";
    else if (c == 0x2022) as = "-";
    else if (c == 0x2026) as = "...";
    else if (c == '\t') as = " ";
    if (!as) continue;
    if (n + strlen(as) >= max) break;
    strcpy(to + n, as);
    n += strlen(as);
  }
  while (n && (to[n - 1] == ' ' || to[n - 1] == '\n')) n--;
  to[n] = 0;
}

static bool native;
void vfxNative(bool on) { native = on; }
bool vfxNative() { return native; }
// uma wavebox usa a versão vfx-arm64 e, quando o efeito não tem, a da GP-150: a box a converte (a64convert.py) ao reiniciar
bool vfxFits(const VfxItem &e) { return e.targets & (native ? VFX_FOR_ARM64 | VFX_FOR_GP150 : VFX_FOR_GP150); }
const char *vfxFile(const VfxItem &e) { return native && (e.targets & VFX_FOR_ARM64) ? e.file64 : e.file; }

static const char *str(JsonVariantConst v) { return v["stringValue"] | ""; }
static float num(JsonVariantConst v) {          // os inteiros vêm como texto
  if (v["integerValue"].is<const char *>()) return atof(v["integerValue"].as<const char *>());
  return v["doubleValue"] | 0.0f;
}

int vfxParse(const char *json, VfxItem *items, int n, char *token, int tokenMax) {
  DOC;
  token[0] = 0;
  // o Firestore aninha os campos em mapValue/fields: ports.<pedal>.file chega a 11 níveis, e o limite normal é 10
  if (deserializeJson(doc, json, DeserializationOption::NestingLimit(24)) || !doc.is<JsonObject>() || doc["error"].is<JsonObject>()) return -1;
  for (JsonObjectConst d : doc["documents"].as<JsonArrayConst>()) {
    JsonObjectConst f = d["fields"];
    const char *primary = str(f["target"]);
    auto has = [&](const char *name) {
      bool yes = !strcmp(primary, name);
      for (JsonVariantConst t : f["targets"]["arrayValue"]["values"].as<JsonArrayConst>()) yes |= !strcmp(str(t), name);
      return yes;
    };
    const bool gp150 = has("gp150"), arm64 = has("vfx-arm64");
    int menu = -1;
    for (const auto &s : slots)
      if (!strcmp(str(f["slot"]), s.slot)) menu = s.menu;
    if (!(gp150 || arm64) || menu < 0 || n >= VFX_MAX) continue;
    VfxItem &e = items[n];
    memset(&e, 0, sizeof e);
    vfxText(e.name, sizeof e.name, str(f["name"]));
    vfxText(e.author, sizeof e.author, str(f["author"]));
    vfxText(e.desc, sizeof e.desc, str(f["description"]));
    e.price = num(f["price"]);
    e.menu = menu;
    e.dsp = num(f["dsp"]);
    e.version = f["version"].isNull() ? 1 : num(f["version"]);
    e.fxid = strtoul(str(f["fxid"]), nullptr, 16);
    snprintf(e.id, sizeof e.id, "%s", strrchr(d["name"] | "/", '/') + 1);
    e.targets = (gp150 ? VFX_FOR_GP150 : 0) | (arm64 ? VFX_FOR_ARM64 : 0);
    // o arquivo de cada pedal: o da versão posta (ports), ou o do efeito quando ele nasceu para esse pedal
    auto fileOf = [&](const char *name, char *to, size_t max) {
      const char *file = str(f["ports"]["mapValue"]["fields"][name]["mapValue"]["fields"]["file"]);
      if (!*file && (!strcmp(primary, name) || (!*primary && !strcmp(name, "gp150")))) file = str(f["files"]["mapValue"]["fields"]["vfx"]);
      if (*file) snprintf(to, max, "%s", file);
      else snprintf(to, max, "%s.vfx", name);
    };
    fileOf("gp150", e.file, sizeof e.file);
    fileOf("vfx-arm64", e.file64, sizeof e.file64);
    snprintf(e.cover, sizeof e.cover, "%s", str(f["files"]["mapValue"]["fields"]["cover"]));
    if (e.name[0]) n++;
  }
  snprintf(token, tokenMax, "%s", doc["nextPageToken"] | "");
  return n;
}

std::string vfxField(const char *json, const char *name) {
  DOC;
  return deserializeJson(doc, json) ? "" : doc[name] | "";
}

int vfxBox(const char *json, uint8_t *box, int max) {
  DOC;
  if (deserializeJson(doc, json)) return 0;
  for (int pass = 0; pass < 2; pass++)
  for (JsonObjectConst b : doc["builds"].as<JsonArrayConst>()) {
    if (strcmp(b["target"] | "", native && !pass ? "vfx-arm64" : "gp150")) continue;
    const char *p = b["binary"]["data"] | "";
    uint32_t bits = 0;
    int n = 0, have = 0;
    for (; *p && *p != '='; p++) {
      static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
      const char *d = strchr(digits, *p);
      if (!d) return 0;
      bits = bits << 6 | (uint32_t)(d - digits);
      if ((have += 6) < 8) continue;
      if (n == max) return 0;
      box[n++] = bits >> (have -= 8);
    }
    return n;
  }
  return 0;
}

void vfxSort(VfxItem *items, int n) {
  qsort(items, n, sizeof *items, [](const void *a, const void *b) {
    return strcasecmp(((const VfxItem *)a)->name, ((const VfxItem *)b)->name);
  });
}

#include "cover.h"

#include <stdlib.h>
#include <string.h>
#include <webp/decode.h>

#include "net.h"

#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
static void *room(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
#else
static void *room(size_t n) { return malloc(n); }
#endif

void coverFree(Cover *c) {
  if (c->pixels) lv_image_cache_drop(&c->image);
  free(c->pixels);
  memset(c, 0, sizeof *c);
}

bool coverLoad(Cover *c, const VfxItem &item, int height) {
  coverFree(c);
  uint8_t *file;
  const int n = netCover(item, &file);
  WebPDecoderConfig w;
  if (!n) return false;
  if (WebPInitDecoderConfig(&w) && WebPGetFeatures(file, n, &w.input) == VP8_STATUS_OK && w.input.height >= height && w.input.width <= 1024 &&
      w.input.height <= 1024) {
    const int width = LV_MAX(1, w.input.width * height / w.input.height);
    c->pixels = room(width * height * 4);
    if (c->pixels) {
      w.options.use_scaling = 1;
      w.options.scaled_width = width;
      w.options.scaled_height = height;
      w.output.colorspace = MODE_BGRA;
      w.output.is_external_memory = 1;
      w.output.u.RGBA = {(uint8_t *)c->pixels, width * 4, (size_t)(width * height * 4)};
      if (WebPDecode(file, n, &w) == VP8_STATUS_OK) {
        c->image.header.magic = LV_IMAGE_HEADER_MAGIC;
        c->image.header.cf = LV_COLOR_FORMAT_ARGB8888;
        c->image.header.w = width;
        c->image.header.h = height;
        c->image.header.stride = width * 4;
        c->image.data_size = width * height * 4;
        c->image.data = (const uint8_t *)c->pixels;
      } else {
        coverFree(c);
      }
    }
  }
  free(file);
  return c->pixels;
}

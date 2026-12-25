/* A memória do LVGL na PSRAM (LV_STDLIB_CUSTOM): a interna fica para o Bluetooth, o Wi-Fi e o TLS. */
#include <esp_heap_caps.h>
#include "lvgl.h"

void lv_mem_init(void) {}
void lv_mem_deinit(void) {}
lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes) { (void)mem; (void)bytes; return NULL; }
void lv_mem_remove_pool(lv_mem_pool_t pool) { (void)pool; }
void *lv_malloc_core(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
void *lv_realloc_core(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM); }
void lv_free_core(void *p) { heap_caps_free(p); }
void lv_mem_monitor_core(lv_mem_monitor_t *m) { (void)m; }
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }

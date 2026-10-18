/* Synthetic FreeRTOS/LCD harness; includes the actual patched SDK source. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#define IRAM_ATTR
#define ESP_OK 0
#define ESP_FAIL -1
#define pdFALSE 0
#define pdTRUE 1
#define pdPASS 1
#define portMAX_DELAY UINT32_MAX
#define portTICK_PERIOD_MS 10
#define pdMS_TO_TICKS(ms) ((ms) / portTICK_PERIOD_MS)
#define MUSE_UI_CORE 1
#define MUSE_UI_PRIORITY 5
#define MALLOC_CAP_DMA 1
#define MALLOC_CAP_INTERNAL 2
#define LV_COLOR_FORMAT_RGB565_SWAPPED 1
typedef int esp_err_t;
typedef int BaseType_t;
typedef uint32_t TickType_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL_SAFE(p) ((void)(p))
#define portEXIT_CRITICAL_SAFE(p) ((void)(p))
typedef struct { unsigned count, max; } semaphore_t;
typedef semaphore_t *SemaphoreHandle_t;
typedef struct { unsigned count, size; unsigned char item[128]; } queue_t;
typedef queue_t *QueueHandle_t;
typedef struct { int unused; } lv_display_t;
typedef void *esp_lcd_panel_handle_t;
typedef void *esp_lcd_panel_io_handle_t;
typedef void esp_lcd_panel_io_event_data_t;
typedef struct {
    bool (*on_color_trans_done)(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t *, void *);
} esp_lcd_panel_io_callbacks_t;
typedef struct { void *panel, *panel_io; struct { int buffer_height; bool use_psram, require_double_buffer; } profile; } esp_lv_adapter_display_config_t;
typedef struct {
    esp_err_t (*custom_draw_bitmap)(lv_display_t *, void *, int, int, int, int, const void *, void *);
} esp_lv_adapter_draw_bitmap_callbacks_t;
static TickType_t now;
static jmp_buf escape;
static int flush_ready, waits, fail_draw, immediate, block_draw, lose_dma, wait_hooks;
static int pending_dma, submitted_count;
static void *dma_buffer;
static lv_display_t display;
static bool (*done_cb)(void *, void *, void *);
static void deliver(void);
static unsigned uxSemaphoreGetCount(SemaphoreHandle_t s) { return s->count; }
static SemaphoreHandle_t xSemaphoreCreateCounting(unsigned max, unsigned initial) {
    SemaphoreHandle_t s = calloc(1, sizeof(*s)); assert(s); s->max = max; s->count = initial; return s;
}
static SemaphoreHandle_t xSemaphoreCreateBinary(void) { return xSemaphoreCreateCounting(1, 0); }
static SemaphoreHandle_t xSemaphoreCreateMutex(void) { return xSemaphoreCreateCounting(1, 1); }
static SemaphoreHandle_t discard_signal;
static int xSemaphoreGive(SemaphoreHandle_t s) { if (s == discard_signal || s->count == s->max) return pdFALSE; s->count++; return pdTRUE; }
static int xSemaphoreGiveFromISR(SemaphoreHandle_t s, BaseType_t *w) { (void)w; return xSemaphoreGive(s); }
static int xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks) {
    if (s->count) { s->count--; return pdTRUE; }
    assert(ticks != portMAX_DELAY); /* Normal sender never exhausts its two buffers. */
    waits++; now += ticks;
    if (lose_dma && waits == 10) longjmp(escape, 2);
    if (!lose_dma && waits == 3) deliver(); /* two spurious/timeout wakeups first */
    if (s->count) { s->count--; return pdTRUE; }
    return pdFALSE;
}
static QueueHandle_t xQueueCreate(unsigned cap, unsigned size) {
    (void)cap; QueueHandle_t q = calloc(1, sizeof(*q)); assert(q && size <= sizeof(q->item)); q->size = size; return q;
}
static int xQueueSend(QueueHandle_t q, const void *item, TickType_t ticks) {
    (void)ticks; if (q->count) return pdFALSE; memcpy(q->item, item, q->size); q->count++; return pdTRUE;
}
static int xQueueReceive(QueueHandle_t q, void *item, TickType_t ticks) {
    (void)ticks; if (!q->count) longjmp(escape, 1); memcpy(item, q->item, q->size); q->count--; return pdTRUE;
}
static unsigned uxQueueMessagesWaiting(QueueHandle_t q) { return q->count; }
static int xTaskCreatePinnedToCore(void (*fn)(void *), const char *name, unsigned stack, void *arg, int prio, void *handle, int core) {
    (void)fn; (void)name; (void)stack; (void)arg; (void)prio; (void)handle; assert(core == 0 || core == 1); return pdPASS;
}
static void *xTaskGetCurrentTaskHandle(void) { return NULL; }
static int xTaskGetCoreID(void *h) { (void)h; return 1; }
static int xPortGetCoreID(void) { return 1; }
static TickType_t xTaskGetTickCount(void) { return now; }
static TickType_t xTaskGetTickCountFromISR(void) { return now; }
static void vTaskDelay(TickType_t ticks) { now += ticks; longjmp(escape, 3); }
static void *heap_caps_malloc(size_t n, unsigned caps) { (void)caps; return malloc(n); }
static void test_log(const char *tag, const char *format, ...) { (void)tag; (void)format; }
#define ESP_LOGE test_log
#define ESP_LOGW test_log
static int esp_lcd_panel_io_register_event_callbacks(void *io, const esp_lcd_panel_io_callbacks_t *cb, void *ctx) {
    (void)io; (void)ctx; done_cb = cb->on_color_trans_done; return 0;
}
static void esp_lv_adapter_set_default_display_idf_callback_registration_enabled(bool x) { (void)x; }
static lv_display_t *esp_lv_adapter_register_display(void *cfg) { (void)cfg; return &display; }
static void lv_display_set_color_format(void *d, int f) { (void)d; (void)f; }
static void esp_lv_adapter_set_draw_bitmap_callbacks(void *d, const void *cb, void *ctx) { (void)d; (void)cb; (void)ctx; }
static void lv_display_set_flush_wait_cb(void *d, void (*cb)(lv_display_t *)) { (void)d; assert(cb); wait_hooks++; }
static void lv_display_flush_ready(void *d) { (void)d; flush_ready++; }
static bool esp_lv_adapter_display_notify_color_trans_done_from_isr(void *d) { lv_display_flush_ready(d); return false; }
static int esp_lcd_panel_draw_bitmap(void *p, int x1, int y1, int x2, int y2, const void *data) {
    (void)p; (void)x1; (void)y1; (void)x2; (void)y2;
    /* The real driver drains the preceding transfer in its polling commands. */
    if (pending_dma) { assert(data != dma_buffer); deliver(); }
    submitted_count++;
    if (block_draw) longjmp(escape, 4); /* blocked acquire, no return or callback */
    if (fail_draw) { fail_draw = 0; return ESP_FAIL; }
    pending_dma = 1; dma_buffer = (void *)data;
    if (immediate) deliver();
    return ESP_OK;
}
typedef void *spi_bus_lock_handle_t;
enum { SPI2_HOST = 1 };
static void *spi_bus_lock_get_by_id(int id) { (void)id; return NULL; }
static void *spi_bus_lock_get_acquiring_dev(void *bus) { (void)bus; return NULL; }
static int spi_bus_lock_get_dev_id(void *dev) { (void)dev; return -1; }
static bool spi_bus_lock_bg_req_exist(void *bus) { (void)bus; return false; }
typedef struct { struct { uint32_t val; } dma_int_raw, dma_int_ena; } spi_dev_t;
static spi_dev_t hardware;
#define SPI_LL_GET_HW(id) ((void)(id), &hardware)
static bool spi_ll_usr_is_done(spi_dev_t *hw) { (void)hw; return true; }

/* PATCHED_SOURCE */

static void deliver(void) {
    assert(pending_dma); pending_dma = 0; assert(done_cb); done_cb(NULL, NULL, NULL);
}
static void worker(void) { int result = setjmp(escape); if (!result) send_bands(NULL); assert(result == 1 || result == 4); }
static void init(void) {
    now = 100; flush_ready = waits = pending_dma = submitted_count = 0;
    fail_draw = immediate = block_draw = lose_dma = 0;
    discard_signal = NULL;
    assert(muse_lcd_bands_register((esp_lv_adapter_display_config_t){0}, 8, 32));
    memset(&s_progress, 0, sizeof(s_progress));
    memset(&s_frozen, 0, sizeof(s_frozen));
    s_chunks_out = 0; s_flush_pending = false;
}
static void cleanup(void) {
    free(s_bands); free(s_call_lock); free(s_call_done); free(s_chunk_free);
    free(s_chunk[0]); free(s_chunk[1]); free(s_flush_done);
}
static void submit(int rows) {
    static uint8_t pixels[128];
    assert(queue_band(&display, NULL, 0, 0, 4, rows, pixels, NULL) == ESP_OK);
    worker();
}
static void test_normal_and_early_completion(void) {
    init(); submit(16);
    assert(submitted_count == 4 && s_chunks_out == 1 && s_flush_pending);
    assert(uxSemaphoreGetCount(s_chunk_free) == 1 && flush_ready == 0);
    wait_for_band(&display);
    assert(waits == 3 && !s_flush_pending && flush_ready == 1);
    assert(s_progress.submitted == 4 && s_progress.completed == 4 && s_progress.returned == 4);
    assert(uxSemaphoreGetCount(s_chunk_free) == 2 && !capture_stall(now + 10000));
    /* Completion before the waiter must not require a new semaphore signal. */
    immediate = 1; waits = 0; submit(4); wait_for_band(&display);
    assert(waits == 0 && !s_flush_pending && flush_ready == 2);
    /* A lost wakeup signal with a real completion is handled by predicate polling. */
    immediate = 0; waits = 0; discard_signal = s_flush_done; submit(4);
    while (s_flush_done->count) s_flush_done->count--;
    wait_for_band(&display);
    assert(waits == 3 && !s_flush_pending && flush_ready == 3);
    cleanup();
}
static void test_lost_callback_keeps_buffer_owned(void) {
    init(); submit(4); lose_dma = 1;
    int result = setjmp(escape);
    if (!result) { wait_for_band(&display); assert(!"wait returned while DMA owned the buffer"); }
    assert(result == 2 && s_flush_pending && s_chunks_out == 1 && flush_ready == 0);
    assert(uxSemaphoreGetCount(s_chunk_free) == 1);
    assert(capture_stall(now + pdMS_TO_TICKS(3000)));
    lcd_progress_t frozen = s_frozen.progress;
    /* A genuinely late completion may release the buffer; the first snapshot stays. */
    deliver(); wait_for_band(&display);
    assert(flush_ready == 1 && !s_flush_pending && uxSemaphoreGetCount(s_chunk_free) == 2);
    assert(!capture_stall(now + 10000));
    assert(!memcmp(&frozen, &s_frozen.progress, sizeof(frozen)));
    cleanup();
}
static void test_spi_acquire_stall(void) {
    init(); block_draw = 1; submit(4);
    assert(s_progress.phase == LCD_DRAW && s_progress.returned == 0 && s_progress.completed == 0);
    assert(capture_stall(now + pdMS_TO_TICKS(2100)));
    assert(s_frozen.chunks == 1 && s_frozen.pending == 1 && flush_ready == 0);
    assert(s_frozen.progress.submitted == 1 && s_frozen.progress.count <= LCD_TRACE_COUNT);
    assert(!capture_stall(now + 10000)); /* one report, no restart or forced completion */
    cleanup();
}
static void test_failed_submit_reject_and_tick_wrap(void) {
    init(); fail_draw = 1; submit(4); wait_for_band(&display);
    assert(!s_flush_pending && s_chunks_out == 0 && flush_ready == 1);
    assert(uxSemaphoreGetCount(s_chunk_free) == 2);
    s_bands->count = 1;
    assert(queue_band(&display, NULL, 0, 0, 4, 4, "synthetic", NULL) == ESP_FAIL);
    assert(!s_flush_pending);
    s_flush_pending = true; s_progress.progress = UINT32_MAX - 50;
    assert(!capture_stall(40)); assert(capture_stall(250));
    assert(s_progress.count <= LCD_TRACE_COUNT);
    cleanup();
}
int main(void) {
    test_normal_and_early_completion();
    test_lost_callback_keeps_buffer_owned();
    test_spi_acquire_stall();
    test_failed_submit_reject_and_tick_wrap();
    puts("PASS LCD: early/late/lost completion, yielding wait, SPI stall, ownership, errors, tick wrap");
}

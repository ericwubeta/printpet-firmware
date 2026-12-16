#include "camera_review_common.h"
#include "app_notify.h"
#include <setjmp.h>

typedef unsigned TickType_t;
typedef void *TaskHandle_t;
typedef int esp_err_t;
#define pdPASS 1
#define ESP_OK 0
#define ESP_LOGW(...) ((void)0)

static void notify_task(void *arg);

static jmp_buf pause_test;
static unsigned notices, ticks, first_audio, last_audio, closed_at;
static unsigned volume, peak, writes;
static unsigned level = 60;
static bool enabled = true;
static bool s_opened;
static uint32_t s_hz;

bool app_settings_key_sound(void) { return enabled; }
unsigned app_settings_key_volume(void) { return level; }
int xTaskCreate(void (*entry)(void *), const char *name, unsigned stack, void *arg,
                unsigned priority, TaskHandle_t *task)
{
    (void)name; (void)stack; (void)arg; (void)priority;
    assert(entry == notify_task);
    *task = (void *)1;
    return pdPASS;
}
void xTaskNotifyGive(TaskHandle_t task) { assert(task != NULL); notices++; }
uint32_t ulTaskNotifyTake(int clear, TickType_t timeout)
{
    (void)clear; (void)timeout;
    if (!notices) longjmp(pause_test, 1);
    notices = 0;
    return 1;
}
void vTaskDelay(TickType_t delay) { ticks += delay; }

esp_err_t bsp_audio_set_format(uint32_t rate, uint8_t bits, uint8_t channels)
{
    assert(rate == 16000 && bits == 16 && channels == 1);
    s_hz = rate;
    s_opened = true;
    return ESP_OK;
}
void bsp_audio_set_volume(uint8_t value) { volume = value; }
esp_err_t bsp_audio_write(const void *pcm, size_t bytes)
{
    const int16_t *samples = pcm;
    size_t n = bytes / sizeof(*samples);
    for (size_t i = 0; i < n; ++i) {
        unsigned value = samples[i] < 0 ? (unsigned)-(int)samples[i] : (unsigned)samples[i];
        if (value > peak) peak = value;
    }
    // The SDK writes into recycled 240-frame buffers, not synchronously to
    // the speaker. At 16 kHz a six-descriptor ring spans 90 ms.
    ticks += (unsigned)((n + 239) / 240) * 15;
    if (peak && !first_audio) first_audio = (ticks - (unsigned)((n + 239) / 240) * 15) + 90;
    if (peak) last_audio = ticks + 90;
    writes++;
    return ESP_OK;
}
/* @DMA@ */
/* @DRAIN@ */
esp_err_t bsp_audio_close(void) { closed_at = ticks; return ESP_OK; }

/* @NOTIFY@ */

static void pump(void)
{
    if (setjmp(pause_test) == 0) notify_task(NULL);
}

int main(void)
{
    app_notify_init();
    app_notify_key();
    pump();
    printf("First audible DMA cycle at %u ms, latest playback boundary at %u ms, codec closed at %u ms.\n",
           first_audio, last_audio, closed_at);
    if (!writes || !peak || !first_audio || closed_at < last_audio) return 1;
    if (volume != level) return 2;
    unsigned initial_writes = writes;
    level = 20;
    app_notify_key();
    pump();
    if (volume != 20 || writes != initial_writes * 2) return 3;
    level = 0;
    app_notify_key();
    pump();
    if (writes != initial_writes * 2) return 4;
    level = 80;
    enabled = false;
    app_notify_key();
    pump();
    if (writes != initial_writes * 2) return 5;
    puts("PASS: drain before mute, selected key volume, zero volume and disabled key tone");
    return 0;
}

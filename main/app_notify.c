// Fixed character phrases in Flash, decoded256 samples at a time.
#include "printpet_text.h"
#include "app_notify.h"
#include "app_config.h"
#include "app_settings.h"
#include "app_spirit_skins.h"
#include "spirit_adpcm.h"
#include "spirit_page_voice_assets.h"
#include "spirit_voice_assets.h"
#include "spirit_external_assets.h"
#include "bsp_audio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdint.h>

static atomic_uint s_busy;
static atomic_bool s_key_pending;
static atomic_uint s_pending[CFG_MACHINE_MAX];
static atomic_uint s_epoch[CFG_MACHINE_MAX];
static unsigned s_cursor;

enum {
    SKIN_MASK = 7,
    MACHINE_SHIFT = 3,
    MACHINE_MASK = 7,
    KIND_SHIFT = 6,
    KIND_MASK = 15,
    REQUEST_PRESENT = 1u << 10,
    EPOCH_SHIFT = 11,
};
#define EPOCH_MASK (UINT32_MAX >> EPOCH_SHIFT)
_Static_assert(CFG_MACHINE_MAX <= MACHINE_MASK + 1, "Voice request must fit the printer index");
_Static_assert(SPIRIT_SKIN_COUNT <= SKIN_MASK + 1, "Voice request must fit the skin index");

// Verbatim text of the 20 linked ADPCM clips
// (assets/images/print-spirit/v210-voice-v01/manifest.json). The bubble only
// displays this text; it does not synthesize or add audio.
static const char *const s_voice_text[4][5] = {
    {PP_TEXT("我盯着呢，你先忙呀。", "I'll keep watch."), PP_TEXT("嗯？怎么停住啦？帮我看看。", "It's paused. Take a look?"), PP_TEXT("完成啦，快来看呀！", "Done! Come see."),
     PP_TEXT("这次没完成，先看看哪里不对。", "It stopped early. Let's check."), PP_TEXT("明确缺料啦，帮我补充耗材呀。", "Out of filament. Add some?")},
    {PP_TEXT("我在这里看着进度。", "I'm watching the progress."), PP_TEXT("暂停原因还不清楚，一起看看吧。", "Paused. Let's check why."), PP_TEXT("打印完成了，可以验收啦。", "It's ready to pick up."),
     PP_TEXT("这次没有完成，我们先检查原因。", "The print stopped. Check why."), PP_TEXT("打印机报告缺料，请补充耗材。", "Out of filament. Load a spool.")},
    {PP_TEXT("状态已核对，继续观察。", "Everything looks good."), PP_TEXT("检测到暂停，请检查原因。", "Paused. Check the printer."), PP_TEXT("打印完成，请验收。", "Print complete. Check your part."),
     PP_TEXT("任务未完成，请检查告警。", "Print incomplete. Check alerts."), PP_TEXT("收到缺料报告，请补充耗材。", "Load filament to continue.")},
    {PP_TEXT("我盯着呢，你忙你的。", "I've got it covered."), PP_TEXT("嗯？停住了，过来看看？", "Hmm, it's paused."), PP_TEXT("完成了，去收下战果吧。", "Done. Go claim your prize."),
     PP_TEXT("没完成，先把原因找出来。", "Stopped. Check the cause."), PP_TEXT("缺料了，过来补点耗材吧。", "Time for more filament.")},
};

// Scene-specific detail-page lines (v218-page-voice-v03), indexed by
// [role][page][variant] with page 0=温度 1=耗材 2=设备. Variant 1 is an
// alternate wording used on a later entry so repeats do not feel identical.
static const char *const s_page_text[4][3][2] = {
    {{PP_TEXT("温度我盯着呀。", "Watching the temps."), PP_TEXT("温度记下了。", "Temps noted.")},
     {PP_TEXT("耗材我记着呀。", "Watching the spool."), PP_TEXT("耗材记下了。", "Filament noted.")},
     {PP_TEXT("连接我看着呀。", "Watching the signal."), PP_TEXT("信号盯住了。", "Signal noted.")}},
    {{PP_TEXT("温度我看着呢。", "I'm watching the temps."), PP_TEXT("温度留意着。", "Keeping an eye on temps.")},
     {PP_TEXT("耗材我看着呢。", "I'm watching the spool."), PP_TEXT("耗材留意着。", "Keeping an eye on filament.")},
     {PP_TEXT("连接我看着呢。", "I'm watching the connection."), PP_TEXT("连接留意着。", "Keeping an eye on the signal.")}},
    {{PP_TEXT("温度已核对。", "Temps checked."), PP_TEXT("温度已确认。", "Temps verified.")},
     {PP_TEXT("耗材已核对。", "Filament checked."), PP_TEXT("耗材已确认。", "Filament verified.")},
     {PP_TEXT("连接已核对。", "Connection checked."), PP_TEXT("连接已确认。", "Connection verified.")}},
    {{PP_TEXT("温度我盯着。", "Got the temps."), PP_TEXT("温度看过了。", "Temps look good.")},
     {PP_TEXT("耗材我盯着。", "Got the filament."), PP_TEXT("耗材看过了。", "Filament checked.")},
     {PP_TEXT("连接我盯着。", "Got the signal."), PP_TEXT("网络看过了。", "Signal checked.")}},
};

static unsigned priority(unsigned request)
{
    if(!request) return 0;
    unsigned kind=(request >> KIND_SHIFT) & KIND_MASK;
    return kind==3 ? 5 : kind==4 ? 4 : kind==1 ? 3 : kind==2 ? 2 : 1;
}

static unsigned pending_priority(void)
{
    unsigned best=0;
    for (unsigned i = 0; i < CFG_MACHINE_MAX; i++) {
        unsigned pending = priority(atomic_load(&s_pending[i]));
        if (pending > best) best = pending;
    }
    return best;
}

static unsigned take_next(void)
{
    unsigned best=pending_priority();
    if(!best) return 0;
    for (unsigned j = 1; j <= CFG_MACHINE_MAX; j++) {
        unsigned i = (s_cursor + j) % CFG_MACHINE_MAX;
        if(priority(atomic_load(&s_pending[i]))==best) {
            s_cursor=i;
            return atomic_exchange_explicit(&s_pending[i],0,memory_order_acquire);
        }
    }
    return 0;
}

static void play_clip(const spirit_voice_clip_t *clip, unsigned request, unsigned epoch);

static void play_key(void)
{
    unsigned volume = app_settings_key_volume();
    if (!volume || bsp_audio_set_format(16000, 16, 1) != ESP_OK) return;
    bsp_audio_set_volume((uint8_t)volume);
    enum { DURATION = 720, FADE = 64 };
    static const int16_t wave[] = {0, 12539, 23169, 30272, 32767, 30272, 23169, 12539, 0, -12539, -23169, -30272, -32767, -30272, -23169, -12539};
    int16_t samples[256];
    for (unsigned start = 0; start < DURATION;) {
        unsigned count = DURATION - start;
        if (count > sizeof(samples) / sizeof(*samples)) count = sizeof(samples) / sizeof(*samples);
        for (unsigned i = 0; i < count; ++i) {
            unsigned at = start + i;
            unsigned envelope = at < DURATION - at ? at : DURATION - at;
            if (envelope > FADE) envelope = FADE;
            samples[i] = (int16_t)((int32_t)wave[at & 15] * (int)envelope / FADE);
        }
        if (bsp_audio_write(samples, count * sizeof(samples[0])) != ESP_OK) {
            ESP_LOGW("spirit_voice", "Key tone PCM write failed");
            break;
        }
        start += count;
    }
    bsp_audio_wait_playback();
    bsp_audio_close();
}

static void speech_worker(void *argument)
{
    bool key = argument != NULL;
    ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
    if (key && !pending_priority() && app_settings_key_sound()) play_key();
    for (;;) {
        unsigned request=take_next();
        if(!request) break;
        unsigned skin = request & SKIN_MASK;
        unsigned machine = (request >> MACHINE_SHIFT) & MACHINE_MASK;
        unsigned kind = (request >> KIND_SHIFT) & KIND_MASK;
        unsigned epoch = request >> EPOCH_SHIFT;
        const spirit_voice_clip_t *clip;
        if (skin >= 4) {
            clip = spirit_external_voice(skin, kind);
        } else if (kind < 5) {
            clip = &spirit_voices[skin][kind];
        } else {
            unsigned index = kind - 5;          // page * 2 + variant
            clip = &spirit_page_voices[skin][index / 2][index % 2];
        }
        if (!clip) continue;
        if(epoch!=(atomic_load(&s_epoch[machine])&EPOCH_MASK)) continue;
        play_clip(clip, request, epoch);
        ESP_LOGI("spirit_voice","after: internal free=%u biggest=%u",(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
    atomic_store_explicit(&s_busy,0,memory_order_release);
    // Work racing teardown stays pending; the next LVGL poll retries it.
    vTaskDelete(NULL);
}

// Clips may carry their own rate (8kHz page hints) or 0 for the historical
// 12kHz event set; the codec is opened per clip so mixing rates is safe.
// A higher-priority request or an epoch bump stops playback mid-clip.
static void play_clip(const spirit_voice_clip_t *clip, unsigned request, unsigned epoch)
{
    uint16_t rate = clip->rate ? clip->rate : 12000;
    ESP_LOGI("spirit_voice","before: internal free=%u biggest=%u",(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if(bsp_audio_set_format(rate,16,1)!=ESP_OK) return;
    bsp_audio_set_volume((uint8_t)app_settings_volume());
    spirit_adpcm_t state={0}; int16_t buffer[256];
    unsigned machine = (request >> MACHINE_SHIFT) & MACHINE_MASK;
    for(uint32_t at=0; at<clip->samples;) {
        if(epoch!=(atomic_load(&s_epoch[machine])&EPOCH_MASK) || pending_priority()>priority(request)) break;
        unsigned count=clip->samples-at>256 ? 256 : clip->samples-at;
        for(unsigned i=0; i<count; i++,at++) {
            unsigned packed=clip->data[at/2];
            buffer[i]=spirit_adpcm_decode(&state,(at&1) ? packed>>4 : packed&15);
        }
        if(bsp_audio_write(buffer,count*sizeof(buffer[0]))!=ESP_OK) break;
    }
    vTaskDelay(pdMS_TO_TICKS(30)); bsp_audio_close();
}

void app_notify_init(void) { } // No permanently reserved8KiB idle task.

void app_notify_key(void)
{
    if (app_settings_key_sound() && app_settings_key_volume() && !atomic_load(&s_busy))
        atomic_store(&s_key_pending, true);
}

void app_notify_poll(void)
{
    bool key = atomic_exchange(&s_key_pending, false);
    if ((!pending_priority() && !key) || app_spirit_bindings_busy()) return;
    if(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 8192 ||
       heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < 12288) return;
    unsigned expected=0;
    if(!atomic_compare_exchange_strong(&s_busy,&expected,1)) return;
    TaskHandle_t task=NULL;
    if(xTaskCreate(speech_worker,"spirit_voice",8192,key ? &s_key_pending : NULL,3,&task)!=pdPASS) {
        atomic_store(&s_busy,0); return;
    }
    xTaskNotifyGive(task);
}

void app_notify_epoch(int machine)
{
    if(machine>=0 && machine<CFG_MACHINE_MAX) {
        atomic_fetch_add(&s_epoch[machine],1);
        atomic_store(&s_pending[machine],0);
    }
}

bool app_notify_busy(void)
{
    return atomic_load_explicit(&s_busy,memory_order_acquire) != 0;
}

const char *app_notify_voice_text(unsigned skin, unsigned kind)
{
    if (skin >= 4) return kind < 5 ? spirit_external_voice_text(skin, kind) : NULL;
    return kind < 5 ? s_voice_text[skin][kind] : NULL;
}

const char *app_notify_page_text(unsigned skin, unsigned page, unsigned variant)
{
    if (skin >= 4) return page < 3 && variant < 2 ? spirit_external_voice_text(skin, 5 + page * 2 + variant) : NULL;
    return page < 3 && variant < 2 ? s_page_text[skin][page][variant] : NULL;
}

void app_notify_page_voice(int machine, unsigned skin, unsigned page, unsigned variant)
{
    if (page >= 3 || variant >= 2) return;
    app_notify_voice(machine, skin, 5 + page * 2 + variant);
}

void app_notify_voice(int machine, unsigned skin, unsigned kind)
{
    if(machine<0 || machine>=CFG_MACHINE_MAX || skin>=SPIRIT_SKIN_COUNT || kind>10) return;
    if (skin >= 4 && !spirit_external_voice(skin, kind)) return;
    unsigned request = REQUEST_PRESENT | skin | ((unsigned)machine << MACHINE_SHIFT) |
                       (kind << KIND_SHIFT) | ((atomic_load(&s_epoch[machine]) & EPOCH_MASK) << EPOCH_SHIFT);
    unsigned pending=atomic_load(&s_pending[machine]);
    if(pending && priority(pending)>priority(request)) return;
    atomic_store_explicit(&s_pending[machine],request,memory_order_release);
    app_notify_poll();
}

void app_notify_trigger(notify_kind_t kind)
{
    if(kind>=NOTIFY_FINISH && kind<=NOTIFY_PAUSE) {
        unsigned voice_kind=kind==NOTIFY_FINISH ? 2 : kind==NOTIFY_FAIL ? 3 : 1;
        app_notify_voice(0,app_spirit_skin_for_machine(0),voice_kind);
    }
}

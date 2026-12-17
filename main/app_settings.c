#include "printpet_text.h"
#include "app_settings.h"
#include "app_notify.h"
#include "font_zh.h"
#include "ui_pixel.h"
#include "esp_log.h"
#include "nvs.h"

#include <stdatomic.h>

#define SETTINGS_NAMESPACE "core_settings"
#define SETTINGS_KEY "basic_v1"
#define KEY_VOLUME "key_volume"
#define KEY_VOLUME_STEP 10u

static const unsigned screen_choices[] = {15, APP_SETTINGS_DEFAULT_SCREEN_SECONDS, 60, 120, 300, 0};
enum { CHOICE_COUNT = sizeof(screen_choices) / sizeof(*screen_choices) };
enum { KEY_SOUND, KEY_SOUND_VOLUME, SCREEN_TIME, ROWS };
static atomic_bool s_key_sound;
static atomic_uint s_key_volume = APP_SETTINGS_DEFAULT_KEY_VOLUME;
static atomic_uint s_screen_seconds = APP_SETTINGS_DEFAULT_SCREEN_SECONDS;
static lv_obj_t *s_screen;
static lv_obj_t *s_row[ROWS], *s_value[ROWS];
static lv_timer_t *s_save_timer;
static unsigned s_selected;

static unsigned screen_choice(unsigned seconds)
{
    for (unsigned i = 0; i < CHOICE_COUNT; i++)
        if (screen_choices[i] == seconds) return i;
    return 1;   // 30 seconds was the fixed Core timeout before settings existed.
}

void app_settings_init(void)
{
    uint16_t values[2];
    size_t size = sizeof(values);
    atomic_store(&s_key_sound, false);
    atomic_store(&s_key_volume, APP_SETTINGS_DEFAULT_KEY_VOLUME);
    atomic_store(&s_screen_seconds, APP_SETTINGS_DEFAULT_SCREEN_SECONDS);
    nvs_handle_t nvs;
    if (nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) return;
    if (nvs_get_blob(nvs, SETTINGS_KEY, values, &size) == ESP_OK && size == sizeof(values)) {
        atomic_store(&s_key_sound, values[0] == 1);
        atomic_store(&s_screen_seconds, screen_choices[screen_choice(values[1])]);
    }
    uint8_t volume;
    size = sizeof(volume);
    if (nvs_get_blob(nvs, KEY_VOLUME, &volume, &size) == ESP_OK && size == sizeof(volume) && volume <= 100)
        atomic_store(&s_key_volume, volume);
    nvs_close(nvs);
}

bool app_settings_key_sound(void) { return atomic_load(&s_key_sound); }
unsigned app_settings_key_volume(void) { return atomic_load(&s_key_volume); }
unsigned app_settings_screen_seconds(void) { return atomic_load(&s_screen_seconds); }

static void save_settings(lv_timer_t *timer)
{
    s_save_timer = NULL;
    lv_timer_delete(timer);
    const uint16_t values[] = {app_settings_key_sound(), app_settings_screen_seconds()};
    const uint8_t volume = (uint8_t)app_settings_key_volume();
    nvs_handle_t nvs;
    esp_err_t error = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
        error = nvs_set_blob(nvs, SETTINGS_KEY, values, sizeof(values));
        if (error == ESP_OK) error = nvs_set_blob(nvs, KEY_VOLUME, &volume, sizeof(volume));
        if (error == ESP_OK) error = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (error != ESP_OK) ESP_LOGW("settings", "Cannot save basic settings: %s", esp_err_to_name(error));
}

static void queue_save(void)
{
    // Keep flash writes off the button/ESP timer task and coalesce changes.
    if (s_save_timer) lv_timer_reset(s_save_timer);
    else s_save_timer = lv_timer_create(save_settings, 350, NULL);
}

static void refresh(void)
{
    lv_label_set_text(s_value[KEY_SOUND], app_settings_key_sound() ? PP_TEXT("开", "On") : PP_TEXT("关", "Off"));
    lv_label_set_text_fmt(s_value[KEY_SOUND_VOLUME], "%u%%", app_settings_key_volume());
    unsigned seconds = app_settings_screen_seconds();
    if (seconds) lv_label_set_text_fmt(s_value[SCREEN_TIME], PP_TEXT("%u 秒", "%u sec"), seconds);
    else lv_label_set_text(s_value[SCREEN_TIME], PP_TEXT("常亮", "Always on"));
    for (unsigned i = 0; i < ROWS; i++) ui_pixel_set_selected(s_row[i], s_selected == i, true);
}

void app_settings_enter(void)
{
    if (s_screen) return;
    s_selected = KEY_SOUND;
    s_screen = ui_pixel_screen_create(PP_TEXT("设置", "Settings"));
    const char *labels[] = {PP_TEXT("按键音", "Key sounds"), PP_TEXT("按键音量", "Key volume"), PP_TEXT("亮屏时间", "Screen time")};
    for (unsigned i = 0; i < ROWS; i++) {
        s_row[i] = ui_pixel_panel_create(s_screen, 17, 60 + (int)i * 50, 201, 39, UI_PAPER);
        lv_obj_align(ui_pixel_label(s_row[i], labels[i], &font_zh14, UI_INK), LV_ALIGN_LEFT_MID, 0, 0);
        s_value[i] = ui_pixel_label(s_row[i], "", &font_zh14, UI_INK);
        lv_obj_align(s_value[i], LV_ALIGN_RIGHT_MID, 0, 0);
    }
    lv_obj_align(ui_pixel_label(s_screen, PP_TEXT("上下选择 · OK 调整", "Up/Down · OK Adjust"), &font_zh14, UI_PAPER),
                 LV_ALIGN_TOP_MID, 0, 220);
    lv_obj_align(ui_pixel_label(s_screen, PP_TEXT("长按 OK 返回", "Hold OK to go back"), &font_zh14, UI_PAPER),
                 LV_ALIGN_TOP_MID, 0, 246);
    refresh();
    lv_screen_load(s_screen);
}

void app_settings_exit(void)
{
    if (!s_screen) return;
    lv_obj_delete(s_screen);
    s_screen = NULL;
}

void app_settings_key(bsp_btn_t button, bsp_btn_ev_t event)
{
    if (!s_screen || event != BSP_BTN_CLICK) return;
    if (button == BSP_BTN_UP || button == BSP_BTN_DOWN) {
        s_selected = (s_selected + 1) % ROWS;
    } else if (button == BSP_BTN_OK) {
        if (s_selected == KEY_SOUND) {
            bool enabled = !app_settings_key_sound();
            atomic_store(&s_key_sound, enabled);
            if (enabled) app_notify_init();
        } else if (s_selected == KEY_SOUND_VOLUME) {
            unsigned volume = (app_settings_key_volume() / KEY_VOLUME_STEP + 1) * KEY_VOLUME_STEP;
            atomic_store(&s_key_volume, volume > 100 ? 0 : volume);
        } else {
            unsigned index = screen_choice(app_settings_screen_seconds());
            atomic_store(&s_screen_seconds, screen_choices[(index + 1) % CHOICE_COUNT]);
        }
        queue_save();
        app_notify_key();
    }
    refresh();
}

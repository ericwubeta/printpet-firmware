// Persist the four local display and audio preferences.
#include "printpet_text.h"
#include "app_settings.h"

#include "app_notify.h"
#include "app_spirit_skins.h"
#include "bsp_audio.h"
#include "bsp_display.h"
#include "font_zh.h"
#include "lvgl.h"
#include "nvs.h"
#include "esp_log.h"
#include <stdatomic.h>
#include <stdbool.h>

#define NVS_NAMESPACE   "print_spirit"
#define KEY_VOLUME      "volume"
#define KEY_BRIGHT      "bright"
#define KEY_BASIC       "basic_v1"
#define KEY_VOLUME_TONE "key_volume"
#define KEY_VOLUME_TONE_DEFAULT 60
#define STEP            10
#define VOLUME_DEFAULT  70
#define BRIGHT_DEFAULT  100
#define BRIGHT_MIN      10      // 0% 会像熄屏，亮度最低留 10%

#define C_BG      0x0B0F16
#define C_LINE    0x1E2A38
#define C_TEXT    0xE6EDF3
#define C_DIM     0x6B7A8C
#define C_GREEN   0x00C853
#define C_ORANGE  0xFF6B35

static unsigned s_volume = VOLUME_DEFAULT;
static unsigned s_bright = BRIGHT_DEFAULT;
enum { VOLUME, BRIGHTNESS, KEY_SOUND, KEY_TONE_VOLUME, SCREEN_TIME, ROWS };
static const unsigned screen_choices[] = {15, 30, 60, 120, 300, 0};
enum { SCREEN_CHOICES = sizeof(screen_choices) / sizeof(*screen_choices) };
static atomic_bool s_key_sound, s_key_preview;
static atomic_uint s_key_volume = KEY_VOLUME_TONE_DEFAULT;
static atomic_uint s_screen_seconds = 30;
static bool s_dirty;
static lv_timer_t *s_save_timer;
static unsigned s_sel;

static lv_obj_t *s_screen;
static lv_obj_t *s_name[ROWS], *s_value[ROWS];
static lv_obj_t *s_bar[2][10];


static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color,
                       int x, int y, int w, lv_text_align_t align)
{
    lv_obj_t *o = lv_label_create(parent);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_width(o, w);
    lv_obj_set_style_text_align(o, align, 0);
    return o;
}

static void apply_volume(void) { bsp_audio_set_volume((uint8_t)s_volume); }
static void apply_bright(void) { bsp_display_backlight((uint8_t)s_bright); }

static unsigned screen_choice(unsigned seconds)
{
    for (unsigned i = 0; i < SCREEN_CHOICES; i++)
        if (screen_choices[i] == seconds) return i;
    return 1;
}

void app_settings_init(void)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return;
    uint8_t value = 0;
    if (nvs_get_u8(handle, KEY_VOLUME, &value) == ESP_OK && value <= 100) s_volume = value;
    if (nvs_get_u8(handle, KEY_BRIGHT, &value) == ESP_OK &&
        value >= BRIGHT_MIN && value <= 100) s_bright = value;
    uint16_t values[2];
    size_t size = sizeof(values);
    if (nvs_get_blob(handle, KEY_BASIC, values, &size) == ESP_OK && size == sizeof(values)) {
        atomic_store(&s_key_sound, values[0] == 1);
        atomic_store(&s_screen_seconds, screen_choices[screen_choice(values[1])]);
    }
    if (nvs_get_u8(handle, KEY_VOLUME_TONE, &value) == ESP_OK && value <= 100)
        atomic_store(&s_key_volume, value);
    nvs_close(handle);
}

unsigned app_settings_volume(void) { return s_volume; }
unsigned app_settings_brightness(void) { return s_bright; }
bool app_settings_key_sound(void) { return atomic_load(&s_key_sound); }
unsigned app_settings_key_volume(void) { return atomic_load(&s_key_volume); }
bool app_settings_handles_key_preview(void) { return atomic_load(&s_key_preview); }
unsigned app_settings_screen_seconds(void) { return atomic_load(&s_screen_seconds); }

static void save(void)
{
    if (!s_dirty) return;
    nvs_handle_t handle;
    esp_err_t error = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (error == ESP_OK) {
        uint16_t basic[] = {app_settings_key_sound(), app_settings_screen_seconds()};
        error = nvs_set_u8(handle, KEY_VOLUME, (uint8_t)s_volume);
        if (error == ESP_OK) error = nvs_set_u8(handle, KEY_BRIGHT, (uint8_t)s_bright);
        if (error == ESP_OK) error = nvs_set_blob(handle, KEY_BASIC, basic, sizeof(basic));
        if (error == ESP_OK) error = nvs_set_u8(handle, KEY_VOLUME_TONE, (uint8_t)app_settings_key_volume());
        if (error == ESP_OK) error = nvs_commit(handle);
        nvs_close(handle);
    }
    if (error == ESP_OK) s_dirty = false;
    else ESP_LOGW("settings", "Settings save failed: %s", esp_err_to_name(error));
}

static void save_tick(lv_timer_t *timer)
{
    s_save_timer = NULL;
    lv_timer_delete(timer);
    save();
}

static void refresh(void)
{
    for (unsigned row = 0; row < ROWS; row++) {
        unsigned value = row == BRIGHTNESS ? s_bright : s_volume;
        bool active = row == s_sel;
        if (row == KEY_SOUND) lv_label_set_text(s_value[row], app_settings_key_sound() ? PP_TEXT("开", "On") : PP_TEXT("关", "Off"));
        else if (row == KEY_TONE_VOLUME) lv_label_set_text_fmt(s_value[row], "%u%%", app_settings_key_volume());
        else if (row == SCREEN_TIME) {
            unsigned seconds = app_settings_screen_seconds();
            if (seconds) lv_label_set_text_fmt(s_value[row], PP_TEXT("%u 秒", "%u sec"), seconds);
            else lv_label_set_text(s_value[row], PP_TEXT("常亮", "Always on"));
        } else lv_label_set_text_fmt(s_value[row], "%u%%", value);
        lv_obj_set_style_text_color(s_name[row], lv_color_hex(active ? C_GREEN : C_DIM), 0);
        lv_obj_set_style_text_color(s_value[row], lv_color_hex(active ? C_GREEN : C_TEXT), 0);
        if (row >= KEY_SOUND) continue;
        int lit = (int)(value / STEP);
        for (int i = 0; i < 10; i++)
            lv_obj_set_style_bg_color(s_bar[row][i],
                lv_color_hex(i < lit ? (row ? C_ORANGE : C_GREEN) : C_LINE), 0);
    }
}

void app_settings_enter(void)
{
    if (s_screen) return;
    s_sel = 0;
    atomic_store(&s_key_preview, false);
    s_screen = lv_obj_create(NULL);
    lv_obj_remove_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(C_BG), 0);
    lv_obj_set_style_border_width(s_screen, 0, 0);
    lv_obj_set_style_pad_all(s_screen, 0, 0);

    lv_obj_t *title = label(s_screen, &font_zh20, C_TEXT, 20, 16, 200, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(title, PP_TEXT("设置", "Settings"));
    // 版本号放在这里，设备页标题只保留机型名（用户要求不要跟在 X2D 后面）。
    lv_obj_t *version = label(s_screen, &font_zh14, C_DIM, 120, 20, 100, LV_TEXT_ALIGN_RIGHT);
    lv_label_set_text(version, "v" FW_VERSION);

    const int positions[] = {51, 94, 139, 169, 198};
    const char *names[] = {PP_TEXT("音量", "Voice volume"), PP_TEXT("亮度", "Brightness"), PP_TEXT("按键音", "Key sounds"), PP_TEXT("按键音量", "Key volume"), PP_TEXT("亮屏时间", "Screen time")};
    for (unsigned row = 0; row < ROWS; row++) {
        int y = positions[row];
        s_name[row] = label(s_screen, &font_zh14, C_DIM, 20, y, 90, LV_TEXT_ALIGN_LEFT);
        lv_label_set_text(s_name[row], names[row]);
        s_value[row] = label(s_screen, &font_zh14, C_TEXT, 130, y, 90, LV_TEXT_ALIGN_RIGHT);
        if (row >= KEY_SOUND) continue;
        for (int i = 0; i < 10; i++) {
            lv_obj_t *block = lv_obj_create(s_screen);
            lv_obj_remove_style_all(block);
            lv_obj_set_pos(block, 20 + i * 20, y + 22);
            lv_obj_set_size(block, 16, 8);
            lv_obj_set_style_bg_opa(block, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(block, lv_color_hex(C_LINE), 0);
            s_bar[row][i] = block;
        }
    }

    lv_obj_t *credit = label(s_screen, &font_zh14, C_DIM, 10, 221, 220, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(credit, PP_TEXT("原神 / 米哈游\n芙宁娜·钱琛 / 胡桃·陶典\nAI克隆合成 · 非商用", "Genshin Impact / miHoYo\nQian Chen · Tao Dian\nAI voices · Noncommercial"));

    lv_obj_t *s_help = label(s_screen, &font_zh14, C_DIM, 20, 282, 200, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(s_help, PP_TEXT("OK 切换 · 上下调节", "OK Next · ↑↓ Adjust"));
    lv_obj_t *s_back = label(s_screen, &font_zh14, C_DIM, 20, 302, 200, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(s_back, PP_TEXT("长按 OK 返回", "Hold OK to go back"));

    refresh();
    lv_screen_load(s_screen);
}

void app_settings_exit(void)
{
    atomic_store(&s_key_preview, false);
    if (s_save_timer) { lv_timer_delete(s_save_timer); s_save_timer = NULL; }
    save();
    if (s_screen) { lv_obj_delete(s_screen); s_screen = NULL; }
}

void app_settings_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (!s_screen || ev != BSP_BTN_CLICK) return;

    if (btn == BSP_BTN_OK) {
        s_sel = (s_sel + 1) % ROWS;
        atomic_store(&s_key_preview, s_sel == KEY_SOUND || s_sel == KEY_TONE_VOLUME);
        refresh();
        return;
    }
    if (btn != BSP_BTN_UP && btn != BSP_BTN_DOWN) return;

    int delta = btn == BSP_BTN_UP ? STEP : -STEP;
    if (s_sel == VOLUME) {
        int value = (int)s_volume + delta;
        if (value < 0) value = 0;
        if (value > 100) value = 100;
        if (value != (int)s_volume) {
            s_volume = (unsigned)value;
            s_dirty = true;
            apply_volume();
            // Audible preview of the new level; skip while a clip is already
            // playing so repeated presses cannot queue a backlog.
            if (!app_notify_busy())
                app_notify_page_voice(0, (unsigned)app_spirit_skin_for_machine(0), 0, 0);
        }
    } else if (s_sel == BRIGHTNESS) {
        int value = (int)s_bright + delta;
        if (value < BRIGHT_MIN) value = BRIGHT_MIN;
        if (value > 100) value = 100;
        if (value != (int)s_bright) {
            s_bright = (unsigned)value;
            s_dirty = true;
            apply_bright();
        }
    } else if (s_sel == KEY_SOUND) {
        atomic_store(&s_key_sound, !app_settings_key_sound());
        s_dirty = true;
        app_notify_key();
    } else if (s_sel == KEY_TONE_VOLUME) {
        int volume = (int)app_settings_key_volume() + delta;
        if (volume < 0) volume = 0;
        if (volume > 100) volume = 100;
        if ((unsigned)volume != app_settings_key_volume()) {
            atomic_store(&s_key_volume, (unsigned)volume);
            s_dirty = true;
            app_notify_key();
        }
    } else if (s_sel == SCREEN_TIME) {
        unsigned choice = screen_choice(app_settings_screen_seconds());
        choice = (choice + SCREEN_CHOICES + delta / STEP) % SCREEN_CHOICES;
        atomic_store(&s_screen_seconds, screen_choices[choice]);
        s_dirty = true;
    }
    if (s_dirty) {
        if (s_save_timer) lv_timer_reset(s_save_timer);
        else s_save_timer = lv_timer_create(save_tick, 350, NULL);
    }
    refresh();
}

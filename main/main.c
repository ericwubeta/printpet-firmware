// main/main.c —— PrintPet Core 固件入口:开机动画 → 直达打印状态屏。
// 裁剪自多合一固件:仅保留打印机监控,长按确定回单页菜单。
//
// 按键语义(与主固件一致):
//   上/下 短按   打印机页=切换只读页面(进度/相机/温度/AMS/设备)
//   确定  短按   打印机页=立即刷新
//   确定  长按   返回菜单(单页,再按确定回到打印机页)
#include "printpet_text.h"
#include "bsp_i2c.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_pins.h"      // 错误日志里要打印 BSP_LCD_* 引脚号
#include "demo.h"
#include "ui_pixel.h"
#include "app_boot.h"
#include "app_identity.h"
#include "app_provision.h"
#include "app_wifi_menu.h"
#include "app_printer.h"
#include "app_wifi.h"
#include "app_mqtt.h"
#include "app_camera.h"
#include "app_screen_policy.h"
#include "app_settings.h"
#include "app_notify.h"
#include "app_update.h"
#include "app_update_menu.h"
#include "app_poweroff.h"
#include "app_reset_diag.h"
#include "app_reset_menu.h"
#include "font_zh.h"
#include "lvgl.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "driver/usb_serial_jtag.h"
#include <stdatomic.h>

static const char *TAG = "main";

// Idle timeout defaults to 30 seconds. A wake gesture only lights the screen.
// ESP_TIMER_TASK serializes the screen timer and the BSP button callbacks.
static int64_t s_last_screen_activity_us;
static bool    s_key_wake_pending;
static bool    s_screen_off;
static bool    s_swallow_key;
static bool    s_swallow_released;
static esp_timer_handle_t s_scr_timer;
static int s_active = -1; // -1 is the menu, 0 is the printer monitor.
static bool s_needs_provisioning;
static atomic_bool s_started_boot_services;

#if CONFIG_PM_ENABLE
static esp_pm_lock_handle_t s_usb_lock;
static esp_timer_handle_t   s_usb_timer;
// 亮屏期间禁止 light sleep:LVGL 每 5ms 醒一次刷 SPI,睡眠/唤醒会打断刷新时序,
// 画面上表现为明显闪烁。只有熄屏(画面已冻结)之后才放锁,让它真正睡下去。
static esp_pm_lock_handle_t s_awake_lock;

// USB 守卫:IDF 自带的 USJ 连接监控只要 3ms 收不到 SOF 就放锁,而芯片复位/重枚举
// 的窗口有几十毫秒,正好够它睡下去;C3 的 USB-Serial-JTAG 在 light sleep 中不工作,
// 睡下去主机就再也枚举不到,只能断电重来(本版就在这上面栽过一次)。所以自己持一把
// NO_LIGHT_SLEEP 锁:启动先无条件持 5s 盖住重枚举窗口,之后每 5s 用
// usb_serial_jtag_is_connected() 复查,连着就继续持,真断了(用电池)才放。
static void usb_guard_cb(void *arg)
{
    (void)arg;
    if (app_poweroff_committed()) return;
    if (usb_serial_jtag_is_connected()) return;      // 还连着 USB,继续禁止 light sleep
    if (s_usb_lock) esp_pm_lock_release(s_usb_lock); // 已断线:放锁,自动 light sleep 生效
    if (s_usb_timer) esp_timer_stop(s_usb_timer);    // 断线后没必要再复查
    ESP_LOGI(TAG, PP_TEXT("USB 已断开,允许 light sleep", "USB disconnected. Light sleep enabled."));
}

// 自动 light sleep + DFS(160↔80MHz)。
static void pm_init(void)
{
#if CONFIG_PM_ENABLE
    const esp_pm_config_t cfg = {
        .max_freq_mhz       = 160,
        .min_freq_mhz       = 80,
        .light_sleep_enable = true,
    };
    esp_err_t e = esp_pm_configure(&cfg);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, PP_TEXT("esp_pm_configure 失败: %s", "esp_pm_configure failed: %s"), esp_err_to_name(e));
        return;
    }
    ESP_LOGI(TAG, PP_TEXT("PM 就绪: DFS 80~160MHz, 自动 light sleep 开", "Power saving ready: 80-160 MHz, automatic light sleep."));

    esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "usb_guard", &s_usb_lock);
    if (s_usb_lock) esp_pm_lock_acquire(s_usb_lock);
    esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "awake", &s_awake_lock);
    if (s_awake_lock) esp_pm_lock_acquire(s_awake_lock);
    const esp_timer_create_args_t a = { .name = "usb_guard", .callback = usb_guard_cb };
    if (esp_timer_create(&a, &s_usb_timer) == ESP_OK)
        esp_timer_start_periodic(s_usb_timer, 5ULL * 1000 * 1000);
#endif
}
#endif

static void screen_wake(void)
{
    app_update_set_idle_window(false);
    if (!app_poweroff_activity() || !bsp_lvgl_lock(200)) return;
#if CONFIG_PM_ENABLE
    if (s_awake_lock) esp_pm_lock_acquire(s_awake_lock);
#endif
    app_printer_set_suspended(false);
    bsp_lvgl_set_suspended(false);
    bsp_display_backlight(100);
    s_screen_off = false;
    s_key_wake_pending = false;
    s_last_screen_activity_us = esp_timer_get_time();
    app_reset_diag_note(APP_RESET_DIAG_SCREEN_ON, bsp_battery_usb_connected(), -1, -1);
    if (s_active == 0) app_printer_show_update_notice();
    bsp_lvgl_unlock();
    ESP_LOGI(TAG, PP_TEXT("按键唤醒,亮屏", "Button pressed. Screen on."));
}

static void screen_off_tick(void *arg)
{
    (void)arg;
    if (app_poweroff_committed()) {
        app_update_set_idle_window(false);
        return;
    }
    app_poweroff_poll(s_screen_off, s_key_wake_pending);
    if (s_key_wake_pending) {
        // Retry a key wake if the display lock was busy.
        screen_wake();
        return;
    }
    app_update_poll();
    unsigned seconds = app_settings_screen_seconds();
    if (s_screen_off || !seconds ||
        esp_timer_get_time() - s_last_screen_activity_us < (int64_t)seconds * 1000000) return;
    if (!bsp_lvgl_lock(200)) return;
    app_printer_set_suspended(true);
    bsp_display_backlight(0);
    // 熄屏后停掉 LVGL 的 5ms tick 与全部 lv_timer,CPU 才有连续空闲进入 light sleep。
    bsp_lvgl_set_suspended(true);
    app_reset_diag_note(APP_RESET_DIAG_SCREEN_OFF, bsp_battery_usb_connected(), -1, -1);
#if CONFIG_PM_ENABLE
    if (s_awake_lock) esp_pm_lock_release(s_awake_lock);   // 画面已冻结,允许入睡
#endif
    // Network and event checks keep running while the display is suspended.
    s_screen_off = true;
    app_update_set_idle_window(s_active == 0);
    app_poweroff_poll(true, false);
    bsp_lvgl_unlock();
    ESP_LOGI(TAG, PP_TEXT("空闲 %us,熄屏", "Idle for %us. Screen off."), seconds);
}

static void screen_off_init(void)
{
    s_last_screen_activity_us = esp_timer_get_time();
    const esp_timer_create_args_t a = {
        .name = "scr_off", .callback = screen_off_tick, .arg = NULL,
    };
    if (esp_timer_create(&a, &s_scr_timer) == ESP_OK)
        esp_timer_start_periodic(s_scr_timer, 1000ULL * 1000);
}

// true = 这次按键只用于唤醒,不再往下处理。
static bool screen_off_on_key(bsp_btn_ev_t ev)
{
    if (!app_poweroff_activity()) return true;
    s_last_screen_activity_us = esp_timer_get_time();
    if (s_screen_off) {
        if (!s_key_wake_pending) {
            app_reset_diag_note(APP_RESET_DIAG_KEY_WAKE, bsp_battery_usb_connected(), -1, -1);
        }
        s_key_wake_pending = true;
        // Consume the entire wake gesture even if rendering resumes later
        // through the pending-request retry rather than this callback.
        if (ev == BSP_BTN_CLICK || ev == BSP_BTN_DOUBLE) {
            // The original gesture can finish before a pending wake gets
            // the display lock. Do not consume the next independent press.
            s_swallow_key = false;
            s_swallow_released = false;
        } else if (ev == BSP_BTN_RELEASE) {
            s_swallow_released = true;
        } else {
            s_swallow_key = true;
            s_swallow_released = false;
        }
        screen_wake();
        return true;
    }
    if (s_swallow_key) {
        // SINGLE_CLICK follows RELEASE after the button's click timeout.
        // Swallow that delayed action too, so waking does not change pages.
        if (ev == BSP_BTN_CLICK || ev == BSP_BTN_DOUBLE) s_swallow_key = false;
        else if (ev == BSP_BTN_RELEASE) s_swallow_released = true;
        else if (ev == BSP_BTN_PRESS && s_swallow_released) {
            s_swallow_key = false;
            s_swallow_released = false;
            return false;
        }
        return true;
    }
    return false;
}

enum { UPDATE_MENU_INDEX = 3, RESET_MENU_INDEX = 4, SETTINGS_MENU_INDEX = 5 };

static const demo_entry_t DEMOS[] = {
    { PP_TEXT("打印机", "Printer"), app_printer_enter,   app_printer_exit,   app_printer_key },
    { PP_TEXT("配网", "Setup"),   app_provision_enter, app_provision_exit, app_provision_key },
    { PP_TEXT("切网", "Wi-Fi"),   app_wifi_menu_enter, app_wifi_menu_exit, app_wifi_menu_key },
    [UPDATE_MENU_INDEX] = { PP_TEXT("检查更新", "Check updates"), app_update_menu_enter, app_update_menu_exit, app_update_menu_key },
    [RESET_MENU_INDEX] = { PP_TEXT("重启测试", "Restart"), app_reset_menu_enter, app_reset_menu_exit, NULL },
    [SETTINGS_MENU_INDEX] = { PP_TEXT("基础设置", "Settings"), app_settings_enter, app_settings_exit, app_settings_key },
};
#define DEMO_COUNT (sizeof(DEMOS) / sizeof(DEMOS[0]))

static bool s_ok[DEMO_COUNT];

static lv_obj_t *s_menu_scr;
static lv_obj_t *s_cards[DEMO_COUNT];
static lv_obj_t *s_rows[DEMO_COUNT];
static lv_obj_t *s_mascot;
static int  s_sel;                 // 当前选中项

static void menu_refresh(void) {
    for (size_t i = 0; i < DEMO_COUNT; i++) {
        const char *name = DEMOS[i].name;
        if (i == UPDATE_MENU_INDEX) {
            char version[APP_UPDATE_VERSION_LEN];
            if (app_update_available(version)) name = PP_TEXT("有新版本", "Update available");
        }
        lv_label_set_text_fmt(s_rows[i], "%s%s",
                              name,
                              s_ok[i] ? "" : "  [FAIL]");
        ui_pixel_set_selected(s_cards[i], (int)i == s_sel, s_ok[i]);
        lv_obj_set_style_text_color(s_rows[i],
            s_ok[i] ? lv_color_hex(UI_INK) : lv_color_hex(0x7A2020), 0);
    }
}

static void menu_build(void) {
    s_menu_scr = ui_pixel_screen_create(APP_PRODUCT_NAME);

    for (size_t i = 0; i < DEMO_COUNT; i++) {
        int y = 48 + (int)i * 40;
        s_cards[i] = ui_pixel_panel_create(s_menu_scr, 63, y, 114, 31, UI_PAPER);
        s_rows[i] = lv_label_create(s_cards[i]);
        lv_obj_set_style_text_font(s_rows[i], &font_zh14, 0);
        lv_obj_set_style_text_align(s_rows[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(s_rows[i]);
    }

    s_mascot = ui_pixel_mascot_create(s_menu_scr, 101, 286);

    menu_refresh();
    lv_screen_load(s_menu_scr);
}

static void enter_menu(void) {
    s_active = -1;
    menu_build();
}

// 按键回调运行在 button 组件的任务里,操作 LVGL 必须加锁。
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    bool wake_only = screen_off_on_key(ev);
    if (ev == BSP_BTN_PRESS && !app_poweroff_committed() &&
        (wake_only || s_active != SETTINGS_MENU_INDEX || btn != BSP_BTN_OK)) app_notify_key();
    if (wake_only) return;
    if (!bsp_lvgl_lock(500)) return;

    if (s_active >= 0) {
        if (btn == BSP_BTN_OK && ev == BSP_BTN_LONG) {     // 统一返回
            // 打印机页多机概览时,长按 OK 先被 app_printer 内部消化
            // (详情→概览);只有已在概览页才真正退出到菜单。
            if (s_active == 0 && app_mqtt_machine_count() >= 2 && !app_printer_in_overview()) {
                DEMOS[s_active].key(btn, ev);   // 交回打印机页:返回机器列表
                bsp_lvgl_unlock();
                return;
            }
            DEMOS[s_active].exit();
            enter_menu();
        } else if (DEMOS[s_active].key) {
            DEMOS[s_active].key(btn, ev);
        }
    } else if (s_menu_scr && ev == BSP_BTN_CLICK) {
        if (btn == BSP_BTN_UP || btn == BSP_BTN_DOWN) {     // 菜单里上下选择(修:原来只能选中第一项)
            int n = (int)DEMO_COUNT;
            s_sel = (btn == BSP_BTN_UP) ? (s_sel + n - 1) % n : (s_sel + 1) % n;
            menu_refresh();
        } else if (btn == BSP_BTN_OK && s_ok[s_sel]) {
            s_active = s_sel;
            ui_pixel_mascot_jump(s_mascot);
            lv_obj_delete(s_menu_scr);
            s_menu_scr = NULL;
            s_mascot = NULL;
            DEMOS[s_active].enter();
        }
    }
    bsp_lvgl_unlock();
}

// 开机动画结束回调(此时已持 LVGL 锁):未配网→配网模式;已配置→联网直达打印机屏
static void boot_done(void) {
    if (s_needs_provisioning) {
        ESP_LOGW(TAG, PP_TEXT("设备未配网,进入配网模式(热点 + 网页)", "Setup required. Starting hotspot."));
        app_provision_start();
        s_active = 1;
        DEMOS[1].enter();
        return;
    }
    s_active = 0;
    DEMOS[0].enter();
    app_printer_show_update_notice();
#if CONFIG_CAMERA_START_ON_SECOND_PAGE || defined(CAMERA_DIAGNOSTIC_START)
    if (app_mqtt_machine_count() == 1) app_printer_key(BSP_BTN_DOWN, BSP_BTN_CLICK);
#endif
}

static bool boot_can_enter(void)
{
    return s_needs_provisioning ||
           atomic_load_explicit(&s_started_boot_services, memory_order_acquire);
}

static void boot_key_gesture(bool deep_wake, int mv) {
    s_swallow_released = mv >= BSP_BTN_MV_RELEASED_MIN;
    s_swallow_key = deep_wake || !s_swallow_released;
}

void app_main(void) {
#ifdef NOTIFY_TRANSITION_SELFTEST
    extern void notify_transition_selftest(void);
    notify_transition_selftest();
#endif
#if CONFIG_CAMERA_GEOMETRY_SELFTEST
    extern void camera_geometry_selftest(void);
    camera_geometry_selftest();
#endif
    ESP_LOGI(TAG, APP_PRODUCT_NAME " " FW_VERSION " starting on " APP_HARDWARE_NAME);
    esp_sleep_wakeup_cause_t wake_cause = esp_sleep_get_wakeup_cause();
    ESP_LOGI(TAG, "Boot wake=%s", wake_cause == ESP_SLEEP_WAKEUP_GPIO ? "button" :
             wake_cause == ESP_SLEEP_WAKEUP_TIMER ? "timer" : "reset");

    bsp_i2c_init();
    bsp_i2c_scan();

    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, PP_TEXT("显示/LVGL 初始化失败,固件无法继续。", "Display initialization failed. Startup stopped.")
                      PP_TEXT("检查 SPI 接线(MOSI=%d SCLK=%d CS=%d DC=%d BL=%d)", "Check display wiring (MOSI=%d SCLK=%d CS=%d DC=%d BL=%d)"),
                 BSP_LCD_MOSI, BSP_LCD_SCLK, BSP_LCD_CS, BSP_LCD_DC, BSP_LCD_BL);
        return;
    }
    pm_init();
    bsp_display_backlight(100);
    s_needs_provisioning = app_provision_needed(); // Initializes NVS before loading basic settings.
    app_settings_init();
    bsp_audio_init();
    if (app_settings_key_sound()) app_notify_init();
    screen_off_init();

    s_swallow_key = true;
    s_ok[0] = (bsp_button_init(on_key, NULL) == ESP_OK);   // 页面导航依赖按键
    if (s_ok[0]) boot_key_gesture(wake_cause == ESP_SLEEP_WAKEUP_GPIO, bsp_button_read_mv());
    s_ok[1] = true;                                        // 配网页常驻可用(修:原来进不去)
    s_ok[2] = true;                                        // 切网页:依赖已保存 WiFi 列表
    s_ok[UPDATE_MENU_INDEX] = true;
    s_ok[RESET_MENU_INDEX] = true;
    s_ok[SETTINGS_MENU_INDEX] = true;
    bsp_battery_init();                                     // 状态栏电量

    app_reset_diag_init();
    // Read the gauge once at boot. Screen and key callbacks only use the cached sample.
    app_reset_diag_note(APP_RESET_DIAG_BOOT_READY, bsp_battery_usb_connected(),
                        bsp_battery_mv(), bsp_battery_soc());
    app_update_init();
    // Wi-Fi scanning can block. Keep it on the main task while LVGL plays the animation.
    if (bsp_lvgl_lock(1000)) {
        app_boot_show(boot_done, boot_can_enter);
        bsp_lvgl_unlock();
    }
    if (!s_needs_provisioning) {
        app_wifi_start();
        app_mqtt_start();
        atomic_store_explicit(&s_started_boot_services, true, memory_order_release);
    }

    ESP_LOGI(TAG, PP_TEXT("就绪:Button=%d", "Ready. Buttons: %d"), s_ok[0]);
}

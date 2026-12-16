// Exercise actual MQTT activity detection and screen sleep/wake callbacks.
#define esp_timer_get_time unused_fixed_time
#include "camera_review_common.h"
#undef esp_timer_get_time
#include "app_mqtt.h"
#include "app_notify.h"
#include "app_reset_diag.h"
#include "app_screen_policy.h"
#define CONFIG_PM_ENABLE 1
#define BSP_BTN_MV_RELEASED_MIN 1900
static int64_t now_us = 1000000;
static int64_t s_last_screen_activity_us;
static unsigned idle_timeout_seconds;
static unsigned app_settings_screen_seconds(void) { return idle_timeout_seconds; }
static int64_t esp_timer_get_time(void) { return now_us; }
static bool s_screen_off, s_key_wake_pending, s_swallow_key, s_swallow_released, usb_connected;
static bool printer_suspended, lvgl_suspended;
static screen_poweroff_state_t poweroff;
static int backlight = 100, s_awake_lock = 1, awake_balance = 1;
static int s_lock = 1, s_mcount = 1;
static bambu_state_t s_state[BAMBU_MACHINE_MAX];
static int64_t s_gcode_reported_us[BAMBU_MACHINE_MAX];
static bool s_ever_data[BAMBU_MACHINE_MAX], lvgl_available = true;
static atomic_uint s_print_transition_sequence;
static int sounds, notice_checks;
static app_reset_diag_stage_t last_diag_stage;
#define xSemaphoreTake(...) 1
#define xSemaphoreGive(...) ((void)0)
bool app_poweroff_committed(void) { return false; }
bool app_poweroff_activity(void) { return true; }
void app_poweroff_poll(bool off, bool pending) {
    screen_poweroff_poll(&poweroff, off, usb_connected, app_mqtt_has_active_job(), pending, now_us);
}
static bool bsp_lvgl_lock(int timeout) { return lvgl_available; }
static void bsp_lvgl_unlock(void) {}
static void app_printer_set_suspended(bool value) { printer_suspended = value; }
static int s_active;
static bool update_idle_window;
static void app_update_set_idle_window(bool idle_window) { update_idle_window = idle_window; }
static void app_update_poll(void) {}
static void app_printer_show_update_notice(void) { notice_checks++; }
static void bsp_lvgl_set_suspended(bool value) { lvgl_suspended = value; }
static void bsp_display_backlight(int value) { backlight = value; }
static void esp_pm_lock_acquire(int lock) { awake_balance++; }
static void esp_pm_lock_release(int lock) { awake_balance--; }
static bool bsp_battery_usb_connected(void) { return usb_connected; }
void app_reset_diag_note(app_reset_diag_stage_t stage, bool usb, int mv, int soc) {
    assert(usb == usb_connected && mv == -1 && soc == -1);
    if (stage == APP_RESET_DIAG_SCREEN_OFF) assert(backlight == 0 && lvgl_suspended && awake_balance == 1);
    if (stage == APP_RESET_DIAG_KEY_WAKE) assert(s_screen_off && !s_key_wake_pending);
    if (stage == APP_RESET_DIAG_SCREEN_ON) assert(last_diag_stage == APP_RESET_DIAG_KEY_WAKE && !s_screen_off && backlight == 100);
    last_diag_stage = stage;
}
typedef enum { BSP_BTN_PRESS, BSP_BTN_RELEASE, BSP_BTN_CLICK, BSP_BTN_DOUBLE } bsp_btn_ev_t;
void app_notify_trigger(notify_kind_t kind) { sounds++; }
/* @MQTT@ */
/* @ACTIVE_JOB@ */
/* @SEQUENCE@ */
/* @WAKE@ */
/* @TICK@ */
/* @KEY@ */
/* @BOOT_KEY@ */
static void tick(int seconds) { now_us = seconds * 1000000LL; screen_off_tick(NULL); }
static void assert_dark(void) {
    assert(s_screen_off && backlight == 0 && printer_suspended && lvgl_suspended && awake_balance == 0);
    assert(last_diag_stage == APP_RESET_DIAG_SCREEN_OFF || last_diag_stage == APP_RESET_DIAG_KEY_WAKE);
}
static void assert_lit(void) {
    assert(!s_screen_off && backlight == 100 && !printer_suspended && !lvgl_suspended && awake_balance == 1);
}
static void reset(void) {
    now_us = 1000000;
    idle_timeout_seconds = 30;
    s_last_screen_activity_us = now_us;
    screen_poweroff_reset(&poweroff);
    atomic_store(&s_print_transition_sequence, 0);
    usb_connected = lvgl_available = true;
    sounds = notice_checks = 0;
    last_diag_stage = APP_RESET_DIAG_BOOT_READY;
    update_idle_window = s_screen_off = s_key_wake_pending = s_swallow_key = s_swallow_released = false;
    printer_suspended = lvgl_suspended = false;
    backlight = 100; awake_balance = 1;
    s_lock = s_mcount = 1;
    memset(s_state, 0, sizeof(s_state));
    s_state[0].cloud = BAMBU_CLOUD_ONLINE;
}
static void report(int machine, const char *state) {
    char json[100];
    snprintf(json, sizeof(json), "{\"print\":{\"gcode_state\":\"%s\"}}", state);
    parse_report(machine, json, (int)strlen(json));
}
int main(int argc, char **argv) {
    assert(argc == 2);
    const char *scenario = argv[1];
    reset();
    if (!strcmp(scenario, "configured-timeout")) {
        idle_timeout_seconds = 60;
        tick(31); assert_lit();
        tick(60); assert_lit();
        tick(61); assert_dark();
        reset();
        idle_timeout_seconds = 0;
        tick(3600); assert_lit();
    } else if (!strcmp(scenario, "boot-key")) {
        boot_key_gesture(true,3300); assert(!screen_off_on_key(BSP_BTN_PRESS));
        boot_key_gesture(true,3300); assert(screen_off_on_key(BSP_BTN_CLICK));
        assert(!screen_off_on_key(BSP_BTN_PRESS));
        boot_key_gesture(true,300); assert(screen_off_on_key(BSP_BTN_PRESS));
        assert(screen_off_on_key(BSP_BTN_RELEASE)); assert(screen_off_on_key(BSP_BTN_CLICK));
        assert(!screen_off_on_key(BSP_BTN_PRESS));
        boot_key_gesture(false,3300); assert(!screen_off_on_key(BSP_BTN_PRESS));
        boot_key_gesture(false,0); assert(screen_off_on_key(BSP_BTN_PRESS));
    } else if (!strcmp(scenario, "inactive")) {
        const char *states[] = {"", "IDLE", "PAUSE", "FINISH", "FAILED", "PREPARE"};
        for (int power = 0; power <= 1; power++) {
            for (unsigned i = 0; i < sizeof(states)/sizeof(states[0]); i++) {
                reset(); usb_connected = power;
                strlcpy(s_state[0].gcode_state, states[i], sizeof(s_state[0].gcode_state));
                tick(30); assert_lit(); tick(31); assert_dark(); tick(90); assert_dark();
            }
        }
    } else if (!strcmp(scenario, "running")) {
        for (int power = 0; power <= 1; power++) {
            reset(); usb_connected = power;
            report(0, "RUNNING");
            tick(30); assert_lit();
            tick(31); assert_dark();
            tick(631); assert_dark();
            assert(!poweroff.counting);
        }
    } else if (!strcmp(scenario, "multi")) {
        usb_connected = false;
        s_mcount = 2; s_state[1].cloud = BAMBU_CLOUD_ONLINE;
        report(0, "IDLE"); report(1, "RUNNING");
        tick(31); assert_dark();
        assert(!poweroff.counting);
        report(1, "FINISH"); tick(32); assert_dark();
        assert(poweroff.counting);
    } else if (!strcmp(scenario, "offline")) {
        strlcpy(s_state[0].gcode_state, "RUNNING", sizeof(s_state[0].gcode_state));
        s_state[0].cloud = BAMBU_CLOUD_CONNECTING;
        tick(31); assert_dark();
        s_lock = 0; tick(32); assert_dark(); // Startup/no MQTT is not activity.
    } else if (!strcmp(scenario, "usb")) {
        tick(20); assert_lit();
        usb_connected = false; tick(21); assert_lit();
        usb_connected = true; tick(31); assert_dark();
        usb_connected = false; tick(32); assert_dark();
        usb_connected = true; tick(33); assert_dark();
        assert(notice_checks == 0);
    } else if (!strcmp(scenario, "events")) {
        for (int power=0; power<=1; power++) {
            reset(); usb_connected = power;
            report(0, "IDLE"); tick(31); assert_dark();
            report(0, "RUNNING"); tick(32); assert_dark();
            assert(app_mqtt_print_transition_sequence() == 1);
            report(0, "RUNNING"); tick(90); assert_dark();
            report(0, "FINISH"); tick(91); assert_dark();
            report(0, "FINISH"); tick(110); assert_dark();
            assert(app_mqtt_print_transition_sequence() == 2 && sounds == 1 && notice_checks == 0);
        }
    } else if (!strcmp(scenario, "initial")) {
        const char *states[] = {"RUNNING", "FINISH"};
        for (int power=0; power<=1; power++) for (int i=0; i<2; i++) {
            reset(); usb_connected = power;
            tick(31); assert_dark(); report(0, states[i]);
            tick(40); assert_dark(); report(0, states[i]); tick(41); assert_dark();
            assert(app_mqtt_print_transition_sequence() == 0 && sounds == 0);
        }
        reset(); usb_connected = false;
        report(0, "IDLE"); tick(31); assert_dark();
        report(0, "FINISH"); tick(32); assert_dark();
        report(0, "FAILED"); tick(33); assert_dark();
        assert(app_mqtt_print_transition_sequence() == 0);
    } else if (!strcmp(scenario, "multi-event")) {
        usb_connected = false; s_mcount = 2;
        report(0, "IDLE"); report(1, "PAUSE"); tick(31); assert_dark();
        report(1, "RUNNING"); tick(32); assert_dark();
        report(0, "FINISH"); tick(63); assert_dark(); // Other machine's baseline cannot complete this job.
        report(1, "PAUSE"); tick(64); assert_dark();
        report(1, "FINISH"); tick(65); assert_dark();
        assert(app_mqtt_print_transition_sequence() == 2);
    } else if (!strcmp(scenario, "sleep-retry")) {
        lvgl_available = false; tick(31); assert_lit();
        assert(!update_idle_window);
        lvgl_available = true; tick(32); assert_dark();
        assert(update_idle_window);
    } else if (!strcmp(scenario, "wrap")) {
        report(0, "IDLE"); tick(31); assert_dark();
        atomic_store(&s_print_transition_sequence, UINT32_MAX);
        report(0, "RUNNING"); tick(32); assert_dark();
        assert(app_mqtt_print_transition_sequence() == 0);
        report(0, "FINISH"); tick(33); assert_dark();
        assert(app_mqtt_print_transition_sequence() == 1);
    } else if (!strcmp(scenario, "telemetry")) {
        report(0, "IDLE"); tick(31); assert_dark();
        report(0, "RUNNING"); tick(32); assert_dark();
        const char *delta = "{\"print\":{\"mc_percent\":50,\"gcode_state\":null}}";
        parse_report(0, delta, (int)strlen(delta)); tick(63); assert_dark();
        s_state[0].cloud = BAMBU_CLOUD_CONNECTING; tick(64); assert_dark();
        s_state[0].cloud = BAMBU_CLOUD_ONLINE; report(0, "RUNNING"); tick(65); assert_dark();
        assert(app_mqtt_print_transition_sequence() == 1);
        report(0, "FINISH"); tick(66); assert_dark();
        assert(app_mqtt_print_transition_sequence() == 2);
    } else if (!strcmp(scenario, "lit-reset")) {
        report(0, "IDLE"); tick(30); assert_lit();
        now_us = 31000000;
        assert(!screen_off_on_key(BSP_BTN_PRESS));
        report(0, "RUNNING"); tick(31); assert_lit();
        report(0, "FINISH"); tick(60); assert_lit();
        report(0, "RUNNING"); tick(61); assert_dark();
        assert(notice_checks == 0);
    } else if (!strcmp(scenario, "key-retry-completed")) {
        tick(31); assert_dark(); lvgl_available = false;
        assert(screen_off_on_key(BSP_BTN_PRESS));
        assert(screen_off_on_key(BSP_BTN_RELEASE));
        assert(screen_off_on_key(BSP_BTN_CLICK)); assert_dark();
        lvgl_available = true; tick(32); assert_lit();
        assert(!screen_off_on_key(BSP_BTN_PRESS));
        assert(!screen_off_on_key(BSP_BTN_RELEASE));
        assert(!screen_off_on_key(BSP_BTN_CLICK));
    } else if (!strcmp(scenario, "key-retry")) {
        tick(31); assert_dark(); lvgl_available = false;
        assert(screen_off_on_key(BSP_BTN_PRESS)); assert_dark();
        assert(s_key_wake_pending && !update_idle_window);
        lvgl_available = true; tick(35); assert_lit();
        assert(!s_key_wake_pending && notice_checks == 1);
        assert(screen_off_on_key(BSP_BTN_RELEASE));
        assert(screen_off_on_key(BSP_BTN_CLICK));
        assert(!screen_off_on_key(BSP_BTN_PRESS));
        tick(64); assert_lit(); tick(65); assert_dark();
    } else if (!strcmp(scenario, "key")) {
        tick(31); assert_dark();
        assert(update_idle_window && notice_checks == 0);
        assert(screen_off_on_key(BSP_BTN_PRESS)); assert_lit();
        assert(!update_idle_window && notice_checks == 1);
        assert(screen_off_on_key(BSP_BTN_RELEASE));
        assert(screen_off_on_key(BSP_BTN_CLICK));
        tick(60); assert_lit(); tick(61); assert_dark();
    } else assert(false);
    return 0;
}

#include "app_reset_diag.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define DIAG_NVS_NAMESPACE "core_diag"
#define DIAG_NVS_KEY "reset_v1"
#define NO_SCREEN_OFF UINT32_MAX

typedef struct {
    uint32_t sequence;
    uint32_t stage;
    uint32_t stage_second;
    uint32_t screen_off_second;
    uint32_t usb_detected;
    int32_t battery_mv;
    int32_t battery_soc;
    uint32_t checksum;
} reset_marker_t;

typedef struct {
    uint32_t reason;
    uint32_t wake;
    reset_marker_t last;
    uint32_t checksum;
} reset_report_t;

static const char *TAG = "reset_diag";
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
// If a reset interrupts a write to one slot, the previous stage is still valid.
static RTC_NOINIT_ATTR volatile reset_marker_t s_retained[2];
static reset_marker_t s_marker;
static reset_report_t s_report;
static uint32_t s_boot_reason, s_boot_wake, s_prior_stage;
static bool s_ready, s_selected_current, s_saved;

static uint32_t checksum(const void *data, size_t size)
{
    const uint8_t *bytes = data;
    uint32_t value = UINT32_C(0x5ce77c4d);
    for (size_t i = 0; i < size; i++) {
        value = (value ^ bytes[i]) * UINT32_C(16777619);
    }
    return value;
}

static bool marker_valid(const reset_marker_t *marker)
{
    return marker->sequence && marker->stage >= APP_RESET_DIAG_BOOT_READY &&
           marker->stage <= APP_RESET_DIAG_SHUTDOWN_ERROR && marker->usb_detected <= 1 &&
           marker->checksum == checksum(marker, offsetof(reset_marker_t, checksum));
}

static reset_marker_t prior_marker(void)
{
    reset_marker_t first = s_retained[0];
    reset_marker_t second = s_retained[1];
    if (marker_valid(&second) && (!marker_valid(&first) || second.sequence > first.sequence)) return second;
    if (marker_valid(&first)) return first;
    return (reset_marker_t){0};
}

static int report_priority(const reset_report_t *report)
{
    bool fault = false;
    switch (report->reason) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH:
    case ESP_RST_CPU_LOCKUP:
        fault = true;
        break;
    case ESP_RST_SW:
    case ESP_RST_UNKNOWN:
        break;
    default:
        return 0; // Power-on, USB/JTAG resets and deep-sleep wakes are shown as the current boot only.
    }
    if (!marker_valid(&report->last)) return fault ? 1 : 0;
    if (report->reason == ESP_RST_SW && report->last.stage != APP_RESET_DIAG_SCREEN_OFF &&
        report->last.stage != APP_RESET_DIAG_KEY_WAKE && report->last.stage != APP_RESET_DIAG_SHUTDOWN_ERROR) return 0;
    return report->last.usb_detected ? 0 : 2;
}

static bool load_report(reset_report_t *report)
{
    nvs_handle_t handle;
    if (nvs_open(DIAG_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return false;
    size_t size = sizeof(*report);
    esp_err_t err = nvs_get_blob(handle, DIAG_NVS_KEY, report, &size);
    nvs_close(handle);
    return err == ESP_OK && size == sizeof(*report) &&
           report->checksum == checksum(report, offsetof(reset_report_t, checksum));
}

static bool save_report(const reset_report_t *report)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(DIAG_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, DIAG_NVS_KEY, report, sizeof(*report));
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "Reset report could not be saved (%d)", (int)err);
    return err == ESP_OK;
}

void app_reset_diag_init(void)
{
    esp_reset_reason_t reason = esp_reset_reason();
    reset_report_t current = {
        .reason = reason,
        .wake = reason == ESP_RST_DEEPSLEEP ? esp_sleep_get_wakeup_cause() : ESP_SLEEP_WAKEUP_UNDEFINED,
        .last = prior_marker(),
    };
    current.checksum = checksum(&current, offsetof(reset_report_t, checksum));

    reset_report_t stored = {0};
    bool found = load_report(&stored);
    int priority = report_priority(&current);
    bool keep_current = !found || (priority > 0 && priority >= report_priority(&stored));
    bool saved = keep_current ? (priority > 0 && save_report(&current)) : found;

    portENTER_CRITICAL(&s_lock);
    s_retained[0].checksum = 0;
    s_retained[1].checksum = 0;
    s_marker = (reset_marker_t){.screen_off_second = NO_SCREEN_OFF, .battery_mv = -1, .battery_soc = -1};
    s_report = keep_current ? current : stored;
    s_boot_reason = current.reason;
    s_boot_wake = current.wake;
    s_prior_stage = current.last.stage;
    s_selected_current = keep_current;
    s_saved = saved;
    s_ready = true;
    portEXIT_CRITICAL(&s_lock);

    char summary[384];
    app_reset_diag_format(summary, sizeof(summary));
    ESP_LOGI(TAG, "%s", summary);
}

void app_reset_diag_note(app_reset_diag_stage_t stage, bool usb_detected, int battery_mv, int battery_soc)
{
    uint32_t second = (uint32_t)(esp_timer_get_time() / INT64_C(1000000));
    portENTER_CRITICAL(&s_lock);
    if (s_ready) {
        s_marker.sequence++;
        s_marker.stage = stage;
        s_marker.stage_second = second;
        s_marker.usb_detected = usb_detected;
        if (stage == APP_RESET_DIAG_SCREEN_OFF) s_marker.screen_off_second = second;
        if (battery_mv > 0 && battery_mv < 6000) s_marker.battery_mv = battery_mv;
        if (battery_soc >= 0 && battery_soc <= 100) s_marker.battery_soc = battery_soc;
        s_marker.checksum = checksum(&s_marker, offsetof(reset_marker_t, checksum));
        s_retained[s_marker.sequence % 2] = s_marker;
    }
    portEXIT_CRITICAL(&s_lock);
}

static const char *reset_name(uint32_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON: return "Power on";
    case ESP_RST_EXT: return "External reset";
    case ESP_RST_SW: return "Software reset";
    case ESP_RST_PANIC: return "Panic";
    case ESP_RST_INT_WDT: return "Interrupt WDT";
    case ESP_RST_TASK_WDT: return "Task WDT";
    case ESP_RST_WDT: return "Watchdog";
    case ESP_RST_DEEPSLEEP: return "Deep sleep";
    case ESP_RST_BROWNOUT: return "Brownout";
    case ESP_RST_SDIO: return "SDIO reset";
    case ESP_RST_USB: return "USB reset";
    case ESP_RST_JTAG: return "JTAG reset";
    case ESP_RST_EFUSE: return "eFuse error";
    case ESP_RST_PWR_GLITCH: return "Power glitch";
    case ESP_RST_CPU_LOCKUP: return "CPU lockup";
    default: return "Unknown";
    }
}

static const char *wake_name(uint32_t wake)
{
    switch (wake) {
    case ESP_SLEEP_WAKEUP_UNDEFINED: return "None";
    case ESP_SLEEP_WAKEUP_GPIO: return "GPIO";
    case ESP_SLEEP_WAKEUP_TIMER: return "Timer";
    default: return "Other";
    }
}

static const char *stage_name(uint32_t stage)
{
    switch (stage) {
    case APP_RESET_DIAG_BOOT_READY: return "Boot ready";
    case APP_RESET_DIAG_SCREEN_OFF: return "Screen off";
    case APP_RESET_DIAG_KEY_WAKE: return "Key wake";
    case APP_RESET_DIAG_SCREEN_ON: return "Screen on";
    case APP_RESET_DIAG_DEEP_SLEEP_PREP: return "Shutdown prep";
    case APP_RESET_DIAG_DEEP_SLEEP: return "Deep sleep";
    case APP_RESET_DIAG_RESTART: return "Shutdown reset";
    case APP_RESET_DIAG_SHUTDOWN_ERROR: return "Shutdown error";
    default: return "Unavailable";
    }
}

static void format_seconds(char *out, size_t capacity, uint32_t seconds)
{
    if (seconds == NO_SCREEN_OFF) snprintf(out, capacity, "--");
    else snprintf(out, capacity, "%lus", (unsigned long)seconds);
}

void app_reset_diag_format(char *out, size_t capacity)
{
    reset_report_t report;
    uint32_t boot_reason, boot_wake, prior_stage;
    bool ready, selected_current, saved;
    portENTER_CRITICAL(&s_lock);
    report = s_report;
    boot_reason = s_boot_reason;
    boot_wake = s_boot_wake;
    prior_stage = s_prior_stage;
    ready = s_ready;
    selected_current = s_selected_current;
    saved = s_saved;
    portEXIT_CRITICAL(&s_lock);

    if (!ready) {
        snprintf(out, capacity, "Reset data unavailable");
        return;
    }
    bool known = marker_valid(&report.last);
    char uptime[14], off[14], voltage[10], charge[8];
    format_seconds(uptime, sizeof(uptime), known ? report.last.stage_second : NO_SCREEN_OFF);
    format_seconds(off, sizeof(off), known ? report.last.screen_off_second : NO_SCREEN_OFF);
    if (known && report.last.battery_mv > 0 && report.last.battery_mv < 6000) {
        snprintf(voltage, sizeof(voltage), "%ldmV", (long)report.last.battery_mv);
    }
    else snprintf(voltage, sizeof(voltage), "--mV");
    if (known && report.last.battery_soc >= 0 && report.last.battery_soc <= 100) {
        snprintf(charge, sizeof(charge), "%ld%%", (long)report.last.battery_soc);
    }
    else snprintf(charge, sizeof(charge), "--%%");

    snprintf(out, capacity,
             "Boot: %s (%lu)\nWake: %s (%lu)\nPrior: %s\n\n%s: %s\nWake: %s (%lu)\nPhase: %s\nUSB host: %s\n"
             "Boot batt: %s %s\nPhase uptime: %s\nScreen-off at: %s",
             reset_name(boot_reason), (unsigned long)boot_reason,
             wake_name(boot_wake), (unsigned long)boot_wake, stage_name(prior_stage),
             selected_current ? (saved ? "Saved" : "Last reset") : "Saved event", reset_name(report.reason),
             wake_name(report.wake), (unsigned long)report.wake,
             stage_name(report.last.stage), !known ? "--" : report.last.usb_detected ? "Yes" : "No", voltage, charge, uptime, off);
}

#include "app_reset_diag.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "Reset diagnostic check failed at %d: %s\n", __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static int64_t now_us;
static esp_reset_reason_t reason;
static esp_sleep_wakeup_cause_t wake;
static unsigned wake_calls, commits;
static bool fail_commit;
static uint8_t persisted[64], pending[64];
static size_t persisted_size, pending_size;
static char report[384];

esp_reset_reason_t esp_reset_reason(void) { return reason; }
esp_sleep_wakeup_cause_t esp_sleep_get_wakeup_cause(void) { wake_calls++; return wake; }
int64_t esp_timer_get_time(void) { return now_us; }
void host_log(const char *tag, const char *format, ...) { (void)tag; (void)format; }

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    CHECK(!strcmp(name, "core_diag"));
    if (mode == NVS_READONLY && !persisted_size) return ESP_FAIL;
    *handle = mode == NVS_READWRITE ? 2 : 1;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *size)
{
    CHECK(handle == 1 && !strcmp(key, "reset_v1"));
    if (*size < persisted_size) return ESP_FAIL;
    memcpy(out, persisted, persisted_size);
    *size = persisted_size;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t size)
{
    CHECK(handle == 2 && !strcmp(key, "reset_v1") && size <= sizeof(pending));
    memcpy(pending, value, size);
    pending_size = size;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    CHECK(handle == 2 && pending_size);
    if (fail_commit) return ESP_FAIL;
    memcpy(persisted, pending, pending_size);
    persisted_size = pending_size;
    commits++;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle)
{
    CHECK(handle == 1 || handle == 2);
    pending_size = 0;
}

static void boot(esp_reset_reason_t boot_reason, esp_sleep_wakeup_cause_t wake_cause)
{
    reason = boot_reason;
    wake = wake_cause;
    now_us = 0;
    app_reset_diag_init();
    app_reset_diag_format(report, sizeof(report));
}

static void note(app_reset_diag_stage_t stage, unsigned second, bool usb, int mv, int soc)
{
    now_us = second * INT64_C(1000000);
    app_reset_diag_note(stage, usb, mv, soc);
}

int main(void)
{
    note(APP_RESET_DIAG_SCREEN_OFF, 30, false, 3710, 74);
    app_reset_diag_format(report, sizeof(report));
    CHECK(strstr(report, "data unavailable"));
    boot(ESP_RST_POWERON, ESP_SLEEP_WAKEUP_GPIO);
    CHECK(!commits && !wake_calls && strstr(report, "Boot: Power on (1)") && strstr(report, "Prior: Unavailable"));

    note(APP_RESET_DIAG_BOOT_READY, 1, false, 3710, 74);
    note(APP_RESET_DIAG_SCREEN_OFF, 30, false, -1, -1);
    note(APP_RESET_DIAG_KEY_WAKE, 57, false, -1, -1);
    CHECK(!commits);
    boot(ESP_RST_BROWNOUT, ESP_SLEEP_WAKEUP_GPIO);
    CHECK(commits == 1 && !wake_calls && strstr(report, "Boot: Brownout (9)\nWake: None (0)"));
    CHECK(strstr(report, "Saved: Brownout") && strstr(report, "Phase: Key wake\nUSB host: No"));
    CHECK(strstr(report, "3710mV 74%") && strstr(report, "Phase uptime: 57s\nScreen-off at: 30s"));

    note(APP_RESET_DIAG_BOOT_READY, 1, true, 4000, 96);
    boot(ESP_RST_USB, ESP_SLEEP_WAKEUP_UNDEFINED);
    CHECK(commits == 1 && strstr(report, "Boot: USB reset (11)") && strstr(report, "Saved event: Brownout"));
    note(APP_RESET_DIAG_DEEP_SLEEP, 631, false, -1, -1);
    boot(ESP_RST_DEEPSLEEP, ESP_SLEEP_WAKEUP_GPIO);
    CHECK(commits == 1 && wake_calls == 1);
    CHECK(strstr(report, "Boot: Deep sleep (8)\nWake: GPIO (7)\nPrior: Deep sleep"));
    CHECK(strstr(report, "Saved event: Brownout"));
    boot(ESP_RST_TASK_WDT, ESP_SLEEP_WAKEUP_UNDEFINED);
    CHECK(commits == 1 && strstr(report, "Boot: Task WDT (6)") && strstr(report, "Saved event: Brownout"));

    note(APP_RESET_DIAG_SCREEN_ON, 53, false, -1, -1);
    boot(ESP_RST_SW, ESP_SLEEP_WAKEUP_UNDEFINED);
    CHECK(commits == 1 && strstr(report, "Prior: Screen on") && strstr(report, "Saved event: Brownout"));
    note(APP_RESET_DIAG_RESTART, 631, false, -1, -1);
    boot(ESP_RST_SW, ESP_SLEEP_WAKEUP_UNDEFINED);
    CHECK(commits == 1 && strstr(report, "Prior: Shutdown reset") && strstr(report, "Saved event: Brownout"));
    note(APP_RESET_DIAG_SHUTDOWN_ERROR, 632, false, -1, -1);
    boot(ESP_RST_SW, ESP_SLEEP_WAKEUP_UNDEFINED);
    CHECK(commits == 2 && strstr(report, "Saved: Software reset") && strstr(report, "Phase: Shutdown error"));

    fail_commit = true;
    note(APP_RESET_DIAG_SCREEN_ON, 53, false, -1, -1);
    boot(ESP_RST_PANIC, ESP_SLEEP_WAKEUP_UNDEFINED);
    CHECK(commits == 2 && strstr(report, "Last reset: Panic") && strstr(report, "Phase: Screen on"));
    fail_commit = false;
    boot(ESP_RST_POWERON, ESP_SLEEP_WAKEUP_UNDEFINED);
    CHECK(commits == 2 && strstr(report, "Saved event: Software reset"));

    persisted[0] ^= 1;
    boot(ESP_RST_POWERON, ESP_SLEEP_WAKEUP_UNDEFINED);
    CHECK(commits == 2 && strstr(report, "Last reset: Power on") && !strstr(report, "Software reset"));
    boot(ESP_RST_BROWNOUT, ESP_SLEEP_WAKEUP_UNDEFINED);
    CHECK(commits == 3 && strstr(report, "Saved: Brownout") && strstr(report, "Phase: Unavailable") && strstr(report, "USB host: --"));

    char small[8];
    app_reset_diag_format(small, sizeof(small));
    CHECK(small[sizeof(small) - 1] == '\0');
    puts("PASS: RTC markers and cached power, battery report, deep wake, write failure and invalid NVS");
    return 0;
}

#include "app_update.h"
#include "app_camera.h"
#include "app_mqtt.h"
#include "app_poweroff.h"
#include "app_wifi.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include <time.h>

typedef struct {
    int64_t last_attempt;
    uint32_t latest;
    uint32_t shown;
} update_record_t;

static const char *TAG = "core_update";
static portMUX_TYPE s_update_lock = portMUX_INITIALIZER_UNLOCKED;
static update_record_t s_record;
static uint32_t s_installed;
static app_update_manual_result_t s_manual;
static bool s_idle_window, s_running, s_dirty, s_manual_pending;

void app_update_init(void)
{
    update_record_t saved = {0};
    nvs_handle_t nvs;
    if (nvs_open("core_update", NVS_READONLY, &nvs) == ESP_OK) {
        size_t size = sizeof(saved);
        if (nvs_get_blob(nvs, "record_v1", &saved, &size) != ESP_OK || size != sizeof(saved)) {
            saved = (update_record_t){0};
        }
        nvs_close(nvs);
    }
    if (saved.latest / 1000000 != 1) saved.latest = 0;
    if (saved.shown / 1000000 != 1) saved.shown = 0;
    portENTER_CRITICAL(&s_update_lock);
    s_record = saved;
    s_installed = app_update_parse_version(FW_VERSION);
    s_manual = (app_update_manual_result_t){0};
    s_manual_pending = false;
    portEXIT_CRITICAL(&s_update_lock);
}

static app_update_manual_state_t manual_network_state(void)
{
    if (!app_wifi_connected()) return APP_UPDATE_MANUAL_OFFLINE;
    if (!app_wifi_time_ready()) return APP_UPDATE_MANUAL_CLOCK;
    return APP_UPDATE_MANUAL_CHECKING;
}

void app_update_request_manual(void)
{
    app_update_manual_state_t state = manual_network_state();
    portENTER_CRITICAL(&s_update_lock);
    if (s_manual.state != APP_UPDATE_MANUAL_CHECKING) {
        s_manual = (app_update_manual_result_t){.state = state};
        s_manual_pending = state == APP_UPDATE_MANUAL_CHECKING;
    }
    portEXIT_CRITICAL(&s_update_lock);
}

app_update_manual_result_t app_update_manual_result(void)
{
    portENTER_CRITICAL(&s_update_lock);
    app_update_manual_result_t result = s_manual;
    portEXIT_CRITICAL(&s_update_lock);
    return result;
}

static bool can_fetch(bool manual)
{
    portENTER_CRITICAL(&s_update_lock);
    bool idle = s_idle_window;
    portEXIT_CRITICAL(&s_update_lock);
    return (manual || idle) && !app_poweroff_committed() && app_wifi_connected() &&
           app_wifi_time_ready() && !app_camera_busy() &&
           (manual || app_mqtt_confirmed_idle());
}

static void save_record(void)
{
    portENTER_CRITICAL(&s_update_lock);
    bool dirty = s_dirty;
    update_record_t saved = s_record;
    s_dirty = false;
    portEXIT_CRITICAL(&s_update_lock);
    if (!dirty) return;

    nvs_handle_t nvs;
    esp_err_t err = nvs_open("core_update", NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_blob(nvs, "record_v1", &saved, sizeof(saved));
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (err != ESP_OK) ESP_LOGW(TAG, "Could not save the update check record");
}

static uint32_t fetch_version(bool manual)
{
    const esp_http_client_config_t config = {
        .url = APP_UPDATE_FEED,
        .method = HTTP_METHOD_GET,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true,
        .timeout_ms = 1800,
        .buffer_size = 512,
        .buffer_size_tx = 512,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return 0;

    uint32_t latest = 0;
    if (can_fetch(manual) && esp_http_client_open(client, 0) == ESP_OK && can_fetch(manual)) {
        int64_t length = esp_http_client_fetch_headers(client);
        if (length >= 0 && length <= APP_UPDATE_MAX_RESPONSE &&
            esp_http_client_get_status_code(client) == 200) {
            char body[APP_UPDATE_MAX_RESPONSE + 1];
            size_t used = 0;
            while (used < sizeof(body) && can_fetch(manual)) {
                int received = esp_http_client_read(client, body + used, (int)(sizeof(body) - used));
                if (received <= 0) break;
                used += (size_t)received;
                if (esp_http_client_is_complete_data_received(client)) break;
            }
            if (can_fetch(manual) && esp_http_client_is_complete_data_received(client)) {
                latest = app_update_manifest_version(body, used);
            }
        }
    }
    esp_http_client_cleanup(client);
    return latest;
}

static bool begin_automatic_check(int64_t now)
{
    if (!can_fetch(false)) return false;
    portENTER_CRITICAL(&s_update_lock);
    bool due = app_update_due(now, s_record.last_attempt);
    if (due) {
        s_record.last_attempt = now;
        s_dirty = true;
    }
    portEXIT_CRITICAL(&s_update_lock);
    if (due) save_record();
    return due;
}

static void update_task(void *arg)
{
    (void)arg;
    portENTER_CRITICAL(&s_update_lock);
    bool manual = s_manual_pending;
    s_manual_pending = false;
    portEXIT_CRITICAL(&s_update_lock);

    const int64_t now = (int64_t)time(NULL);
    uint32_t latest = (manual || begin_automatic_check(now)) ? fetch_version(manual) : 0;
    app_update_manual_state_t state = APP_UPDATE_MANUAL_READY;
    if (manual) {
        state = latest ? APP_UPDATE_MANUAL_COMPLETE : manual_network_state();
        if (state == APP_UPDATE_MANUAL_CHECKING) state = APP_UPDATE_MANUAL_FAILED;
    }

    portENTER_CRITICAL(&s_update_lock);
    if (latest) {
        if (s_record.latest != latest) {
            s_record.latest = latest;
            s_dirty = true;
        }
        // A completed manual check also keeps the cached version fresh.
        if (manual) {
            s_record.last_attempt = now;
            s_dirty = true;
        }
    }
    if (manual) s_manual = (app_update_manual_result_t){.state = state, .latest = latest};
    portEXIT_CRITICAL(&s_update_lock);

    if (manual && latest) {
        char version[APP_UPDATE_VERSION_LEN];
        app_update_format_version(latest, version);
        ESP_LOGI(TAG, "Core manual version checked v%s", version);
    } else if (latest) {
        ESP_LOGI(TAG, "Core stable version checked");
    } else if (manual) {
        ESP_LOGW(TAG, "Core manual version check did not complete (%d)", (int)state);
    }
    save_record();
    portENTER_CRITICAL(&s_update_lock);
    s_running = false;
    portEXIT_CRITICAL(&s_update_lock);
    vTaskDelete(NULL);
}

void app_update_set_idle_window(bool idle_window)
{
    portENTER_CRITICAL(&s_update_lock);
    s_idle_window = idle_window;
    portEXIT_CRITICAL(&s_update_lock);
}

void app_update_poll(void)
{
    const int64_t now = (int64_t)time(NULL);
    portENTER_CRITICAL(&s_update_lock);
    bool manual = s_manual_pending;
    bool save_pending = s_dirty;
    bool start = s_installed && !s_running &&
                 (manual || save_pending || (s_idle_window && app_update_due(now, s_record.last_attempt)));
    if (start) s_running = true;
    portEXIT_CRITICAL(&s_update_lock);
    if (!start) return;
    // Leaving the camera page can take a short time to finish freeing its TLS session.
    bool wait_for_camera = manual && manual_network_state() == APP_UPDATE_MANUAL_CHECKING &&
                           app_camera_busy();
    if (!wait_for_camera && !app_poweroff_committed() && (manual || save_pending || can_fetch(false)) &&
        xTaskCreate(update_task, "core_update", 6144, NULL, 2, NULL) == pdPASS) return;
    portENTER_CRITICAL(&s_update_lock);
    if (manual && !wait_for_camera) {
        s_manual_pending = false;
        s_manual = (app_update_manual_result_t){.state = APP_UPDATE_MANUAL_FAILED};
    }
    s_running = false;
    portEXIT_CRITICAL(&s_update_lock);
}

bool app_update_available(char version[APP_UPDATE_VERSION_LEN])
{
    portENTER_CRITICAL(&s_update_lock);
    uint32_t latest = s_installed && s_record.latest > s_installed ? s_record.latest : 0;
    portEXIT_CRITICAL(&s_update_lock);
    if (latest) app_update_format_version(latest, version);
    return latest != 0;
}

bool app_update_claim_notice(char version[APP_UPDATE_VERSION_LEN])
{
    portENTER_CRITICAL(&s_update_lock);
    uint32_t latest = s_record.latest;
    bool notify = s_installed && latest > s_installed && latest != s_record.shown;
    if (notify) {
        s_record.shown = latest;
        s_dirty = true;
    }
    portEXIT_CRITICAL(&s_update_lock);
    if (notify) app_update_format_version(latest, version);
    return notify;
}

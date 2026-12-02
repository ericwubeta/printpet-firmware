#include "app_update.h"
#include "app_camera.h"
#include "app_mqtt.h"
#include "app_poweroff.h"
#include "app_wifi.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "freertos/task.h"
#include "nvs.h"
#include <assert.h>
#include <string.h>

static bool wifi, time_ready, printer_idle, camera_busy, shutdown, wake_on_headers;
static bool disconnect_on_headers, reject_task;
static unsigned opens, reads;
static void (*pending_task)(void *);
static unsigned char persisted[32];
static size_t persisted_len, received;
static const char *manifest = "{\"schema\":1,\"product\":\"printpet-core\",\"version\":\"1.6.10\"}";
static int64_t advertised_length = -1;
static char client;

bool app_wifi_connected(void) { return wifi; }
bool app_wifi_time_ready(void) { return time_ready; }
bool app_mqtt_confirmed_idle(void) { return printer_idle; }
bool app_camera_busy(void) { return camera_busy; }
bool app_poweroff_committed(void) { return shutdown; }
void host_log(const char *tag, const char *format, ...) { (void)tag; (void)format; }
int esp_crt_bundle_attach(void *configuration) { (void)configuration; return ESP_OK; }

BaseType_t xTaskCreate(void (*task)(void *), const char *name, uint32_t stack,
                       void *arg, unsigned priority, void *handle)
{
    (void)name; (void)stack; (void)priority; (void)handle;
    assert(!pending_task && !arg);
    if (reject_task) return 0;
    pending_task = task;
    return pdPASS;
}
void vTaskDelete(void *task) { assert(!task); }
static void run_task(void)
{
    assert(pending_task);
    void (*task)(void *) = pending_task;
    pending_task = NULL;
    task(NULL);
}

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *handle)
{
    (void)mode;
    assert(!strcmp(name, "core_update"));
    *handle = 1;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *size)
{
    assert(handle == 1 && !strcmp(key, "record_v1"));
    if (!persisted_len || *size < persisted_len) return ESP_FAIL;
    memcpy(out, persisted, persisted_len);
    *size = persisted_len;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *value, size_t size)
{
    assert(handle == 1 && !strcmp(key, "record_v1") && size <= sizeof(persisted));
    memcpy(persisted, value, size);
    persisted_len = size;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) { assert(handle == 1); return ESP_OK; }
void nvs_close(nvs_handle_t handle) { assert(handle == 1); }

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *cfg)
{
    assert(!strcmp(cfg->url, "https://printpet.684159.xyz/core-update.json"));
    assert(cfg->method == HTTP_METHOD_GET && cfg->crt_bundle_attach && cfg->disable_auto_redirect);
    assert(cfg->timeout_ms > 0 && cfg->timeout_ms <= 3000);
    received = 0;
    return &client;
}
esp_err_t esp_http_client_open(esp_http_client_handle_t handle, int write_length)
{
    assert(handle == &client && write_length == 0);
    opens++;
    return ESP_OK;
}
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t handle)
{
    assert(handle == &client);
    if (wake_on_headers) app_update_set_idle_window(false);
    if (disconnect_on_headers) wifi = false;
    return advertised_length < 0 ? (int64_t)strlen(manifest) : advertised_length;
}
int esp_http_client_get_status_code(esp_http_client_handle_t handle) { assert(handle == &client); return 200; }
int esp_http_client_read(esp_http_client_handle_t handle, char *out, int size)
{
    assert(handle == &client);
    size_t take = strlen(manifest) - received;
    if (take > 11) take = 11;
    if (take > (size_t)size) take = (size_t)size;
    memcpy(out, manifest + received, take);
    received += take;
    reads++;
    return (int)take;
}
bool esp_http_client_is_complete_data_received(esp_http_client_handle_t handle)
{ assert(handle == &client); return received == strlen(manifest); }
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t handle) { assert(handle == &client); return ESP_OK; }

static void poll_window(bool idle)
{
    app_update_set_idle_window(idle);
    app_update_poll();
}

static void test_manual_check(void)
{
    char version[APP_UPDATE_VERSION_LEN];
    const unsigned before = opens;
    manifest = "{\"schema\":1,\"product\":\"printpet-core\",\"version\":\"1.6.2\"}";
    advertised_length = -1;
    persisted_len = 0;
    app_update_init();
    wifi = time_ready = printer_idle = false;

    app_update_request_manual();
    assert(app_update_manual_result().state == APP_UPDATE_MANUAL_OFFLINE);
    poll_window(false);
    assert(!pending_task && opens == before);
    wifi = true;
    app_update_request_manual();
    assert(app_update_manual_result().state == APP_UPDATE_MANUAL_CLOCK);
    poll_window(false);
    assert(!pending_task);

    time_ready = camera_busy = true;
    app_update_request_manual();
    app_update_request_manual();
    assert(app_update_manual_result().state == APP_UPDATE_MANUAL_CHECKING);
    poll_window(false);
    assert(!pending_task); // A camera worker is still releasing its TLS session.
    camera_busy = false;
    poll_window(false);
    app_update_request_manual();
    poll_window(false);
    run_task();
    app_update_manual_result_t result = app_update_manual_result();
    assert(opens == before + 1 && result.state == APP_UPDATE_MANUAL_COMPLETE);
    assert(result.latest == app_update_parse_version("1.6.2"));
    assert(!app_update_available(version) && !app_update_claim_notice(version));
    poll_window(false);
    assert(!pending_task); // Only one request was queued.

    printer_idle = true;
    poll_window(true);
    assert(!pending_task); // The just-checked result keeps the automatic interval fresh.
    manifest = "{\"schema\":1,\"product\":\"printpet-core\",\"version\":\"1.6.10\"}";
    app_update_request_manual();
    poll_window(false);
    run_task();
    result = app_update_manual_result();
    assert(opens == before + 2 && result.state == APP_UPDATE_MANUAL_COMPLETE);
    assert(result.latest == app_update_parse_version("1.6.10"));
    assert(app_update_available(version) && !strcmp(version, "1.6.10"));

    disconnect_on_headers = true;
    app_update_request_manual();
    poll_window(false);
    run_task();
    result = app_update_manual_result();
    assert(opens == before + 3 && result.state == APP_UPDATE_MANUAL_OFFLINE && !result.latest);
    assert(app_update_available(version)); // A failed request cannot replace the previous valid result.

    wifi = true;
    disconnect_on_headers = false;
    advertised_length = 700;
    app_update_request_manual();
    poll_window(false);
    run_task();
    result = app_update_manual_result();
    assert(opens == before + 4 && result.state == APP_UPDATE_MANUAL_FAILED && !result.latest);

    reject_task = true;
    app_update_request_manual();
    poll_window(false);
    assert(!pending_task && app_update_manual_result().state == APP_UPDATE_MANUAL_FAILED);
    reject_task = false;
    advertised_length = -1;
    app_update_request_manual();
    poll_window(false);
    run_task();
    assert(opens == before + 5 && app_update_manual_result().state == APP_UPDATE_MANUAL_COMPLETE);
}

int main(void)
{
    char version[APP_UPDATE_VERSION_LEN];
    app_update_init();
    poll_window(true);
    assert(!pending_task);
    wifi = time_ready = true;
    poll_window(true);
    assert(!pending_task); // No evidence that the printers are idle yet.
    printer_idle = camera_busy = true;
    poll_window(true);
    assert(!pending_task);
    camera_busy = false;
    shutdown = true;
    poll_window(true);
    assert(!pending_task);
    shutdown = false;
    poll_window(true);
    app_update_set_idle_window(false); // Woke before the worker started.
    run_task();
    assert(opens == 0);

    poll_window(true);
    run_task();
    assert(opens == 1 && reads > 1);
    assert(app_update_available(version) && !strcmp(version, "1.6.10"));
    assert(app_update_claim_notice(version) && !strcmp(version, "1.6.10"));
    assert(!app_update_claim_notice(version));
    poll_window(false);
    run_task();
    assert(opens == 1);
    app_update_init(); // Persisted cadence and acknowledged notice survive a boot.
    poll_window(true);
    assert(!pending_task && !app_update_claim_notice(version));
    assert(app_update_available(version));

    persisted_len = 0;
    app_update_init();
    wake_on_headers = true;
    poll_window(true);
    unsigned before = reads;
    run_task();
    assert(opens == 2 && reads == before && !app_update_available(version));

    persisted_len = 0;
    app_update_init();
    wake_on_headers = false;
    advertised_length = 700;
    poll_window(true);
    run_task();
    assert(opens == 3 && reads == before && !app_update_available(version));
    test_manual_check();
    return 0;
}

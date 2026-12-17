// Actual app_mqtt.c with deterministic transport/config fixtures; no network.
#include "app_mqtt.h"
#include "app_telemetry.h"
#include "app_config.h"
#include "app_wifi.h"
#include "mqtt_client.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "cJSON.h"
#include "mbedtls/ssl.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int machine_count;
static device_config_t global_account;
static unsigned sent;
static unsigned subscriptions;
static unsigned version_requests;
static unsigned sent_by_machine[BAMBU_MACHINE_MAX];
static unsigned char client_token;
static unsigned char mutex_token;
static esp_event_handler_t event_handler;
static void *event_argument;
static esp_timer_create_args_t timer_args;
static uint64_t timer_period;
static int64_t clock_us = 1000000;
static char last_client_id[32];
static bool connect_during_start;
static bool ca_bundle_attached;
static unsigned char requested_fragment;
static void *printer_states[BAMBU_MACHINE_MAX];
static unsigned live_states;
static bool mutex_active;
enum startup_failure { START_OK, STATE_ALLOC_FAILURE, CLIENT_INIT_FAILURE, CLIENT_START_FAILURE };
static enum startup_failure failure_mode;
struct mbedtls_ssl_config { unsigned char fixture; };
static mbedtls_ssl_config tls_config;

void host_log(const char *tag, const char *format, ...) { (void)tag; (void)format; }
void *host_mqtt_calloc(size_t count, size_t size)
{
    assert(count == 1 && size == sizeof(bambu_state_t) && live_states < BAMBU_MACHINE_MAX);
    if (failure_mode == STATE_ALLOC_FAILURE && live_states == 2) return NULL;
    void *state = calloc(count, size);
    assert(state);
    printer_states[live_states++] = state;
    return state;
}

void host_mqtt_free(void *pointer)
{
    for (unsigned i = 0; i < live_states; i++) {
        if (printer_states[i] == pointer) {
            printer_states[i] = printer_states[--live_states];
            break;
        }
    }
    free(pointer);
}

uint32_t esp_get_free_heap_size(void) { return 65536; }
size_t heap_caps_get_largest_free_block(uint32_t caps) { (void)caps; return 32768; }
bool app_wifi_connected(void) { return true; }
int app_wifi_rssi(void) { return -49; }
int esp_crt_bundle_attach(void *configuration)
{
    assert(configuration == &tls_config);
    ca_bundle_attached = true;
    return ESP_OK;
}
int mbedtls_ssl_conf_max_frag_len(mbedtls_ssl_config *configuration, unsigned char length)
{
    assert(configuration == &tls_config && ca_bundle_attached);
    requested_fragment = length;
    return 0;
}
int64_t esp_timer_get_time(void) { return clock_us; }
uint32_t esp_random(void)
{
    static uint32_t next = 0x819ce6dc;
    return ++next;
}
SemaphoreHandle_t xSemaphoreCreateMutex(void)
{ assert(!mutex_active); mutex_active = true; return &mutex_token; }
void vSemaphoreDelete(SemaphoreHandle_t lock)
{ assert(lock == &mutex_token && mutex_active); mutex_active = false; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t lock, uint32_t timeout)
{ assert(lock == &mutex_token); (void)timeout; return pdTRUE; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t lock)
{ assert(lock == &mutex_token); return pdTRUE; }
esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *timer)
{ timer_args = *args; *timer = &timer_args; return ESP_OK; }
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us)
{ assert(timer == &timer_args); timer_period = period_us; return ESP_OK; }
esp_err_t esp_timer_delete(esp_timer_handle_t timer)
{ assert(timer == &timer_args); timer_period = 0; return ESP_OK; }

bool config_load(device_config_t *config)
{
    if (global_account.bambu_region == BAMBU_REGION_GLOBAL) {
        *config = global_account;
        return true;
    }
    memset(config, 0, sizeof(*config));
    strcpy(config->bambu_uid, "123");
    strcpy(config->bambu_token, "host-fixture-token");
    for (int i = 0; i < machine_count; i++) {
        snprintf(config->bambu_sn[i], sizeof(config->bambu_sn[i]), "CORE-HOST-%d", i + 1);
        snprintf(config->bambu_name[i], sizeof(config->bambu_name[i]), "Fixture%d", i + 1);
    }
    return true;
}

esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t *config)
{
    if (failure_mode == CLIENT_INIT_FAILURE) return NULL;
    assert(config->broker.address.transport == MQTT_TRANSPORT_OVER_SSL);
    assert(config->broker.address.port == 8883);
    const char *expected_host = global_account.bambu_region == BAMBU_REGION_GLOBAL
                              ? "us.mqtt.bambulab.com" : "cn.mqtt.bambulab.com";
    assert(!strcmp(config->broker.address.hostname, expected_host));
    assert(config->buffer.size == 13 * 1024);
    ca_bundle_attached = false;
    requested_fragment = 0;
    assert(config->broker.verification.crt_bundle_attach(&tls_config) == ESP_OK);
    assert(ca_bundle_attached);
    if (requested_fragment != MBEDTLS_SSL_MAX_FRAG_LEN_4096) {
        fputs("Cloud TLS connects without requesting the broker-supported 4096-byte fragment limit\n", stderr);
        exit(1);
    }
    assert(!strcmp(config->credentials.username, "u_123"));
    assert(!strcmp(config->credentials.authentication.password, "host-fixture-token"));
    assert(strncmp(config->credentials.client_id, "bbl_", 4) == 0);
    assert(strcmp(last_client_id, config->credentials.client_id) != 0 &&
           "Different devices starting at the same timer value must not evict each other");
    snprintf(last_client_id, sizeof(last_client_id), "%s", config->credentials.client_id);
    return &client_token;
}
esp_err_t esp_mqtt_client_register_event(esp_mqtt_client_handle_t client, esp_mqtt_event_id_t event,
                                       esp_event_handler_t handler, void *argument)
{
    assert(client == &client_token && event == MQTT_EVENT_ANY);
    event_handler = handler;
    event_argument = argument;
    return ESP_OK;
}
esp_err_t esp_mqtt_client_start(esp_mqtt_client_handle_t client)
{
    assert(client == &client_token);
    if (failure_mode == CLIENT_START_FAILURE) return ESP_FAIL;
    if (connect_during_start) event_handler(event_argument, "host-mqtt", MQTT_EVENT_CONNECTED, NULL);
    return ESP_OK;
}

esp_err_t esp_mqtt_client_destroy(esp_mqtt_client_handle_t client)
{
    assert(client == &client_token);
    event_handler = NULL;
    return ESP_OK;
}

static int topic_machine(const char *topic, const char *suffix)
{
    for (int i = 0; i < machine_count; i++) {
        char expected[64];
        snprintf(expected, sizeof(expected), "device/CORE-HOST-%d/%s", i + 1, suffix);
        if (!strcmp(topic, expected)) return i;
    }
    assert(!"Unexpected MQTT topic");
    return -1;
}
int esp_mqtt_client_subscribe(esp_mqtt_client_handle_t client, const char *topic, int qos)
{
    assert(client == &client_token && qos == 0);
    topic_machine(topic, "report");
    return (int)++subscriptions;
}
int esp_mqtt_client_publish(esp_mqtt_client_handle_t client, const char *topic, const char *data,
                            int length, int qos, int retain)
{
    assert(client == &client_token && length == 0 && qos == 0 && retain == 0);
    int index = topic_machine(topic, "request");
    cJSON *root = cJSON_Parse(data);
    assert(root && cJSON_IsObject(root) && cJSON_GetArraySize(root) == 1);
    cJSON *info = cJSON_GetObjectItemCaseSensitive(root, "info");
    if (info) {
        assert(cJSON_IsObject(info) && cJSON_GetArraySize(info) == 2);
        cJSON *name = cJSON_GetObjectItemCaseSensitive(info, "command");
        assert(cJSON_IsString(name) && !strcmp(name->valuestring, "get_version"));
        cJSON_Delete(root);
        return (int)++version_requests;
    }
    cJSON *pushing = cJSON_GetObjectItemCaseSensitive(root, "pushing");
    assert(cJSON_IsObject(pushing) && cJSON_GetArraySize(pushing) == 1);
    cJSON *command = cJSON_GetObjectItemCaseSensitive(pushing, "command");
    assert(cJSON_IsString(command) && !strcmp(command->valuestring, "pushall"));
    assert(!cJSON_HasObjectItem(root, "print") && !cJSON_HasObjectItem(root, "system"));
    cJSON_Delete(root);
    sent_by_machine[index]++;
    return (int)++sent;
}

static void fire(esp_mqtt_event_id_t event, esp_mqtt_event_t *data)
{ assert(event_handler); event_handler(event_argument, "host-mqtt", event, data); }

static void report_slice(char *topic, char *payload, int total, int offset, int size)
{
    esp_mqtt_event_t event = {
        .topic = topic, .topic_len = topic ? (int)strlen(topic) : 0,
        .data = payload + offset, .data_len = size,
        .total_data_len = total, .current_data_offset = offset,
    };
    fire(MQTT_EVENT_DATA, &event);
}

static void exercise_fragmented_reports(void)
{
    const char padding_prefix[] = "{\"padding\":\"";
    char payload[16000];
    memcpy(payload, padding_prefix, sizeof(padding_prefix) - 1);
    memset(payload + sizeof(padding_prefix) - 1, 'a', 15000);
    size_t tail = sizeof(padding_prefix) - 1 + 15000;
    char topic[64];
    bambu_state_t state;
    for (int sample = 0; sample < 1000; sample++) {
        for (int machine = 0; machine < BAMBU_MACHINE_MAX; machine++) {
            int percent = (sample + machine) % 101;
            snprintf(topic, sizeof(topic), "device/CORE-HOST-%d/report", machine + 1);
            int size = snprintf(payload + tail, sizeof(payload) - tail,
                "\",\"print\":{\"gcode_state\":\"RUNNING\",\"mc_percent\":%d}}", percent);
            assert(size > 0 && (size_t)size < sizeof(payload) - tail);
            int total = (int)tail + size;
            report_slice(topic, payload, total, 0, 8192);
            report_slice(NULL, payload, total, 8192, 4096);
            report_slice(NULL, payload, total, 12288, total - 12288);
            app_mqtt_snapshot(machine, &state);
            assert(state.state_received && state.pct_valid && state.pct == percent);
        }
    }
    for (int machine = 0; machine < BAMBU_MACHINE_MAX; machine++) {
        app_mqtt_snapshot(machine, &state);
        assert(state.pct == (999 + machine) % 101);
    }

    // Stale continuations must not modify state after a disconnect, a gap, or
    // a fragment that belongs to a different printer.
    char first[] = "device/CORE-HOST-1/report";
    char eighth[] = "device/CORE-HOST-8/report";
    snprintf(payload + tail, sizeof(payload) - tail,
             "\",\"print\":{\"gcode_state\":\"RUNNING\",\"mc_percent\":3}}");
    int total = (int)strlen(payload);
    report_slice(eighth, payload, total, 0, 17);
    report_slice(first, payload, total, 17, total - 17);
    report_slice(NULL, payload, total, 17, total - 17);
    report_slice(eighth, payload, total, 0, 17);
    report_slice(NULL, payload, total, 18, total - 18);
    app_mqtt_snapshot(7, &state);
    assert(state.pct == (999 + 7) % 101);
    report_slice(eighth, payload, total, 0, 17);
    fire(MQTT_EVENT_DISCONNECTED, NULL);
    fire(MQTT_EVENT_CONNECTED, NULL);
    report_slice(NULL, payload, total, 17, total - 17);
    report_slice(eighth, payload, 18 * 1024 + 1, 0, 17);
    report_slice(NULL, payload, total, 17, total - 17);
    app_mqtt_snapshot(7, &state);
    assert(!state.state_received);
    report_slice(eighth, payload, total, 0, 8192);
    report_slice(NULL, payload, total, 8192, total - 8192);
    app_mqtt_snapshot(7, &state);
    assert(state.state_received && state.pct == 3);
    puts("PASS: 8000 fragmented reports across 8 printers and rejected incomplete or foreign continuations");
}

static int exercise(int count)
{
    machine_count = count;
    connect_during_start = count == BAMBU_MACHINE_MAX;
    sent = subscriptions = version_requests = 0;
    memset(sent_by_machine, 0, sizeof(sent_by_machine));
    app_mqtt_start();
    assert(app_mqtt_machine_count() == count);
    if (live_states != (unsigned)count) {
        fprintf(stderr, "Expected %d allocated printer state(s), found %u\n", count, live_states);
        return 1;
    }
    assert(timer_period == 30000000ULL);
    if (!connect_during_start) {
        assert(sent == 0);
        fire(MQTT_EVENT_CONNECTED, NULL);
    }
    assert(subscriptions == (unsigned)count && version_requests == (unsigned)count && sent == (unsigned)count);
    bambu_state_t state;
    app_mqtt_snapshot(0, &state);
    assert(state.cloud == BAMBU_CLOUD_ONLINE);
    for (int i = 0; i < count; i++) app_mqtt_request_now(i);
    assert(sent == (unsigned)(count * 2));
    app_mqtt_request_now(-1);
    app_mqtt_request_now(count);
    app_mqtt_request_now(999);
    assert(sent == (unsigned)(count * 2));
    timer_args.callback(timer_args.arg);
    assert(sent == (unsigned)(count * 3));
    for (int i = 0; i < count; i++) assert(sent_by_machine[i] == 3);

    char topic[] = "device/CORE-HOST-1/report";
    char payload[] = "{\"print\":{\"gcode_state\":\"RUNNING\",\"mc_percent\":37,\"mc_remaining_time\":21,\"nozzle_temper\":210,\"bed_temper\":60,\"vir_slot\":[{\"id\":254,\"tray_type\":\"PLA\",\"tray_sub_brands\":\"Glow\",\"tray_color\":\"CCDDEEFF\",\"remain\":45}]}}";
    esp_mqtt_event_t data = {0};
    data.topic = topic;
    data.topic_len = (int)strlen(topic);
    data.data = payload;
    data.data_len = data.total_data_len = (int)strlen(payload);
    fire(MQTT_EVENT_DATA, &data);
    app_mqtt_snapshot(0, &state);
    assert(!strcmp(state.gcode_state, "RUNNING") && state.pct == 37);
    assert(state.nozzle_t == 210 && state.bed_t == 60 && state.remain_min == 21);
    assert(state.external_trays[0].pct_valid && state.external_trays[0].tray_pct == 45);
    assert(sent == (unsigned)(count * 3));
    if (count > 1) {
        app_mqtt_snapshot(1, &state);
        assert(state.pct == 0 && !state.external_trays[0].is_used);
    }
    fire(MQTT_EVENT_DISCONNECTED, NULL);
    app_mqtt_snapshot(0, &state);
    assert(state.cloud == BAMBU_CLOUD_CONNECTING);
    assert(!strcmp(state.external_trays[0].tray_name, "Glow"));
    assert(state.external_trays[0].tray_color == 0xccddee && !state.external_trays[0].pct_valid);
    assert(state.external_pending_mask == 1);
    app_mqtt_request_now(0);
    timer_args.callback(timer_args.arg);
    assert(sent == (unsigned)(count * 3));
    fire(MQTT_EVENT_CONNECTED, NULL);
    assert(sent == (unsigned)(count * 4) && subscriptions == (unsigned)(count * 2));
    app_mqtt_snapshot(0, &state);
    assert(state.cloud == BAMBU_CLOUD_ONLINE && state.external_pending_mask == 1 && !state.state_received);
    assert(!strcmp(state.external_trays[0].tray_name, "Glow"));
    char updated[] = "{\"print\":{\"vir_slot\":[{\"id\":254,\"tray_type\":\"TPU\",\"tray_color\":\"112233FF\",\"remain\":17}]}}";
    data.data = updated;
    data.data_len = data.total_data_len = (int)strlen(updated);
    fire(MQTT_EVENT_DATA, &data);
    app_mqtt_snapshot(0, &state);
    assert(!state.external_pending_mask && !strcmp(state.external_trays[0].tray_type, "TPU"));
    assert(state.external_trays[0].tray_color == 0x112233 && state.external_trays[0].tray_pct == 17);
    assert(version_requests == (unsigned)(count * 2));
    printf("PASS: %d printers, %u allocated snapshots, read-only requests and spool identity across reconnect\n",
           count, live_states);
    return 0;
}

static int exercise_failed_start(void)
{
    machine_count = BAMBU_MACHINE_MAX;
    const enum startup_failure failures[] = { STATE_ALLOC_FAILURE, CLIENT_INIT_FAILURE, CLIENT_START_FAILURE };
    for (unsigned i = 0; i < sizeof(failures) / sizeof(failures[0]); i++) {
        failure_mode = failures[i];
        app_mqtt_start();
        bambu_state_t state;
        app_mqtt_snapshot(0, &state);
        assert(!live_states && !mutex_active && !timer_period && !sent && !subscriptions);
        assert(state.cloud == BAMBU_CLOUD_OFF && !state.state_received);
    }
    failure_mode = START_OK;
    if (exercise(BAMBU_MACHINE_MAX)) return 1;
    puts("PASS: startup failures leave no allocations or subscriptions, and a retry supports eight printers");
    return 0;
}

static int exercise_job_names(void)
{
    static const char prefix_60[] = "012345678901234567890123456789012345678901234567890123456789";
    const struct {
        const char *label;
        const char *fields;
        const char *expected;
    } cases[] = {
        {"raw Chinese", "\"subtask_name\":\"辽宁舰-舰艏船舱\"", "辽宁舰-舰艏船舱"},
        {"Unicode escapes", "\"subtask_name\":\"\\u9f8d\\u8c93\\u6a21\\u578b\"", "龍貓模型"},
        {"ASCII, raw Chinese and escapes", "\"subtask_name\":\"X2D_收纳\\u76D2_A1.3mf\"", "X2D_收纳盒_A1.3mf"},
        {"alternate field", "\"gcode_file\":\"plate_\\u6536\\u7eb3\\u76d2.gcode\"", "plate_收纳盒.gcode"},
        {"primary field wins", "\"gcode_file\":\"alternate\",\"subtask_name\":\"\\u4e3b任务\"", "主任务"},
        {"escaped punctuation", "\"subtask_name\":\"folder\\/A\\\"B\\\\备份.gcode\"", "folder/A\"B\\备份.gcode"},
        {"control characters stripped", "\"subtask_name\":\"前\\u0000\\b\\f\\n\\r\\t后\"", "前后"},
        {"empty display name", "\"subtask_name\":\"\\u0000\\n\"", "等待任务"},
        {"valid surrogate pair", "\"subtask_name\":\"A\\uD83D\\uDE00打印\"", "A😀打印"},
        {"raw supplementary character", "\"subtask_name\":\"A😀打印\"", "A😀打印"},
        {"bad hex preserves old name", "\"subtask_name\":\"损坏\\u123Z任务\"", "原任务"},
        {"short escape preserves old name", "\"subtask_name\":\"损坏\\u12\"", "原任务"},
        {"lone low surrogate preserves old name", "\"subtask_name\":\"\\uDE00\"", "原任务"},
        {"unpaired high surrogate preserves old name", "\"subtask_name\":\"\\uD83D\\u6536\"", "原任务"},
        {"invalid raw UTF-8 preserves old name", "\"subtask_name\":\"\xc0\xaf\"", "原任务"},
        {"missing field preserves old name", "\"mc_percent\":25", "原任务"}
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        bambu_state_t state = {.job = "原任务"};
        char payload[192];
        int length = snprintf(payload, sizeof(payload), "{\"print\":{%s}}", cases[i].fields);
        assert(length > 0 && length < (int)sizeof(payload));
        app_telemetry_merge(&state, payload, length, 1000);
        if (strcmp(state.job, cases[i].expected)) {
            fprintf(stderr, "%s: got [%s], expected [%s]\n", cases[i].label, state.job, cases[i].expected);
            failures++;
        }
    }

    const struct {
        const char *tail;
        const char *expected_tail;
    } boundaries[] = {
        {"盒", "盒"},
        {"\\u76d2", "盒"},
        {"A盒suffix", "A"},
        {"A\\u76d2suffix", "A"},
        {"\\uD83D\\uDE00suffix", ""},
        {"😀suffix", ""}
    };
    for (size_t i = 0; i < sizeof(boundaries) / sizeof(boundaries[0]); i++) {
        bambu_state_t state = {0};
        char payload[192];
        char expected[sizeof(state.job)];
        int length = snprintf(payload, sizeof(payload), "{\"print\":{\"subtask_name\":\"%s%s\"}}",
                              prefix_60, boundaries[i].tail);
        assert(length > 0 && length < (int)sizeof(payload));
        snprintf(expected, sizeof(expected), "%s%s", prefix_60, boundaries[i].expected_tail);
        app_telemetry_merge(&state, payload, length, 1000);
        if (strcmp(state.job, expected)) {
            fprintf(stderr, "UTF-8 boundary %zu: got [%s], expected [%s]\n", i, state.job, expected);
            failures++;
        }
    }
    if (!failures) puts("PASS: job names across UTF-8, Unicode escapes and mixed encodings");
    return failures != 0;
}

static void merge_ams_fixture(bambu_state_t *state, const char *report, uint64_t now)
{
    app_telemetry_merge(state, report, (int)strlen(report), now);
}

static int exercise_ams_ht(void)
{
    bambu_state_t state = {.cloud = BAMBU_CLOUD_ONLINE};
    merge_ams_fixture(&state,
        "{\"print\":{\"ams\":{\"ams_exist_bits\":\"31\",\"tray_exist_bits\":\"1000f\",\"tray_now\":\"129\","
        "\"ams\":[{\"id\":\"0\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\"}]},"
        "{\"id\":\"128\",\"temp\":42,\"tray\":[{\"id\":\"0\",\"tray_type\":\"PETG\"}]},"
        "{\"id\":\"129\",\"tray\":[{\"id\":\"0\"}]}]}}}", 1000);
    assert(state.ams_count == 3 && state.ams[0].present && state.ht[0].present && state.ht[1].present);
    assert(state.ht[1].tray.reported && !state.ht[1].tray.is_used && state.ht[1].tray.active);
    merge_ams_fixture(&state, "{\"print\":{\"ams\":{\"ams\":[{\"id\":129,\"temp\":50,"
                      "\"tray\":[{\"id\":0,\"tray_type\":\"ABS\",\"remain\":38}]}]}}}", 2000);
    assert(state.ht[0].temp == 42 && state.ht[0].temp_updated_ms == 1000 && state.ht[1].temp_updated_ms == 2000);
    assert(state.ht[1].tray.active && state.ht[1].tray.pct_valid && state.ht[1].tray.tray_pct == 38);
    merge_ams_fixture(&state, "{\"print\":{\"ams\":{\"tray_now\":32768}}}", 2200);
    assert(state.ht[0].tray.active && !state.ht[1].tray.active);
    app_telemetry_invalidate(&state);
    assert(!state.ht[0].tray.active && !state.ht[1].tray.pct_valid);
    assert(!app_telemetry_fresh(true, state.ht[1].temp_updated_ms, 2300));
    merge_ams_fixture(&state, "{\"print\":{\"ams\":{\"ams_exist_bits\":\"11\"}}}", 3000);
    assert(state.ams_count == 2 && state.ht[0].present && !state.ht[1].present);
    merge_ams_fixture(&state, "{\"print\":{\"ams\":{\"ams_exist_bits\":\"fff\"}}}", 4000);
    assert(state.ams_count == 12 && state.ams[3].present && state.ht[7].present);
    merge_ams_fixture(&state, "{\"print\":{\"ams\":{\"ams\":[]}}}", 5000);
    assert(state.ams_count == 0 && !state.ht[7].present);
    puts("PASS: dual HT identity, empty presence, partial updates, active tray, freshness and full 12-unit topology");
    return 0;
}

static unsigned cloud_steps;

static int mock_cloud(bambu_region_t region, const char *path, const char *body,
                      const char *token, char *reply, int capacity)
{
    assert(region == BAMBU_REGION_GLOBAL);
    const bambu_cloud_region_config_t *cloud = bambu_cloud_for_region(region);
    assert(!strcmp(cloud->api_base, "https://api.bambulab.com/v1"));
    assert(!strcmp(cloud->api_host, "api.bambulab.com"));
    const char *result;
    switch (cloud_steps++) {
    case 0:
        assert(!strcmp(path, "/user-service/user/sendemail/code") && !token);
        assert(!strcmp(body, "{\"email\":\"printer+studio@example.test\",\"type\":\"codeLogin\"}"));
        result = "{\"success\":true}";
        break;
    case 1:
        assert(!strcmp(path, "/user-service/user/login") && !token);
        assert(!strcmp(body, "{\"account\":\"printer+studio@example.test\",\"code\":\"101010\"}"));
        result = "{\"data\":{\"accessToken\":\"host-fixture-token\",\"uid\":123}}";
        break;
    case 2:
        assert(!strcmp(path, "/iot-service/api/user/bind") && !body);
        assert(!strcmp(token, "host-fixture-token"));
        result = "{\"devices\":[{\"dev_id\":\"CORE-HOST-1\",\"name\":\"Studio Printer\"}]}";
        break;
    default:
        assert(false);
        return -1;
    }
    assert((int)strlen(result) < capacity);
    strcpy(reply, result);
    return 200;
}

static void configure_global_fixture(void)
{
    char reply[160];
    const char *email = "printer+studio@example.test";
    assert(bambu_region_parse("other") == BAMBU_REGION_UNSET);
    assert(bambu_region_effective(0, true, BAMBU_REGION_GLOBAL) == BAMBU_REGION_CHINA);
    assert(bambu_region_effective(0, false, BAMBU_REGION_GLOBAL) == BAMBU_REGION_GLOBAL);
    assert(bambu_region_effective(0, false, BAMBU_REGION_CHINA) == BAMBU_REGION_CHINA);
    assert(!strcmp(bambu_cloud_for_region(BAMBU_REGION_CHINA)->code_path, "/user-service/user/sendsmscode"));
    assert(bambu_cloud_account_valid(BAMBU_REGION_CHINA, "13800000000"));
    assert(bambu_cloud_send_code(mock_cloud, BAMBU_REGION_CHINA, email, reply, sizeof(reply)) == -1);
    assert(bambu_cloud_send_code(mock_cloud, BAMBU_REGION_GLOBAL, "printer@example", reply, sizeof(reply)) == -1);
    assert(bambu_cloud_login(mock_cloud, BAMBU_REGION_GLOBAL, email, "invalid", reply, sizeof(reply)) == -1);
    assert(bambu_cloud_read_printers(mock_cloud, BAMBU_REGION_GLOBAL, "token\n", reply, sizeof(reply)) == -1);
    assert(cloud_steps == 0);
    assert(bambu_cloud_send_code(mock_cloud, BAMBU_REGION_GLOBAL, email, reply, sizeof(reply)) == 200);
    assert(bambu_cloud_login(mock_cloud, BAMBU_REGION_GLOBAL, email, "101010", reply, sizeof(reply)) == 200);
    cJSON *login = cJSON_Parse(reply);
    assert(login);
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(login, "data");
    const cJSON *uid = cJSON_GetObjectItemCaseSensitive(data, "uid");
    const cJSON *token = cJSON_GetObjectItemCaseSensitive(data, "accessToken");
    assert(cJSON_IsNumber(uid) && cJSON_IsString(token));
    memset(&global_account, 0, sizeof(global_account));
    global_account.bambu_region = BAMBU_REGION_GLOBAL;
    snprintf(global_account.bambu_uid, sizeof(global_account.bambu_uid), "%d", uid->valueint);
    strcpy(global_account.bambu_token, token->valuestring);
    cJSON_Delete(login);
    assert(bambu_cloud_read_printers(mock_cloud, BAMBU_REGION_GLOBAL, global_account.bambu_token,
                                     reply, sizeof(reply)) == 200);
    cJSON *list = cJSON_Parse(reply);
    assert(list && cloud_steps == 3);
    const cJSON *printer = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(list, "devices"), 0);
    const cJSON *serial = cJSON_GetObjectItemCaseSensitive(printer, "dev_id");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(printer, "name");
    assert(cJSON_IsString(serial) && cJSON_IsString(name));
    strcpy(global_account.bambu_sn[0], serial->valuestring);
    strcpy(global_account.bambu_name[0], name->valuestring);
    cJSON_Delete(list);
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "global")) {
        configure_global_fixture();
        assert(exercise(1) == 0);
        assert(subscriptions == 2 && !strcmp(app_mqtt_sn(0), "CORE-HOST-1"));
        puts("PASS: Global verification code, sign-in, printer list and MQTT report subscription");
        return 0;
    }
    app_mqtt_request_now(0);
    assert(sent == 0);
    if (argc != 2) return 1;
    if (!strcmp(argv[1], "ams-ht")) return exercise_ams_ht();
    if (!strcmp(argv[1], "job-names")) return exercise_job_names();
    if (!strcmp(argv[1], "start-failure")) return exercise_failed_start();
    int count = atoi(argv[1]);
    if (count < 1 || count > BAMBU_MACHINE_MAX || exercise(count)) return 1;
    if (count == BAMBU_MACHINE_MAX) exercise_fragmented_reports();
    return 0;
}

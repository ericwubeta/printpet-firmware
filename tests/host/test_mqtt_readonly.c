// Actual app_mqtt.c with deterministic transport/config fixtures; no network.
#include "app_mqtt.h"
#include "app_config.h"
#include "app_notify.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "mbedtls/ssl.h"
#include "mqtt_client.h"
#include "esp_timer.h"
#include "freertos/semphr.h"
#include "cJSON.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int machine_count;
static device_config_t global_account;
static bool sparse_roster;
static unsigned sent;
static unsigned subscriptions;
static unsigned sent_by_machine[BAMBU_MACHINE_MAX];
static unsigned subscribed_by_machine[BAMBU_MACHINE_MAX];
static unsigned client_initializations;
static unsigned char client_token;
static unsigned char mutex_token;
static esp_event_handler_t event_handler;
static void *event_argument;
static esp_timer_create_args_t timer_args;
static uint64_t timer_period;
static int64_t clock_us = 1000000;
static bool tls_fragment_configured;

void host_log(const char *tag, const char *format, ...) { (void)tag; (void)format; }
uint32_t esp_get_free_heap_size(void) { return 65536; }
int esp_crt_bundle_attach(void *configuration) { (void)configuration; return ESP_OK; }
int64_t esp_timer_get_time(void) { return clock_us; }
const char *esp_err_to_name(esp_err_t error) { (void)error; return "fixture error"; }
uint32_t esp_random(void) { return 0x123456; }
esp_err_t esp_read_mac(uint8_t *mac, esp_mac_type_t type)
{
    static const uint8_t address[] = {0x02, 0, 0, 0, 0, 1};
    assert(type == ESP_MAC_WIFI_STA);
    memcpy(mac, address, sizeof(address));
    return ESP_OK;
}
int mbedtls_ssl_conf_max_frag_len(void *configuration, unsigned char length)
{
    assert(configuration == &client_token && length == MBEDTLS_SSL_MAX_FRAG_LEN_4096);
    tls_fragment_configured = true;
    return 0;
}
void app_notify_trigger(notify_kind_t kind)
{ assert(kind >= NOTIFY_FINISH && kind <= NOTIFY_PAUSE); }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &mutex_token; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t lock, uint32_t timeout)
{ assert(lock == &mutex_token); (void)timeout; return pdTRUE; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t lock)
{ assert(lock == &mutex_token); return pdTRUE; }
esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *timer)
{ timer_args = *args; *timer = &timer_args; return ESP_OK; }
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us)
{ assert(timer == &timer_args); timer_period = period_us; return ESP_OK; }

esp_err_t esp_timer_stop(esp_timer_handle_t timer)
{ assert(timer == &timer_args); timer_period = 0; return ESP_OK; }

bool config_load_printers(device_config_t *config)
{
    if (global_account.bambu_region == BAMBU_REGION_GLOBAL) {
        *config = global_account;
        return true;
    }
    memset(config, 0, sizeof(*config));
    strcpy(config->bambu_uid, "123");
    strcpy(config->bambu_token, "host-fixture-token");
    for (int i = 0; i < machine_count; i++) {
        int slot = sparse_roster && i == 1 ? CFG_MACHINE_MAX - 1 : i;
        snprintf(config->bambu_sn[slot], sizeof(config->bambu_sn[slot]), "CORE-HOST-%d", i + 1);
        snprintf(config->bambu_name[slot], sizeof(config->bambu_name[slot]), "Fixture%d", i + 1);
    }
    return true;
}

esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t *config)
{
    client_initializations++;
    assert(config->broker.address.transport == MQTT_TRANSPORT_OVER_SSL);
    assert(config->broker.address.port == 8883);
    const char *expected_host = global_account.bambu_region == BAMBU_REGION_GLOBAL
                              ? "us.mqtt.bambulab.com" : "cn.mqtt.bambulab.com";
    assert(!strcmp(config->broker.address.hostname, expected_host));
    assert(!strcmp(config->credentials.username, "u_123"));
    assert(!strcmp(config->credentials.client_id, "bbl_020000000001123456"));
    tls_fragment_configured = false;
    assert(config->broker.verification.crt_bundle_attach(&client_token) == ESP_OK);
    assert(tls_fragment_configured);
    assert(!strcmp(config->credentials.authentication.password, "host-fixture-token"));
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
{ assert(client == &client_token); return ESP_OK; }

esp_err_t esp_mqtt_client_stop(esp_mqtt_client_handle_t client)
{ assert(client == &client_token); return ESP_OK; }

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
    subscribed_by_machine[topic_machine(topic, "report")]++;
    return (int)++subscriptions;
}
int esp_mqtt_client_publish(esp_mqtt_client_handle_t client, const char *topic, const char *data,
                            int length, int qos, int retain)
{
    assert(client == &client_token && length == 0 && qos == 0 && retain == 0);
    int index = topic_machine(topic, "request");
    cJSON *root = cJSON_Parse(data);
    assert(root && cJSON_IsObject(root) && cJSON_GetArraySize(root) == 1);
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

static bambu_state_t report(int index, const char *payload)
{
    char topic[48];
    snprintf(topic, sizeof(topic), "device/CORE-HOST-%d/report", index + 1);
    int len = (int)strlen(payload);
    esp_mqtt_event_t data = {.topic = topic, .topic_len = (int)strlen(topic),
                             .data = (char *)payload, .data_len = len, .total_data_len = len};
    fire(MQTT_EVENT_DATA, &data);
    bambu_state_t state;
    app_mqtt_snapshot(index, &state);
    return state;
}

static void exercise(int count)
{
    machine_count = count;
    sent = subscriptions = client_initializations = 0;
    memset(sent_by_machine, 0, sizeof(sent_by_machine));
    memset(subscribed_by_machine, 0, sizeof(subscribed_by_machine));
    app_mqtt_start();
    assert(app_mqtt_machine_count() == count);
    assert(timer_period == 30000000ULL);
    assert(sent == 0);
    fire(MQTT_EVENT_CONNECTED, NULL);
    assert(subscriptions == (unsigned)count && sent == (unsigned)count);
    for (int i = 0; i < count; i++) app_mqtt_request_now(i);
    assert(sent == (unsigned)(count * 2));
    app_mqtt_request_now(-1);
    app_mqtt_request_now(count);
    app_mqtt_request_now(999);
    assert(sent == (unsigned)(count * 2));
    timer_args.callback(timer_args.arg);
    assert(sent == (unsigned)(count * 3));
    for (int i = 0; i < count; i++) assert(sent_by_machine[i] == 3);

    bambu_state_t state = report(0,
        "{\"print\":{\"gcode_state\":\"RUNNING\",\"mc_percent\":37,\"mc_remaining_time\":21,"
        "\"nozzle_temper\":210,\"bed_temper\":60}}");
    assert(!strcmp(state.gcode_state, "RUNNING") && state.pct == 37);
    assert(state.nozzle_t == 210 && state.bed_t == 60 && state.remain_min == 21);
    assert(sent == (unsigned)(count * 3));
    if (count > 1) { app_mqtt_snapshot(1, &state); assert(state.pct == 0); }
    fire(MQTT_EVENT_DISCONNECTED, NULL);
    app_mqtt_snapshot(0, &state);
    assert(state.cloud == BAMBU_CLOUD_CONNECTING);
    fire(MQTT_EVENT_CONNECTED, NULL);
    assert(sent == (unsigned)(count * 4) && subscriptions == (unsigned)(count * 2));
    assert(client_initializations == 1);
    for (int i = 0; i < count; i++) {
        assert(subscribed_by_machine[i] == 2 && sent_by_machine[i] == 4);
    }
    app_mqtt_stop();
    assert(timer_period == 0);
    printf("PASS: %d printers, connect/manual/timer/reconnect emit only pushall; telemetry retained\n", count);
}

static int full_report(char *payload, int total, int progress)
{
    const char end[] = "\"}}";
    int head = snprintf(payload, (size_t)total + 1,
        "{\"print\":{\"gcode_state\":\"RUNNING\",\"mc_percent\":%d,"
        "\"mc_remaining_time\":21,\"nozzle_temper\":210,\"bed_temper\":60,"
        "\"ams\":{\"tray_now\":0,\"ams\":[{\"tray\":[{\"tray_type\":\"PLA\",\"remain\":74}]}]},"
        "\"padding\":\"", progress);
    int padding = total - head - ((int)sizeof(end) - 1);
    assert(head > 0 && padding > 0);
    memset(payload + head, 'a', (size_t)padding);
    memcpy(payload + head + padding, end, sizeof(end));
    return total;
}

static void report_fragment(int machine, char *payload, int total, int offset, int size,
                            bool with_topic)
{
    char topic[48];
    snprintf(topic, sizeof(topic), "device/CORE-HOST-%d/report", machine + 1);
    esp_mqtt_event_t event = {
        .topic = with_topic ? topic : NULL, .topic_len = with_topic ? (int)strlen(topic) : 0,
        .data = payload + offset, .data_len = size, .total_data_len = total,
        .current_data_offset = offset,
    };
    fire(MQTT_EVENT_DATA, &event);
}

static bambu_state_t snapshot(int machine)
{
    bambu_state_t state;
    app_mqtt_snapshot(machine, &state);
    return state;
}

static void exercise_fragmented_reports(void)
{
    machine_count = BAMBU_MACHINE_MAX;
    int last = machine_count - 1;
    app_mqtt_start();
    fire(MQTT_EVENT_CONNECTED, NULL);
    report(last, "{\"print\":{\"mc_percent\":29}}");
    char packet[18 * 1024 + 2];
    const int first = 12 * 1024, middle = 4096;
    int total = full_report(packet, 18 * 1024, 73);

    report_fragment(last, packet, total, 0, first, true);
    assert(snapshot(last).pct == 29);
    report_fragment(last, packet, total, first, middle, false);
    assert(snapshot(last).pct == 29);
    report_fragment(last, packet, total, first + middle, total - first - middle, false);
    bambu_state_t state = snapshot(last);
    assert(state.pct == 73 && state.ams_count == 1 && state.ams[0].tray[0].tray_pct == 74);
    assert(snapshot(0).pct == 0);

    // A fresh packet after an interrupted receive must start its own snapshot.
    total = full_report(packet, 18 * 1024, 39);
    report_fragment(last, packet, total, 0, first, true);
    fire(MQTT_EVENT_DISCONNECTED, NULL);
    fire(MQTT_EVENT_CONNECTED, NULL);
    report(0, "{\"print\":{\"mc_percent\":88}}");
    assert(snapshot(0).pct == 88 && snapshot(last).pct == 73);

    // A fragment sequence above the configured bound leaves the snapshot readable.
    total = full_report(packet, 18 * 1024 + 1, 95);
    report_fragment(last, packet, total, 0, first, true);
    report_fragment(last, packet, total, first, total - first, false);
    assert(snapshot(last).pct == 73);
    app_mqtt_stop();
    puts("PASS: fragmented full reports update once after completion; interrupted and oversized reports retain the prior snapshot");
}

static void exercise_eight_reporting(void)
{
    machine_count = BAMBU_MACHINE_MAX;
    app_mqtt_start();
    fire(MQTT_EVENT_CONNECTED, NULL);
    char packet[11401];
    for (int round = 0; round < 1000; round++) {
        for (int i = 0; i < machine_count; i++) {
            int progress = (round + 7 * i) % 101;
            full_report(packet, 11400, progress);
            bambu_state_t state = report(i, packet);
            assert(state.pct == progress && state.nozzle_t == 210 && state.bed_t == 60);
            assert(state.ams_count == 1 && state.ams[0].tray[0].tray_pct == 74);
        }
        for (int i = 0; i < machine_count; i++) {
            assert(snapshot(i).pct == (round + 7 * i) % 101);
        }
    }
    app_mqtt_stop();
    printf("PASS: %d intact 11.4 KB reports across %d printers, isolated snapshots\n",
           1000 * machine_count, machine_count);
}

static void exercise_sparse_roster(void)
{
    sparse_roster = true;
    exercise(2);
    assert(!strcmp(app_mqtt_sn(1), "CORE-HOST-2"));
    assert(!strcmp(app_mqtt_name(1), "Fixture2"));
    sparse_roster = false;
    puts("PASS: older printer rosters with empty slots preserve serial and nickname pairing");
}

static void exercise_external_spools(void)
{
    machine_count = 2;
    app_mqtt_start();
    fire(MQTT_EVENT_CONNECTED, NULL);
    unsigned before = sent;

    bambu_state_t st = report(0,
        "{\"print\":{\"vt_tray\":{\"id\":\"255\",\"tray_id_name\":\"Black PLA\",\"tray_color\":\"000000FF\",\"remain\":-1}}}");
    assert(st.ams_count == 0 && st.external_trays[0].is_used && !st.external_trays[0].active);
    assert(!strcmp(st.external_trays[0].tray_name, "Black PLA"));
    assert(st.external_trays[0].color_valid && st.external_trays[0].tray_color == 0);
    assert(st.external_trays[0].tray_pct == -1 && !st.external_trays[1].is_used);

    st = report(0, "{\"print\":{\"ams\":{\"tray_now\":0,\"ams\":[{\"tray\":[{\"tray_type\":\"PETG\"}]}]},"
                   "\"vt_tray\":{\"remain\":\"42\",\"tray_weight\":\"1000\"}}}");
    assert(st.ams_count == 1 && st.ams_active && st.ams[0].tray[0].active);
    assert(st.external_trays[0].tray_remain == 420 && !st.external_trays[0].active);

    st = report(0, "{\"print\":{\"ams\":{\"tray_now\":\"254\"}}}");
    assert(st.ams_count == 1 && !st.ams_active && !st.ams[0].tray[0].active);
    assert(st.external_trays[0].active && st.external_trays[0].tray_remain == 420);

    st = report(0, "{\"print\":{\"vir_slot\":["
                   "{\"id\":\"254\",\"tray_type\":\"PLA\",\"tray_sub_brands\":\"PLA Glow\",\"tray_color\":\"C0DDEEFF\",\"remain\":null},"
                   "{\"id\":\"255\",\"tray_type\":\"\",\"tray_color\":\"000000FF\",\"remain\":-1}],"
                   "\"vt_tray\":{\"tray_type\":\"STALE\"}}}");
    assert(st.ams_count == 1 && st.external_trays[0].active && !st.external_trays[1].is_used);
    assert(!strcmp(st.external_trays[0].tray_name, "PLA Glow") && !strcmp(st.external_trays[0].tray_type, "PLA"));
    assert(st.external_trays[0].tray_color == 0xc0ddee && st.external_trays[0].tray_pct == -1);
    assert(st.external_trays[0].tray_weight == 0);

    st = report(0, "{\"print\":{\"vir_slot\":[{\"id\":65024,\"remain\":\"0\"},{\"id\":\"65280\","
                   "\"tray_type\":\"ASA\",\"tray_color\":\"112233FF\",\"remain\":65}],\"ams\":{\"tray_now\":65280}}}");
    assert(st.external_trays[0].tray_pct == 0 && !strcmp(st.external_trays[0].tray_name, "PLA Glow"));
    assert(!st.external_trays[0].active && st.external_trays[1].active && st.external_trays[1].tray_pct == 65);
    st = report(0, "{\"print\":{\"ams\":{\"tray_now\":255},\"vt_tray\":{\"tray_type\":\"STALE\"},\"mc_percent\":56}}");
    assert(!st.external_trays[0].active && !st.external_trays[1].active);
    assert(!strcmp(st.external_trays[1].tray_type, "ASA") && st.external_trays[1].tray_pct == 65);

    st = report(1, "{\"print\":{\"vir_slot\":[{\"id\":254,\"tray_type\":\"TPU\",\"remain\":-1}]}}");
    assert(st.ams_count == 0 && !st.material_slot_known && st.external_trays[0].is_used);
    assert(!st.external_trays[0].active && !strcmp(st.external_trays[0].tray_type, "TPU"));
    st = report(0, "{\"print\":{\"vir_slot\":[]}}");
    assert(st.ams_count == 1 && !st.external_trays[0].is_used && !st.external_trays[1].is_used);
    app_mqtt_snapshot(1, &st);
    assert(st.external_trays[0].is_used && !strcmp(st.external_trays[0].tray_type, "TPU"));
    assert(sent == before);
    app_mqtt_stop();
    puts("PASS: independent external spools, partial updates, slot selection and printer isolation");
}

static void exercise_update_idle(void)
{
    machine_count = 2;
    app_mqtt_start();
    fire(MQTT_EVENT_CONNECTED, NULL);
    assert(!app_mqtt_confirmed_idle());
    report(0, "{\"print\":{\"gcode_state\":\"IDLE\"}}");
    report(1, "{\"print\":{\"gcode_state\":\"FINISH\"}}");
    assert(app_mqtt_confirmed_idle());
    report(1, "{\"print\":{\"gcode_state\":\"PAUSE\"}}");
    assert(!app_mqtt_confirmed_idle());
    report(1, "{\"print\":{\"gcode_state\":\"PREPARE\"}}");
    assert(!app_mqtt_confirmed_idle());
    report(1, "{\"print\":{\"gcode_state\":\"FAILED\"}}");
    assert(app_mqtt_confirmed_idle());
    fire(MQTT_EVENT_DISCONNECTED, NULL);
    assert(!app_mqtt_confirmed_idle());
    fire(MQTT_EVENT_CONNECTED, NULL);
    assert(!app_mqtt_confirmed_idle());
    report(0, "{\"print\":{\"gcode_state\":\"IDLE\"}}");
    report(1, "{\"print\":{\"gcode_state\":\"IDLE\"}}");
    assert(app_mqtt_confirmed_idle());
    clock_us += 121000000;
    assert(!app_mqtt_confirmed_idle());
}

static int exercise_chinese_jobs(void)
{
    const struct { const char *value, *expected; } cases[] = {
        {"\"subtask_name\":\"01花盆(10CM)绒毛V02\"", "01花盆(10CM)绒毛V02"},
        {"\"subtask_name\":\"\\u9f8d\\u8c93\\u6536\\u7d0d\\u76d2.3mf\"", "龍貓收納盒.3mf"},
        {"\"subtask_name\":\"X2D_艉部\\u8B77\\u6B04.gcode\"", "X2D_艉部護欄.gcode"},
        {"\"gcode_file\":\"\\u8230\\u824f.gcode\"", "舰艏.gcode"},
        {"\"subtask_name\":\"A\\uD83D\\uDE00打印\"", "A😀打印"},
        {"\"subtask_name\":\"012345678901234567890123456789012345678901234567890123456789A\\u76d2\"",
         "012345678901234567890123456789012345678901234567890123456789A"},
    };
    unsigned failures = 0;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        char payload[192];
        snprintf(payload, sizeof(payload), "{\"print\":{\"gcode_state\":\"RUNNING\",%s}}", cases[i].value);
        bambu_state_t state = report(0, payload);
        printf("%s -> [%s] expected [%s]\n", cases[i].value, state.job, cases[i].expected);
        failures += strcmp(state.job, cases[i].expected) != 0;
    }
    report(0, "{\"print\":{\"subtask_name\":\"原任务\"}}");
    bambu_state_t state = report(0, "{\"print\":{\"subtask_name\":\"坏\\u12XY文件\"}}");
    printf("Invalid escape -> [%s] expected [原任务]\n", state.job);
    failures += strcmp(state.job, "原任务") != 0;
    state = report(0, "{\"print\":{\"subtask_name\":\"\"}}");
    failures += strcmp(state.job, "原任务") != 0;
    return failures != 0;
}

static int exercise_x2d_dual_ht(void)
{
    exercise(2);
    bambu_state_t st = report(0, "{\"print\":{\"ams\":{\"ams_exist_bits\":\"31\",\"tray_now\":\"129\","
        "\"ams\":[{\"id\":\"0\",\"humidity\":\"3\",\"tray\":[{\"id\":\"0\",\"tray_type\":\"PLA\"}]},"
        "{\"id\":\"128\",\"temp\":40,\"tray\":[{\"id\":\"0\",\"tray_type\":\"PETG\"}]},"
        "{\"id\":\"129\",\"tray\":[{\"id\":\"0\"}]}]}}}");
    if (st.ams_count != 3 || !st.ams_active || !st.ams[0].present ||
        !st.ht[0].present || !st.ht[1].present || st.ht[1].tray.is_used ||
        st.ht[0].tray.active || !st.ht[1].tray.active) {
        fprintf(stderr, "Expected one AMS, two HTs and active HT-B, got %d units and active=%d.\n",
                st.ams_count, st.ams_active);
        return 1;
    }
    st = report(0, "{\"print\":{\"ams\":{\"ams\":[{\"id\":\"129\",\"temp\":42,"
                   "\"tray\":[{\"id\":0,\"tray_type\":\"ABS\",\"remain\":57}]}]}}}");
    assert(st.ams_count == 3 && st.ams[0].present && st.ht[0].temp == 40 && st.ht[1].temp == 42);
    assert(!strcmp(st.ht[0].tray.tray_type, "PETG") && !strcmp(st.ht[1].tray.tray_type, "ABS"));
    assert(st.ht[1].tray.tray_pct == 57 && st.ht[1].tray.active && !st.external_trays[0].active);
    st = report(0, "{\"print\":{\"ams\":{\"tray_now\":\"32768\",\"tray_exist_bits\":\"10001\"}}}");
    assert(st.ht[0].tray.active && !st.ht[1].tray.active && !st.ht[1].tray.is_used && st.ht[1].present);
    st = report(0, "{\"print\":{\"ams\":{\"ams_exist_bits\":\"11\"}}}");
    assert(st.ams_count == 2 && st.ams[0].present && st.ht[0].present && !st.ht[1].present);
    st = report(0, "{\"print\":{\"ams\":{\"ams_exist_bits\":\"xyz\"}}}");
    assert(st.ams_count == 2);
    st = report(0, "{\"print\":{\"ams\":{\"ams_exist_bits\":4095}}}");
    assert(st.ams_count == 12 && st.ht[7].present && st.ams[3].present);
    st = report(0, "{\"print\":{\"ams\":{\"ams\":[]}}}");
    assert(st.ams_count == 0 && !st.ht[0].present && !st.ht[7].present);
    puts("PASS: X2D mixed AMS, empty HT presence, incremental/reordered reports, active HT, detach and all 12 slots");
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
        exercise(1);
        assert(subscriptions == 2 && !strcmp(app_mqtt_sn(0), "CORE-HOST-1"));
        puts("PASS: Global verification code, sign-in, printer list and MQTT report subscription");
        return 0;
    }
    app_mqtt_request_now(0);
    assert(sent == 0);
    for (int count = 1; count <= BAMBU_MACHINE_MAX; count++) exercise(count);
    exercise_fragmented_reports();
    exercise_eight_reporting();
    exercise_sparse_roster();
    exercise_external_spools();
    exercise_update_idle();
    if (exercise_x2d_dual_ht()) return 1;
    return exercise_chinese_jobs();
}

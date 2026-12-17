// main/app_mqtt.c —— 拓竹云(中国区)MQTT:订阅 device/<sn>/report,
// 每 30 秒发布 pushall 拉全量状态,轻量 JSON 扫描(游标式,内存 O(1))
// 解析进受互斥锁保护的快照。全量报文可达 11KB+,cJSON 建树会超 C3 堆。
//
// 连接参数(已实测可用):cn.mqtt.bambulab.com:8883 TLS,
// username = u_<USER_ID>,password = accessToken,client_id 随机 bbl_xxx。
#include "printpet_text.h"
#include "app_mqtt.h"
#include "app_telemetry.h"

#include <stdatomic.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "app_config.h"
#include "app_wifi.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mqtt_client.h"
#include "mbedtls/ssl.h"

#include "secrets.h"

static const char *TAG = "app_mqtt";

static esp_err_t mqtt_tls_attach(void *config)
{
    esp_err_t result = esp_crt_bundle_attach(config);
    if (result != ESP_OK) return result;
    // Bound the per-record TLS allocation without reducing the complete MQTT
    // report buffer. The China-region broker negotiates this fragment length.
    return mbedtls_ssl_conf_max_frag_len(config, MBEDTLS_SSL_MAX_FRAG_LEN_4096) == 0 ? ESP_OK : ESP_FAIL;
}

#define PUSH_PERIOD_US (30ULL * 1000000ULL)
#define MQTT_REPORT_MAX_BYTES (18 * 1024)

static esp_mqtt_client_handle_t s_cli;
static atomic_bool s_connected;
static SemaphoreHandle_t s_lock;
// Reserve the large snapshots only for configured printers. Per-printer
// blocks also avoid requiring one contiguous allocation for the whole list.
static bambu_state_t *s_state[BAMBU_MACHINE_MAX];
static int64_t s_conn_since;      // 云连接建立的时间戳(us)

// 凭据:NVS(配网写入)优先,空则回落 secrets.h。app_mqtt_start 时解析一次。
static char s_uid[40];            // "u_<USER_ID>"
static char s_tok[BAMBU_TOKEN_CAP];           // accessToken
static char s_sn[BAMBU_MACHINE_MAX][34];   // 各打印机序列号
static char s_name[BAMBU_MACHINE_MAX][17]; // 自定义名称(可空)
static int  s_mcount;             // 有效机器数

// ESP-MQTT delivers fragments serially. Only a split report needs scratch space.
static struct {
    char *data;
    int machine;
    int total;
    int received;
} s_report;

static const char *sn_at(int i) { return s_sn[i]; }

// topic → 机器下标:device/<SN>/report 形态,匹配配置的 SN 列表
static int idx_from_topic(const char *topic, int tlen)
{
    if (!topic || tlen < 15 || memcmp(topic, "device/", 7)) return -1;
    const char *p = topic + 7;
    const char *slash = memchr(p, '/', (size_t)(topic + tlen - p));
    if (!slash || topic + tlen - slash != 7 || memcmp(slash, "/report", 7)) return -1;
    int snlen = slash ? (int)(slash - p) : (int)(topic + tlen - p);
    for (int i = 0; i < s_mcount; i++) {
        if ((int)strlen(s_sn[i]) == snlen && !strncmp(s_sn[i], p, (size_t)snlen))
            return i;
    }
    return -1;
}

// ---------------------------------------------------------------- 工具

static void parse_report(int idx, const char *data, int len)
{
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        app_telemetry_merge(s_state[idx], data, len, (uint64_t)(esp_timer_get_time() / 1000));
        xSemaphoreGive(s_lock);
    }
}

// ---------------------------------------------------------------- 事件

static void reset_report(void)
{
    free(s_report.data);
    memset(&s_report, 0, sizeof(s_report));
}

static void on_report(esp_mqtt_event_handle_t event)
{
    if (!event) return;
    int offset = event->current_data_offset;
    int total = event->total_data_len;
    int len = event->data_len;
    if (total <= 0 || total > MQTT_REPORT_MAX_BYTES || offset < 0 || offset > total ||
        len < 0 || len > total - offset || (len > 0 && !event->data)) {
        reset_report();
        return;
    }

    if (offset == 0 && event->topic) {
        reset_report();
        int machine = idx_from_topic(event->topic, event->topic_len);
        if (machine < 0) return;
        if (len == total) {
            parse_report(machine, event->data, len);
            return;
        }
        s_report.data = malloc((size_t)total);
        if (!s_report.data) {
            ESP_LOGW(TAG, "MQTT report assembly unavailable for %d bytes", total);
            return;
        }
        s_report.machine = machine;
        s_report.total = total;
    }

    if (!s_report.data) return;
    if (total != s_report.total || offset != s_report.received ||
        (event->topic && idx_from_topic(event->topic, event->topic_len) != s_report.machine)) {
        reset_report();
        return;
    }
    if (len > 0) memcpy(s_report.data + offset, event->data, (size_t)len);
    s_report.received += len;
    if (s_report.received == s_report.total) {
        parse_report(s_report.machine, s_report.data, s_report.total);
        reset_report();
    }
}

static void push_pushall(int idx)
{
    if (!atomic_load(&s_connected) || idx < 0 || idx >= s_mcount) return;
    char topic[48], payload[40];
    snprintf(topic, sizeof(topic), "device/%s/request", sn_at(idx));
    snprintf(payload, sizeof(payload), "{\"pushing\":{\"command\":\"pushall\"}}");
    esp_mqtt_client_publish(s_cli, topic, payload, 0, 0, 0);
}

static void on_mqtt(void *handler_arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        reset_report();
        ESP_LOGI(TAG, PP_TEXT("拓竹云已连接(机器数=%d)", "Connected to Bambu Cloud (%d printers)"), s_mcount);
        s_conn_since = esp_timer_get_time();
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            for (int i = 0; i < s_mcount; i++) {
                s_state[i]->cloud = BAMBU_CLOUD_ONLINE;
                s_state[i]->state_received = false;
                s_state[i]->print_error = 0;
                app_telemetry_invalidate(s_state[i]);
            }
            xSemaphoreGive(s_lock);
        }
        atomic_store(&s_connected, true);
        // 每台机器各订阅 report topic,否则收不到推送
        for (int i = 0; i < s_mcount; i++) {
            char rt[48];
            snprintf(rt, sizeof(rt), "device/%s/report", sn_at(i));
            esp_mqtt_client_subscribe(s_cli, rt, 0);
            ESP_LOGI(TAG, PP_TEXT("已订阅 %s", "Subscribed to %s"), rt);
            push_pushall(i);
            // Read-only metadata request, once per connection. No printer control.
            char request[64]; snprintf(request, sizeof(request), "device/%s/request", sn_at(i));
            esp_mqtt_client_publish(s_cli, request, "{\"info\":{\"sequence_id\":\"0\",\"command\":\"get_version\"}}", 0, 0, 0);
        }
        break;
    case MQTT_EVENT_DISCONNECTED: {
        reset_report();
        atomic_store(&s_connected, false);
        bool wifi_up = app_wifi_connected();
        ESP_LOGW(TAG, "Cloud disconnect wifi=%d rssi=%d uptime_s=%d",
                 wifi_up, wifi_up ? app_wifi_rssi() : 0, app_mqtt_uptime_sec());
        ESP_LOGW(TAG, PP_TEXT("拓竹云断开,自动重连", "Bambu Cloud disconnected. Reconnecting."));
        s_conn_since = 0;
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            for (int i = 0; i < s_mcount; i++) {
                s_state[i]->cloud = BAMBU_CLOUD_CONNECTING;
                s_state[i]->state_received = false;
                s_state[i]->print_error = 0;
                app_telemetry_invalidate(s_state[i]);
            }
            xSemaphoreGive(s_lock);
        }
        break;
    }
    case MQTT_EVENT_ERROR:
        if (e && e->error_handle) {
            const esp_mqtt_error_codes_t *error = e->error_handle;
            if (error->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT) {
                ESP_LOGW(TAG, "Cloud transport error type=%d esp=0x%x tls=0x%x sock=%d free=%u largest=%u",
                         error->error_type, (unsigned)error->esp_tls_last_esp_err,
                         (unsigned)error->esp_tls_stack_err, error->esp_transport_sock_errno,
                         (unsigned)esp_get_free_heap_size(),
                         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            } else {
                ESP_LOGW(TAG, "Cloud protocol error type=%d code=%d", error->error_type, error->connect_return_code);
            }
        }
        break;
    case MQTT_EVENT_DATA:
        on_report(e);
        break;
    default:
        break;
    }
}

static void push_timer_cb(void *arg)
{
    for (int i = 0; i < s_mcount; i++) push_pushall(i);
}

// ---------------------------------------------------------------- API

void app_mqtt_start(void)
{
    if (s_cli) return;
    atomic_store(&s_connected, false);

    // 凭据解析:NVS 优先,空则回落 secrets.h(老机器兼容)。
    device_config_t cfgc;
    config_load(&cfgc);
    if (cfgc.bambu_uid[0]) {
        // NVS 存 "u_<id>" 或纯 id,统一成 "u_<id>"
        if (!strncmp(cfgc.bambu_uid, "u_", 2))
            strlcpy(s_uid, cfgc.bambu_uid, sizeof(s_uid));
        else
            snprintf(s_uid, sizeof(s_uid), "u_%s", cfgc.bambu_uid);
    } else {
        snprintf(s_uid, sizeof(s_uid), "u_%s", CFG_BAMBU_USER_ID);
    }
    if (cfgc.bambu_token[0]) strlcpy(s_tok, cfgc.bambu_token, sizeof(s_tok));
    else                     strlcpy(s_tok, CFG_BAMBU_TOKEN, sizeof(s_tok));

    // 打印机列表:SN/名称按槽位拷贝;NVS 全空则回落 secrets.h 单机。
    s_mcount = 0;
    for (int i = 0; i < BAMBU_MACHINE_MAX; i++) {
        if (!cfgc.bambu_sn[i][0]) continue;
        bool duplicate = false;
        for (int j = 0; j < s_mcount; j++) if (!strcmp(s_sn[j], cfgc.bambu_sn[i])) duplicate = true;
        if (duplicate) continue;
        strlcpy(s_sn[s_mcount], cfgc.bambu_sn[i], sizeof(s_sn[0]));
        strlcpy(s_name[s_mcount], cfgc.bambu_name[i], sizeof(s_name[0]));
        s_mcount++;
    }
    if (!s_mcount) {
        strlcpy(s_sn[0], CFG_BAMBU_SERIAL, sizeof(s_sn[0]));
        s_name[0][0] = 0;
        s_mcount = 1;
    }

    // ===== 多机仿真测试开关(发版前必须置 0)=====
    // >0 时为单机环境注入假机器:真机数据仍进槽 0,假机器显示"等待数据",
    // 用于单机环境验证多机概览 UI/按键导航/名称显示。设 1/2/3 看 2/3/4 台布局。
#ifndef TEST_EXTRA_MACHINES
#define TEST_EXTRA_MACHINES 0
#endif
#if TEST_EXTRA_MACHINES > 0
    for (int i = 0; i < TEST_EXTRA_MACHINES && s_mcount < BAMBU_MACHINE_MAX; i++) {
        snprintf(s_sn[s_mcount], sizeof(s_sn[0]), "TESTFAKE%07d", i + 1);
        snprintf(s_name[s_mcount], sizeof(s_name[0]), PP_TEXT("测试%d号机", "Test printer %d"), i + 2);
        s_mcount++;
    }
    ESP_LOGW(TAG, PP_TEXT("多机仿真测试:注入 %d 台假机器,共 %d 台(发版前置 0)", "Simulation: %d test printers, %d total. Set to 0 for release."),
             TEST_EXTRA_MACHINES, s_mcount);
#endif

    bool configured = s_tok[0] && strncmp(s_tok, "paste", 5) != 0;
    if (!configured) {
        ESP_LOGW(TAG, PP_TEXT("没有拓竹 token(查 NVS/secrets.h),跳过云连接。进'配网'填写账号。", "Bambu token missing. Open Setup to sign in."));
        return;
    }

    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) {
        ESP_LOGE(TAG, "Could not create the printer state mutex");
        return;
    }
    for (int i = 0; i < s_mcount; i++) {
        s_state[i] = calloc(1, sizeof(*s_state[i]));
        if (!s_state[i]) {
            ESP_LOGE(TAG, "Could not allocate printer state %d of %d", i + 1, s_mcount);
            goto start_failed;
        }
        s_state[i]->cloud = BAMBU_CLOUD_CONNECTING;
    }
    ESP_LOGI(TAG, "Printer state cache: machines=%d bytes=%u", s_mcount,
             (unsigned)(s_mcount * sizeof(bambu_state_t)));

    // Similar boot timings on different units must not produce the same ID.
    char cid[21];
    unsigned high = (unsigned)esp_random();
    unsigned low = (unsigned)esp_random();
    snprintf(cid, sizeof(cid), "bbl_%08X%08X", high, low);

    esp_mqtt_client_config_t cfg = { 0 };
    // Credentials compiled by older builds and region-less saved accounts use China.
    const bambu_region_t region = bambu_region_effective(cfgc.bambu_region, true, BAMBU_REGION_CHINA);
    const char *broker = bambu_cloud_for_region(region)->mqtt_host;
    cfg.broker.address.hostname = broker;
    cfg.broker.address.transport = MQTT_TRANSPORT_OVER_SSL;
    cfg.broker.address.port = 8883;
    cfg.broker.verification.crt_bundle_attach = mqtt_tls_attach;
    cfg.credentials.username = s_uid;
    cfg.credentials.authentication.password = s_tok;
    cfg.credentials.client_id = cid;   // IDF 5.5: client_id 在 credentials 下
    cfg.buffer.size = 13 * 1024;       // 全量 AMS 报文约 11.4KB,留余量;越小越省堆
    cfg.buffer.out_size = 1024;
    cfg.session.keepalive = 60;

    s_cli = esp_mqtt_client_init(&cfg);
    if (!s_cli) {
        ESP_LOGE(TAG, "Could not initialize cloud client");
        goto start_failed;
    }
    esp_err_t result = esp_mqtt_client_register_event(s_cli, MQTT_EVENT_ANY, on_mqtt, NULL);
    if (result == ESP_OK) result = esp_mqtt_client_start(s_cli);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Could not start cloud client: %d", (int)result);
        goto start_failed;
    }

    const esp_timer_create_args_t t = { .name = "bambu_push", .callback = push_timer_cb };
    esp_timer_handle_t timer = NULL;
    if (esp_timer_create(&t, &timer) != ESP_OK || esp_timer_start_periodic(timer, PUSH_PERIOD_US) != ESP_OK) {
        if (timer) esp_timer_delete(timer);
        ESP_LOGW(TAG, "Could not schedule periodic printer refresh");
    }
    ESP_LOGI(TAG, PP_TEXT("MQTT 启动:%s user=%s 机器=%d 台", "MQTT start: %s user=%s printers=%d"), broker, s_uid, s_mcount);
    return;

start_failed:
    if (s_cli) {
        esp_mqtt_client_destroy(s_cli);
        s_cli = NULL;
    }
    for (int i = 0; i < s_mcount; i++) {
        free(s_state[i]);
        s_state[i] = NULL;
    }
    vSemaphoreDelete(s_lock);
    s_lock = NULL;
}

int app_mqtt_machine_count(void)
{
    return s_mcount;
}

void app_mqtt_request_now(int idx)
{
    push_pushall(idx);
}

void app_mqtt_snapshot(int idx, bambu_state_t *out)
{
    if (!out) return;
    if (!s_lock || idx < 0 || idx >= s_mcount || !s_state[idx]) {
        memset(out, 0, sizeof(*out));
        out->cloud = BAMBU_CLOUD_OFF;
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = *s_state[idx];
    xSemaphoreGive(s_lock);
}

int app_mqtt_uptime_sec(void)
{
    if (s_conn_since == 0) return 0;
    return (int)((esp_timer_get_time() - s_conn_since) / 1000000LL);
}

const char *app_mqtt_sn(int idx)
{
    return (idx >= 0 && idx < s_mcount) ? s_sn[idx] : "";
}

const char *app_mqtt_name(int idx)
{
    if (idx < 0 || idx >= s_mcount) return NULL;
    return s_name[idx][0] ? s_name[idx] : NULL;
}

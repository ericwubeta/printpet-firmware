// main/app_mqtt.c —— 拓竹云(中国区)MQTT:订阅 device/<sn>/report,
// 每 30 秒发布 pushall 拉全量状态,轻量 JSON 扫描(游标式,内存 O(1))
// 解析进受互斥锁保护的快照。全量报文可达 11KB+,cJSON 建树会超 C3 堆。
//
// 连接参数(已实测可用):cn.mqtt.bambulab.com:8883 TLS,
// username = u_<USER_ID>,password = accessToken,client_id 随机 bbl_xxx。
#include "printpet_text.h"
#include "app_mqtt.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <stdatomic.h>
#include "app_config.h"
#include "app_notify.h"
#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mqtt_client.h"
#include "mbedtls/ssl.h"

#include "app_secrets.h"

static const char *TAG = "app_mqtt";

static esp_err_t mqtt_tls_attach(void *config) {
    esp_err_t err = esp_crt_bundle_attach(config);
    if (err != ESP_OK) return err;
    // Negotiate smaller TLS records without changing MQTT's complete-message
    // buffer or parsing. This leaves contiguous RAM for camera TLS alongside it.
    return mbedtls_ssl_conf_max_frag_len(config, MBEDTLS_SSL_MAX_FRAG_LEN_4096) == 0 ? ESP_OK : ESP_FAIL;
}

#define PUSH_PERIOD_US (30ULL * 1000000ULL)
#define MQTT_REPORT_MAX_BYTES (18 * 1024)

static esp_mqtt_client_handle_t s_cli;
static esp_timer_handle_t s_push_timer;
static SemaphoreHandle_t s_lock;
static bambu_state_t s_state[BAMBU_MACHINE_MAX];   // 每台机器独立状态槽
static int64_t s_gcode_reported_us[BAMBU_MACHINE_MAX];
static int64_t s_conn_since;      // 云连接建立的时间戳(us)
static bool s_ever_data[BAMBU_MACHINE_MAX];
static atomic_uint s_print_transition_sequence;

// 凭据:NVS(配网写入)优先,空则回落 secrets.h。app_mqtt_start 时解析一次。
static char s_uid[40];            // "u_<USER_ID>"
static char s_tok[BAMBU_TOKEN_CAP];           // accessToken
static char s_sn[BAMBU_MACHINE_MAX][34];   // 各打印机序列号
static char s_name[BAMBU_MACHINE_MAX][17]; // 自定义名称(可空)
static int  s_mcount;             // 有效机器数

// ESP-MQTT delivers fragments serially on its own task. One temporary buffer
// is enough for all printers on this connection.
static struct {
    char *data;
    int machine;
    int total;
    int received;
} s_report;

static const char *sn_at(int i) { return s_sn[i]; }

static void make_client_id(char *out, size_t size)
{
    uint8_t mac[6];
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
        // Boot time is similar on different boards. A duplicate MQTT client ID
        // makes the broker evict the other connection, even with healthy TLS.
        snprintf(out, size, "bbl_%02x%02x%02x%02x%02x%02x%06x",
                 (unsigned)mac[0], (unsigned)mac[1], (unsigned)mac[2],
                 (unsigned)mac[3], (unsigned)mac[4], (unsigned)mac[5],
                 (unsigned)(esp_random() & 0xffffff));
    } else {
        snprintf(out, size, "bbl_%08x%08x", (unsigned)esp_random(), (unsigned)esp_random());
    }
}

// topic → 机器下标:device/<SN>/report 形态,匹配配置的 SN 列表
static int idx_from_topic(const char *topic, int tlen)
{
    static const char prefix[] = "device/", suffix[] = "/report";
    const int prefix_len = sizeof(prefix) - 1, suffix_len = sizeof(suffix) - 1;
    if (!topic || tlen <= prefix_len + suffix_len) return -1;
    if (memcmp(topic, prefix, (size_t)prefix_len) ||
        memcmp(topic + tlen - suffix_len, suffix, (size_t)suffix_len)) return -1;
    const char *serial = topic + prefix_len;
    int snlen = tlen - prefix_len - suffix_len;
    for (int i = 0; i < s_mcount; i++) {
        if ((int)strlen(s_sn[i]) == snlen && !memcmp(s_sn[i], serial, (size_t)snlen))
            return i;
    }
    return -1;
}

// ---------------------------------------------------------------- 工具

static void state_reset_online_part(bambu_state_t *st)
{
    st->gcode_state[0] = 0;
    st->pct = 0;
    st->remain_min = 0;
    st->layer = st->total_layer = 0;
    st->nozzle_t = st->nozzle_target = 0;
    st->bed_t = st->bed_target = 0;
    st->chamber_t = 0;
    st->fan_cooling_pct = 0;
    st->spd_lvl = 0;
    st->wifi_signal = 0;
    st->job[0] = 0;
    st->printer_ip = 0;
    st->ams_count = 0;
    st->ams_topology_known = false;
    st->ams_active = false;
    memset(st->ams, 0, sizeof(st->ams));
    memset(st->ht, 0, sizeof(st->ht));
    memset(st->external_trays, 0, sizeof(st->external_trays));
    st->external_reported = false;
    st->external_uses_virtual_slots = false;
    st->material_slot_known = false;
    st->material_slot_now = 0;
    st->hms_count = 0;
    memset(st->hms, 0, sizeof(st->hms));
}

static uint32_t parse_color(const char *hex)
{
    // 形如 "FF0000FF"(RGBA);只取前 6 位
    if (!hex || strlen(hex) < 6) return 0;
    char buf[7] = { hex[0], hex[1], hex[2], hex[3], hex[4], hex[5], 0 };
    return (uint32_t)strtoul(buf, NULL, 16);
}

// UTF-8 安全复制截断(不会从多字节汉字中间切断)
static void copy_utf8(const char *in, char *out, int n)
{
    int w = 0;
    while (*in && w < n - 1) {
        unsigned char c = (unsigned char)*in;
        int clen = (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
        if (w + clen >= n) break;                // 放不下整字则截断
        for (int i = 0; i < clen && in[i]; i++) out[w++] = in[i];
        in += clen;
    }
    out[w] = 0;
}

// ---------------------------------------------------------------- 解析
//
// 说明:全量 report 报文(含 AMS/2D 等)可达 10~15KB。cJSON 会先把整棵树建进
// 堆,ESP32-C3(无 PSRAM)连接后仅剩 ~40KB 堆,解析必然内存不足失败。因此这里
// 改用游标式轻量扫描:内存 O(1),按点分路径直接定位字段取值,不受堆限制。

// 跳过空白
static const char *jskip_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

// 跳过 "..." 字符串(处理转义),返回结束引号之后
static const char *jskip_string(const char *p, const char *end)
{
    if (p >= end || *p != '"') return p;
    p++;
    while (p < end) {
        if (*p == '\\') { p += (p + 1 < end) ? 2 : 1; continue; }
        if (*p == '"') return p + 1;
        p++;
    }
    return p;
}

// 跳过任意 JSON 值,返回值结束之后(指向 ',' / '}' / ']' / end)
static const char *jskip_value(const char *p, const char *end)
{
    if (p >= end) return p;
    switch (*p) {
    case '{': {
        p = jskip_ws(p + 1, end);
        if (p < end && *p == '}') return p + 1;
        for (;;) {
            p = jskip_ws(p, end);
            if (p >= end || *p != '"') return p;
            p = jskip_string(p, end);
            p = jskip_ws(p, end);
            if (p < end && *p == ':') p++;
            p = jskip_ws(p, end);
            p = jskip_value(p, end);
            p = jskip_ws(p, end);
            if (p >= end) return p;
            if (*p == ',') { p++; continue; }
            return (p < end && *p == '}') ? p + 1 : p;
        }
    }
    case '[': {
        p = jskip_ws(p + 1, end);
        if (p < end && *p == ']') return p + 1;
        for (;;) {
            p = jskip_value(p, end);
            p = jskip_ws(p, end);
            if (p >= end) return p;
            if (*p == ',') { p++; continue; }
            return (p < end && *p == ']') ? p + 1 : p;
        }
    }
    case '"':
        return jskip_string(p, end);
    default:
        while (p < end && *p != ',' && *p != '}' && *p != ']' &&
               *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        return p;
    }
}

// 在对象(指向 '{')中按键定位值;*out_end 输出值结束之后。找不到返回 NULL。
static const char *jfind_key(const char *obj, const char *obj_end,
                             const char *key, int klen, const char **out_end)
{
    const char *p = jskip_ws(obj, obj_end);
    if (p >= obj_end || *p != '{') return NULL;
    p++;
    for (;;) {
        p = jskip_ws(p, obj_end);
        if (p >= obj_end || *p != '"') return NULL;
        const char *ks = p + 1;
        const char *ke = jskip_string(p, obj_end) - 1;   // 键结束引号
        size_t l = (size_t)(ke - ks);
        if (l == (size_t)klen && memcmp(ks, key, klen) == 0) {
            p = jskip_ws(ke + 1, obj_end);
            if (p < obj_end && *p == ':') p++;
            p = jskip_ws(p, obj_end);
            if (out_end) *out_end = jskip_value(p, obj_end);
            return p;
        }
        p = jskip_ws(ke + 1, obj_end);
        if (p < obj_end && *p == ':') p++;
        p = jskip_value(p, obj_end);
        p = jskip_ws(p, obj_end);
        if (p >= obj_end) return NULL;
        if (*p == ',') { p++; continue; }
        return NULL;
    }
}

// 按点分路径定位值,如 "print" / "mc_percent" / "ams.ams[0].tray[1].remain"。
// base 指向根对象 '{';*out_end 输出值结束之后;找不到返回 NULL。
static const char *jpath(const char *base, int len, const char *path, const char **out_end)
{
    const char *end = base + len;
    const char *obj = base;
    const char *tok = path;

    for (;;) {
        char key[40];
        int klen = 0;
        int idx = -1;
        while (*tok && *tok != '.' && *tok != '[' && klen < (int)sizeof(key) - 1)
            key[klen++] = *tok++;
        key[klen] = 0;
        if (*tok == '[') {
            idx = 0;
            for (tok++; *tok >= '0' && *tok <= '9'; tok++) idx = idx * 10 + (*tok - '0');
            if (*tok == ']') tok++;
        }

        const char *ve = NULL;
        const char *val = jfind_key(obj, end, key, klen, &ve);
        if (!val) return NULL;

        if (idx >= 0) {                          // 数组元素:必须先取第 idx 个元素,
            const char *p = jskip_ws(val, ve);   // 再判断路径是否结束(否则
            if (p >= ve || *p != '[') return NULL; // "ams.ams[0]" 会返回整个数组)
            p++;
            for (int i = 0; i < idx; i++) {
                p = jskip_ws(p, ve);
                if (p >= ve) return NULL;
                p = jskip_value(p, ve);
                p = jskip_ws(p, ve);
                if (p < ve && *p == ',') p++;
            }
            p = jskip_ws(p, ve);
            if (p >= ve || *p == ']') return NULL;
            val = p;
            ve = jskip_value(p, ve);
        }

        if (*tok == 0) { if (out_end) *out_end = ve; return val; }

        obj = jskip_ws(val, ve);                 // 嵌套对象/数组元素须为对象才能继续
        end = ve;
        if (obj >= end || *obj != '{') return NULL;
        if (*tok == '.') tok++;
    }
}

// 值区间转 int(兼容带引号的字符串数值,如 X2D/AMS2 的 "26.2" / "42")
static int jint(const char *v, const char *ve, int def)
{
    if (!v || v >= ve) return def;
    if (*v == '"') {                             // 剥掉字符串引号,否则 atoi 见到 '"' 返回 0
        v++;
        if (v < ve && ve[-1] == '"') ve--;
        if (v >= ve) return def;
    }
    char buf[24];
    int n = (int)(ve - v);
    if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
    memcpy(buf, v, n);
    buf[n] = 0;
    return atoi(buf);
}

// 值区间若是字符串则复制内容(跳过转义)到 out,返回 true
static bool jstr(const char *v, const char *ve, char *out, int n)
{
    if (!v || v >= ve || *v != '"') return false;
    const char *p = v + 1;
    const char *e = ve - 1;                       // 指向结束引号
    int w = 0;
    while (p < e && w < n - 1) {
        if (*p == '\\' && p + 1 < e) {
            char nx = p[1];
            if (nx == 'u') { p += 6; continue; }              // 跳过 \uXXXX
            if (nx == '"' || nx == '\\' || nx == '/' || nx == 'b' ||
                nx == 'f' || nx == 'n' || nx == 'r' || nx == 't') { p += 2; continue; }
        }
        out[w++] = *p++;
    }
    out[w] = 0;
    return w > 0;
}

// Decode the job name directly into a bounded UTF-8 buffer. The telemetry
// cursor still avoids allocating a JSON tree for the full printer report.
static bool job_hex4(const char *p, const char *end, uint32_t *value)
{
    if (end - p < 4) return false;
    uint32_t result = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c >= '0' && c <= '9') result = (result << 4) | (c - '0');
        else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f')
            result = (result << 4) | ((c | 0x20) - 'a' + 10);
        else return false;
    }
    *value = result;
    return true;
}

static bool job_escape(const char **cursor, const char *end, uint32_t *value)
{
    const char *p = *cursor + 1;
    if (p == end) return false;
    char escape = *p++;
    switch (escape) {
    case '"': case '\\': case '/':
        *value = (unsigned char)escape;
        break;
    case 'b': case 'f': case 'n': case 'r': case 't':
        *value = 0;              // Control characters are omitted from the label.
        break;
    case 'u':
        if (!job_hex4(p, end, value)) return false;
        p += 4;
        if (*value >= 0xD800 && *value <= 0xDBFF) {
            uint32_t low;
            if (end - p < 6 || p[0] != '\\' || p[1] != 'u' ||
                !job_hex4(p + 2, end, &low) || low < 0xDC00 || low > 0xDFFF) return false;
            *value = 0x10000 + ((*value - 0xD800) << 10) + (low - 0xDC00);
            p += 6;
        } else if (*value >= 0xDC00 && *value <= 0xDFFF) {
            return false;
        }
        break;
    default:
        return false;
    }
    *cursor = p;
    return true;
}

static size_t job_encode_utf8(uint32_t value, char out[4])
{
    if (value < 0x80) {
        out[0] = (char)value;
        return 1;
    }
    static const unsigned char prefix[] = {0, 0, 0xC0, 0xE0, 0xF0};
    size_t width = value < 0x800 ? 2 : value < 0x10000 ? 3 : 4;
    for (size_t i = width - 1; i > 0; i--) {
        out[i] = (char)(0x80 | (value & 0x3F));
        value >>= 6;
    }
    out[0] = (char)(prefix[width] | value);
    return width;
}

static size_t job_utf8_width(const char *p, const char *end)
{
    unsigned char first = (unsigned char)p[0];
    if (first < 0x80) return 1;
    if (first < 0xC2 || first > 0xF4) return 0;
    size_t width = first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4;
    if ((size_t)(end - p) < width) return 0;
    unsigned char second = (unsigned char)p[1];
    // Reject overlong sequences, UTF-8 surrogates and values past U+10FFFF.
    if ((first == 0xE0 && second < 0xA0) || (first == 0xED && second >= 0xA0) ||
        (first == 0xF0 && second < 0x90) || (first == 0xF4 && second >= 0x90)) return 0;
    for (size_t i = 1; i < width; i++) {
        if (((unsigned char)p[i] & 0xC0) != 0x80) return 0;
    }
    return width;
}

static bool decode_job_name(const char *v, const char *ve, char *out, size_t capacity)
{
    if (ve - v < 2 || v[0] != '"' || ve[-1] != '"') return false;
    const char *end = ve - 1;
    const char *p = v + 1;
    size_t used = 0;
    bool truncated = false;
    while (p < end) {
        char encoded[4];
        const char *bytes = p;
        size_t width;
        if (*p == '\\') {
            uint32_t value;
            if (!job_escape(&p, end, &value)) return false;
            if (value < 0x20) continue;
            width = job_encode_utf8(value, encoded);
            bytes = encoded;
        } else {
            if ((unsigned char)*p < 0x20) {
                p++;
                continue;
            }
            width = job_utf8_width(p, end);
            if (!width) return false;
            p += width;
        }
        // Once a whole character won't fit, keep only the prefix. Validate the
        // remaining input before replacing a previously known task name.
        if (width >= capacity - used) truncated = true;
        if (!truncated) {
            memcpy(out + used, bytes, width);
            used += width;
        }
    }
    out[used] = '\0';
    return true;
}

// 提取 int 字段:路径存在才更新(增量报文缺字段时保留旧值)
#define JUPDATE_INT(pr, plen, path, dst) do { \
        const char *_e = NULL; \
        const char *_v = jpath((pr), (plen), (path), &_e); \
        if (_v) (dst) = jint(_v, _e, (dst)); \
    } while (0)
// 同字段多个命名,任一匹配即更新
#define JUPDATE_INT2(pr, plen, p1, p2, dst) do { \
        const char *_e = NULL; \
        const char *_v = jpath((pr), (plen), (p1), &_e); \
        if (!_v) _v = jpath((pr), (plen), (p2), &_e); \
        if (_v) (dst) = jint(_v, _e, (dst)); \
    } while (0)
// 四字段名兼容(X2D 与老机型命名不同)
#define JUPDATE_INT4(pr, plen, p1, p2, p3, p4, dst) do { \
        const char *_e = NULL; \
        const char *_v = jpath((pr), (plen), (p1), &_e); \
        if (!_v) _v = jpath((pr), (plen), (p2), &_e); \
        if (!_v) _v = jpath((pr), (plen), (p3), &_e); \
        if (!_v) _v = jpath((pr), (plen), (p4), &_e); \
        if (_v) (dst) = jint(_v, _e, (dst)); \
    } while (0)

static bool jarray(const char *value, const char *end) {
    if (!value || !end) return false;
    value = jskip_ws(value, end);
    return value < end && *value == '[' && end[-1] == ']';
}

// Unlike jint, a missing or invalid value must not turn into a known 0% or slot 0.
static int jmaterial_number(const char *value, const char *end, int max, int fallback)
{
    if (!value || value >= end) return fallback;
    if (*value == '"' && end[-1] == '"') { value++; end--; }
    if (value >= end) return fallback;

    int number = 0;
    for (; value < end; value++) {
        int digit = *value - '0';
        if (digit < 0 || digit > 9 || number > (max - digit) / 10) return fallback;
        number = number * 10 + digit;
    }
    return number;
}

static int virtual_tray_index(int id)
{
    if (id == 0xfe00 || id == 0xff00) id >>= 8;
    return id == 254 || id == 255 ? id - 254 : -1;
}

static void merge_external_tray(bambu_tray_t *slot, const char *tray, int len)
{
    const char *v, *end;
    char type[sizeof(slot->tray_type)] = "";
    char name[32] = "", brand[32] = "";
    v = jpath(tray, len, "tray_type", &end);
    bool has_type = v && *v == '"';
    if (has_type) jstr(v, end, type, sizeof(type));
    v = jpath(tray, len, "tray_id_name", &end);
    bool has_name = v && *v == '"';
    if (has_name) jstr(v, end, name, sizeof(name));
    v = jpath(tray, len, "tray_sub_brands", &end);
    bool has_brand = v && *v == '"';
    if (has_brand) jstr(v, end, brand, sizeof(brand));

    // An empty virtual slot can carry a default colour (even opaque black).
    const char *material_name = brand[0] ? brand : name;
    if (has_type && !type[0] && !material_name[0]) {
        memset(slot, 0, sizeof(*slot));
        slot->tray_pct = -1;
        return;
    }
    // A changed material type must not inherit the last spool's remaining weight or colour.
    if (!slot->is_used || (has_type && slot->tray_type[0] && strcmp(slot->tray_type, type))) {
        memset(slot, 0, sizeof(*slot));
        slot->tray_pct = -1;
    }
    if (has_type) strlcpy(slot->tray_type, type, sizeof(slot->tray_type));
    if (has_name || has_brand) copy_utf8(material_name, slot->tray_name, sizeof(slot->tray_name));

    v = jpath(tray, len, "tray_color", &end);
    if (v) {
        char color[10] = "";
        jstr(v, end, color, sizeof(color));
        size_t n = strlen(color);
        bool valid = (n == 6 || n == 8) && strspn(color, "0123456789abcdefABCDEF") == n;
        slot->color_valid = valid && (n == 6 || (color[6] != '0' || color[7] != '0'));
        slot->tray_color = slot->color_valid ? parse_color(color) : 0;
    }
    v = jpath(tray, len, "remain", &end);
    if (v) slot->tray_pct = jmaterial_number(v, end, 100, -1);
    v = jpath(tray, len, "tray_weight", &end);
    if (v) slot->tray_weight = jmaterial_number(v, end, INT32_MAX, 0);
    slot->tray_remain = slot->tray_pct >= 0 && slot->tray_weight > 0
        ? (int)(((int64_t)slot->tray_weight * slot->tray_pct + 50) / 100) : 0;
    slot->is_used = slot->tray_type[0] || slot->tray_name[0];
}

static void merge_external_spools(bambu_state_t *st, const char *pr, int len)
{
    const char *end = NULL;
    const char *array = jpath(pr, len, "vir_slot", &end);
    if (jarray(array, end)) {
        const char *tray = jskip_ws(array + 1, end);
        if (*tray == ']') {
            memset(st->external_trays, 0, sizeof(st->external_trays));
            st->external_reported = st->external_uses_virtual_slots = true;
        }
        while (tray < end && *tray != ']') {
            const char *next = jskip_value(tray, end);
            if (next <= tray) break;
            if (*tray == '{' && next[-1] == '}') {
                const char *id_end = NULL;
                const char *id = jpath(tray, (int)(next - tray), "id", &id_end);
                int index = virtual_tray_index(jmaterial_number(id, id_end, UINT16_MAX, -1));
                if (index >= 0) {
                    if (!st->external_uses_virtual_slots)
                        memset(st->external_trays, 0, sizeof(st->external_trays));
                    st->external_reported = st->external_uses_virtual_slots = true;
                    merge_external_tray(&st->external_trays[index], tray, (int)(next - tray));
                }
            }
            tray = jskip_ws(next, end);
            if (tray >= end || *tray != ',') break;
            tray = jskip_ws(tray + 1, end);
        }
        return;
    }

    // Legacy devices describe one spool regardless of the id inside vt_tray.
    const char *legacy = jpath(pr, len, "vt_tray", &end);
    if (!st->external_uses_virtual_slots && legacy && legacy < end && *legacy == '{' && end[-1] == '}') {
        st->external_reported = true;
        merge_external_tray(&st->external_trays[0], legacy, (int)(end - legacy));
    }
}

static bool material_mask(const char *value, const char *end, uint32_t *mask)
{
    if (!value || value >= end) return false;
    unsigned base = 10;
    if (*value == '"' && end[-1] == '"') {
        base = 16;
        ++value;
        --end;
        if (end - value >= 2 && value[0] == '0' && (value[1] == 'x' || value[1] == 'X')) value += 2;
    }
    if (value == end) return false;
    uint32_t number = 0;
    for (; value < end; ++value) {
        unsigned digit;
        if (*value >= '0' && *value <= '9') digit = (unsigned)(*value - '0');
        else if (base == 16 && (*value | 32) >= 'a' && (*value | 32) <= 'f')
            digit = (unsigned)((*value | 32) - 'a') + 10;
        else return false;
        if (number > (UINT32_MAX - digit) / base) return false;
        number = number * base + digit;
    }
    *mask = number;
    return true;
}

static void merge_ams_tray(bambu_tray_t *slot, const char *tray, int len)
{
    const char *end = NULL;
    const char *v = jpath(tray, len, "tray_type", &end);
    if (v && *v == '"') {
        char type[sizeof(slot->tray_type)] = "";
        jstr(v, end, type, sizeof(type));
        strlcpy(slot->tray_type, type, sizeof(slot->tray_type));
    }
    v = jpath(tray, len, "tray_color", &end);
    if (v) {
        char color[10] = "";
        jstr(v, end, color, sizeof(color));
        size_t n = strlen(color);
        bool valid = (n == 6 || n == 8) && strspn(color, "0123456789abcdefABCDEF") == n;
        slot->tray_color = valid ? parse_color(color) : 0;
        slot->color_valid = valid && (n == 8 ? (color[6] != '0' || color[7] != '0') : slot->tray_color != 0);
    }
    v = jpath(tray, len, "remain", &end);
    if (v) slot->tray_pct = jmaterial_number(v, end, 100, -1);
    v = jpath(tray, len, "tray_weight", &end);
    if (v) slot->tray_weight = jmaterial_number(v, end, INT32_MAX, 0);
    v = jpath(tray, len, "tray_id_name", &end);
    if (v && *v == '"') {
        char name[32] = "";
        jstr(v, end, name, sizeof(name));
        copy_utf8(name, slot->tray_name, sizeof(slot->tray_name));
    }
    slot->tray_remain = slot->tray_pct > 0 && slot->tray_weight > 0
        ? (int)(((int64_t)slot->tray_weight * slot->tray_pct + 50) / 100) : 0;
    slot->is_used = slot->tray_type[0] || slot->color_valid || slot->tray_name[0] ||
                    slot->tray_weight > 0 || slot->tray_pct > 0;
}

static bool merge_ams_unit(const char *unit, int len, int *humidity, int *humidity_raw,
                           int *temp, bambu_tray_t *trays, int count)
{
    const char *end;
    const char *v = jpath(unit, len, "humidity", &end);
    if (v) *humidity = jint(v, end, -1);
    v = jpath(unit, len, "humidity_raw", &end);
    if (v) *humidity_raw = jint(v, end, 0);
    v = jpath(unit, len, "temp", &end);
    if (v) *temp = jint(v, end, 0);
    for (int i = 0; i < count; i++) {
        char path[16];
        snprintf(path, sizeof(path), "tray[%d]", i);
        const char *tray = jpath(unit, len, path, &end);
        if (!tray || *tray != '{') break;
        int tray_len = (int)(end - tray);
        v = jpath(tray, tray_len, "id", &end);
        int id = v ? jmaterial_number(v, end, 255, -1) : i;
        if (id >= 0 && id < count) merge_ams_tray(&trays[id], tray, tray_len);
    }
    for (int i = 0; i < count; i++) if (trays[i].is_used) return true;
    return *humidity > 0 || *humidity_raw > 0 || *temp > 0;
}

static void apply_ams_presence(bambu_state_t *st, uint32_t bits)
{
    for (int i = 0; i < BAMBU_AMS_MAX; i++) {
        bambu_ams_t *unit = &st->ams[i];
        bool present = bambu_ams_present(bits, i);
        if (!present || !unit->present) {
            memset(unit, 0, sizeof(*unit));
            unit->humidity = -1;
            for (int j = 0; j < BAMBU_TRAY_MAX; j++) unit->tray[j].tray_pct = -1;
        }
        unit->present = present;
    }
    for (int i = 0; i < BAMBU_HT_MAX; i++) {
        bambu_ht_t *unit = &st->ht[i];
        bool present = bambu_ams_present(bits, BAMBU_HT_FIRST_ID + i);
        if (!present || !unit->present) {
            memset(unit, 0, sizeof(*unit));
            unit->humidity = -1;
            unit->tray.tray_pct = -1;
        }
        unit->present = present;
    }
}

static void merge_ams_array(bambu_state_t *st, const char *array, const char *end,
                            bool has_mask, uint32_t bits)
{
    const char *unit = jskip_ws(array + 1, end);
    // An empty legacy array clears membership; a valid mask takes precedence.
    if (!has_mask && *unit == ']') apply_ams_presence(st, 0);
    else if (!has_mask && *unit == '{') {
        const char *first_end = jskip_value(unit, end);
        const char *id_end;
        if (!jpath(unit, (int)(first_end - unit), "id", &id_end))
            memset(st->ams, 0, sizeof(st->ams));
    }
    for (int i = 0; unit < end && *unit != ']'; i++) {
        const char *next = jskip_value(unit, end);
        if (next <= unit) break;
        if (*unit == '{') {
            int len = (int)(next - unit);
            const char *value_end;
            const char *value = jpath(unit, len, "id", &value_end);
            int id = value ? jmaterial_number(value, value_end, 255, -1) : i;
            if (!has_mask || bambu_ams_present(bits, id)) {
                int ht_index = bambu_ht_index(id);
                if (ht_index >= 0) {
                    bambu_ht_t *a = &st->ht[ht_index];
                    if (!a->present) a->tray.tray_pct = -1;
                    bool tray_reported = jpath(unit, len, "tray[0]", &value_end) != NULL;
                    bool data_present = merge_ams_unit(unit, len, &a->humidity, &a->humidity_raw,
                                                       &a->temp, &a->tray, 1);
                    a->present |= data_present || tray_reported;
                } else if (id >= 0 && id < BAMBU_AMS_MAX) {
                    bambu_ams_t *a = &st->ams[id];
                    if (!value && !has_mask) memset(a, 0, sizeof(*a));
                    if (!a->present) for (int j = 0; j < BAMBU_TRAY_MAX; j++) a->tray[j].tray_pct = -1;
                    a->present |= merge_ams_unit(unit, len, &a->humidity, &a->humidity_raw,
                                                 &a->temp, a->tray, BAMBU_TRAY_MAX);
                }
            }
        }
        unit = jskip_ws(next, end);
        if (unit >= end || *unit != ',') break;
        unit = jskip_ws(unit + 1, end);
    }
}

static void merge_ams_units(bambu_state_t *st, const char *report, int len)
{
    const char *end = NULL;
    const char *value = jpath(report, len, "ams.ams_exist_bits", &end);
    uint32_t bits = 0;
    bool has_mask = material_mask(value, end, &bits);
    if (has_mask) {
        st->ams_topology_known = true;
        apply_ams_presence(st, bits);
    }
    const char *array = jpath(report, len, "ams.ams", &end);
    if (!jarray(array, end)) array = jpath(report, len, "ams", &end);
    if (jarray(array, end)) {
        st->ams_topology_known = true;
        merge_ams_array(st, array, end, has_mask, bits);
    }
    value = jpath(report, len, "ams.tray_exist_bits", &end);
    uint32_t trays;
    if (material_mask(value, end, &trays)) {
        for (int i = 0; i < BAMBU_AMS_MAX; i++) {
            for (int j = 0; j < BAMBU_TRAY_MAX; j++) {
                if (!(trays & (1u << (i * BAMBU_TRAY_MAX + j))))
                    st->ams[i].tray[j] = (bambu_tray_t){.tray_pct = -1};
            }
        }
        for (int i = 0; i < BAMBU_HT_MAX; i++) {
            if (!(trays & (1u << (16 + i)))) st->ht[i].tray = (bambu_tray_t){.tray_pct = -1};
        }
    }
    st->ams_count = 0;
    for (int i = 0; i < BAMBU_AMS_MAX; i++) st->ams_count += st->ams[i].present;
    for (int i = 0; i < BAMBU_HT_MAX; i++) st->ams_count += st->ht[i].present;
}

static void update_material_activity(bambu_state_t *st, const char *pr, int len)
{
    const char *end = NULL;
    const char *value = jpath(pr, len, "ams.tray_now", &end);
    if (value) {
        int number = jmaterial_number(value, end, UINT16_MAX, -1);
        st->material_slot_known = number >= 0;
        if (st->material_slot_known) st->material_slot_now = (uint16_t)number;
    }
    int selected = st->material_slot_known ? st->material_slot_now : -1;
    st->ams_active = false;
    for (int a = 0; a < BAMBU_AMS_MAX; a++) {
        for (int t = 0; t < BAMBU_TRAY_MAX; t++) {
            bool active = st->ams[a].present && selected == a * BAMBU_TRAY_MAX + t;
            st->ams[a].tray[t].active = active;
            if (active) st->ams_active = true;
        }
    }

    for (int i = 0; i < BAMBU_HT_MAX; i++) {
        st->ht[i].tray.active = st->ht[i].present && bambu_ht_active(selected, i);
        st->ams_active |= st->ht[i].tray.active;
    }

    // Plain 255 means no current tray. A packed virtual id explicitly selects a spool.
    int external_index = selected == 255 ? -1 : virtual_tray_index(selected);
    if (!st->external_uses_virtual_slots && external_index >= 0) external_index = 0;
    for (int i = 0; i < BAMBU_EXTERNAL_MAX; i++)
        st->external_trays[i].active = st->external_trays[i].is_used && i == external_index;
}

static bool is_print_transition(const char *previous, const char *current)
{
    if (!previous[0] || !strcmp(previous, current)) return false;
    return !strcmp(current, "RUNNING") ||
           (!strcmp(current, "FINISH") &&
            (!strcmp(previous, "RUNNING") || !strcmp(previous, "PAUSE")));
}

static void parse_report(int idx, const char *data, int len)
{
    bambu_state_t *const st = &s_state[idx];
    notify_kind_t notification = NOTIFY_NONE;
    const char *pe = NULL;
    const char *pr = jpath(data, len, "print", &pe);
    if (!pr || pr >= pe) return;      // 无 print(增量空报文等)
    int plen = (int)(pe - pr);

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        const char *v, *ve;

        v = jpath(pr, plen, "gcode_state", &ve);
        if (v) {
            char gs[10];
            if (jstr(v, ve, gs, sizeof(gs)) && gs[0]) {
                s_gcode_reported_us[idx] = esp_timer_get_time();
                notification = app_notify_transition(st->gcode_state, gs);
                bool changed = strcmp(st->gcode_state, gs) != 0;
                if (is_print_transition(st->gcode_state, gs)) {
                    atomic_fetch_add_explicit(&s_print_transition_sequence, 1, memory_order_relaxed);
                }
                strlcpy(st->gcode_state, gs, sizeof(st->gcode_state));
                // 状态切换到 IDLE / FINISH / FAILED 且不再是打印中:
                // 清空残留的旧进度/层数/温度/任务,避免界面出现"空闲 + 53%"这种矛盾。
                if (changed && (strcmp(gs, "IDLE") == 0 || strcmp(gs, "FINISH") == 0 ||
                                strcmp(gs, "FAILED") == 0)) {
                    st->pct = 0;
                    st->remain_min = 0;
                    st->layer = 0;
                    st->total_layer = 0;
                    st->nozzle_t = 0;
                    st->nozzle_target = 0;
                    st->bed_t = 0;
                    st->bed_target = 0;
                    st->chamber_t = 0;
                    st->job[0] = 0;
                }
            }
        }

        // 增量推送:报文里出现字段才更新,否则保留旧值,避免温度/进度被清零。
        JUPDATE_INT(pr, plen, "mc_percent", st->pct);
        JUPDATE_INT(pr, plen, "mc_remaining_time", st->remain_min);
        JUPDATE_INT(pr, plen, "layer_num", st->layer);
        JUPDATE_INT(pr, plen, "total_layer_num", st->total_layer);
        // 温度字段不同型号有不同命名,两种都试
        JUPDATE_INT2(pr, plen, "nozzle_temper", "nozzle_temperature", st->nozzle_t);
        JUPDATE_INT2(pr, plen, "nozzle_target_temper", "nozzle_target_temperature", st->nozzle_target);
        JUPDATE_INT2(pr, plen, "bed_temper", "bed_temperature", st->bed_t);
        JUPDATE_INT2(pr, plen, "bed_target_temper", "bed_target_temperature", st->bed_target);
        // 腔温:X2D 实测字段为 print.device.ctc.info.temp(CTC=腔温控制,藏于 device 子对象,
        // print 一层枚举不到);老机型为 print 一层 chamber_temper,H2D 另有 ctc_info.temp
        JUPDATE_INT4(pr, plen, "device.ctc.info.temp", "ctc_info.temp",
                     "chamber_temper", "chamber_temperature", st->chamber_t);
        // 风扇:原始值 0~15,存成百分比;字段缺失时反算原值再更新,保证幂等
        {
            int fan_raw = st->fan_cooling_pct * 15 / 100;
            JUPDATE_INT(pr, plen, "cooling_fan_speed", fan_raw);
            st->fan_cooling_pct = fan_raw * 100 / 15;
        }
        JUPDATE_INT(pr, plen, "spd_lvl", st->spd_lvl);
        JUPDATE_INT(pr, plen, "wifi_signal", st->wifi_signal);

        v = jpath(pr, plen, "subtask_name", &ve);
        if (!v) v = jpath(pr, plen, "gcode_file", &ve);   // X2D 部分固件用 gcode_file
        if (v) {
            char job[sizeof(st->job)];
            // Keep the existing job when Core receives an empty update.
            if (decode_job_name(v, ve, job, sizeof(job)) && job[0]) {
                strlcpy(st->job, job, sizeof(st->job));
            }
        }

        v = jpath(pr, plen, "net.info[0].ip", &ve);
        if (v) st->printer_ip = jint(v, ve, 0);

        // ---------- AMS:只在报文携带 AMS 数据时刷新 ----------
        // 增量 push_status 报文没有 AMS 段;若无条件清零,AMS 页会在增量到达时
        // 闪没(全量 pushall 每 30 秒才来一次),故先探测再清。
        {
            merge_ams_units(st, pr, plen);
            merge_external_spools(st, pr, plen);
            update_material_activity(st, pr, plen);
        }

        // ---------- HMS 错误码:数组元素取 code/ecode/hms_code ----------
        // 只在报文携带 hms 字段时刷新(增量报文无 hms 段,避免误清告警)
        {
            const char *he = NULL;
            const char *hms = jpath(pr, plen, "hms", &he);
            if (hms && hms < he) {
                st->hms_count = 0;
                const char *hp = jskip_ws(hms, he);
                bool is_arr = (hp < he && *hp == '[');
                for (int i = 0; i < BAMBU_HMS_MAX; i++) {
                    char path[40];
                    snprintf(path, sizeof(path), is_arr ? "hms[%d]" : "hms", i);
                    const char *ie = NULL;
                    const char *item = jpath(pr, plen, path, &ie);
                    if (!item || item >= ie) break;
                    int ilen = (int)(ie - item);

                    uint32_t code = 0;
                    const char *ce = NULL;
                    const char *c = jpath(item, ilen, "code", &ce);
                    if (!c) c = jpath(item, ilen, "ecode", &ce);
                    if (!c) c = jpath(item, ilen, "hms_code", &ce);
                    if (c && c < ce) {
                        if (*c == '"') {                 // hex 字符串
                            char hb[16];
                            if (jstr(c, ce, hb, sizeof(hb))) code = (uint32_t)strtoul(hb, NULL, 16);
                        } else {
                            code = (uint32_t)jint(c, ce, 0);
                        }
                    }
                    if (code) {
                        st->hms[st->hms_count].code = code;
                        st->hms_count++;
                    }
                }
            }
        }

        s_ever_data[idx] = true;
        xSemaphoreGive(s_lock);
    }

    // Only an observed transition in this printer's real report may notify.
    // The first historical FINISH snapshot after boot is merely a baseline.
    if (notification != NOTIFY_NONE) {
        ESP_LOGI(TAG, "printer=%d notification=%d", idx, notification);
        app_notify_trigger(notification);
    }

    // 节流打印提取摘要,便于确认解析与内存状态(INFO 级)
    {
        static int64_t s_last_summary;
        int64_t now = esp_timer_get_time();
        if (now - s_last_summary > 10 * 1000000) {
            s_last_summary = now;
            ESP_LOGI(TAG,
                     PP_TEXT("m%d 摘要: state=%s pct=%d%% nz=%d/%d bed=%d/%d cham=%d ams=%d hms=%d ", "m%d report: state=%s pct=%d%% nz=%d/%d bed=%d/%d cham=%d ams=%d hms=%d ")
                     "(A0 h=%d/%d u=%d) (A1 h=%d/%d u=%d) (A2 h=%d/%d u=%d) (A3 h=%d/%d u=%d) "
                     "job=%s heap=%d",
                     idx, st->gcode_state, st->pct,
                     st->nozzle_t, st->nozzle_target,
                     st->bed_t, st->bed_target,
                     st->chamber_t,
                     st->ams_count, st->hms_count,
                     st->ams[0].humidity, st->ams[0].humidity_raw, st->ams[0].tray[0].is_used,
                     st->ams[1].humidity, st->ams[1].humidity_raw, st->ams[1].tray[0].is_used,
                     st->ams[2].humidity, st->ams[2].humidity_raw, st->ams[2].tray[0].is_used,
                     st->ams[3].humidity, st->ams[3].humidity_raw, st->ams[3].tray[0].is_used,
                     st->job, (int)esp_get_free_heap_size());
        }
    }
}

// ---------------------------------------------------------------- 事件

static void reset_report(void)
{
    if (!s_report.data) return;
    free(s_report.data);
    memset(&s_report, 0, sizeof(s_report));
}

static void on_report(esp_mqtt_event_handle_t event)
{
    int offset = event->current_data_offset;
    int total = event->total_data_len;
    int len = event->data_len;
    if (total <= 0 || total > MQTT_REPORT_MAX_BYTES || offset < 0 || offset > total ||
        len < 0 || len > total - offset || (len > 0 && !event->data)) {
        reset_report();
        return;
    }

    // The first event includes the topic. Continuations can omit it, and
    // their data points into the same SDK buffer reused for each read.
    if (offset == 0 && event->topic) {
        reset_report();
        int machine = idx_from_topic(event->topic, event->topic_len);
        if (machine < 0) return;
        if (len == total) {
            parse_report(machine, event->data, len);
            return;
        }
        char *buffer = malloc((size_t)total);
        if (!buffer) {
            ESP_LOGW(TAG, "MQTT report assembly unavailable for %d bytes", total);
            return;
        }
        s_report.data = buffer;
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

// 只读刷新：请求打印机状态快照。
static void push_pushall(int idx)
{
    if (!s_cli || idx < 0 || idx >= s_mcount) return;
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
        ESP_LOGI(TAG, PP_TEXT("拓竹云已连接(机器数=%d)", "Connected to Bambu Cloud (%d printers)"), s_mcount);
        s_conn_since = esp_timer_get_time();
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            for (int i = 0; i < s_mcount; i++) {
                s_gcode_reported_us[i] = 0;
                s_state[i].cloud = BAMBU_CLOUD_ONLINE;
            }
            xSemaphoreGive(s_lock);
        }
        // 每台机器各订阅 report topic,否则收不到推送
        for (int i = 0; i < s_mcount; i++) {
            char rt[48];
            snprintf(rt, sizeof(rt), "device/%.*s/report", (int)sizeof(s_sn[0]) - 1, sn_at(i));
            esp_mqtt_client_subscribe(s_cli, rt, 0);
            ESP_LOGI(TAG, PP_TEXT("已订阅 %s", "Subscribed to %s"), rt);
            push_pushall(i);
        }
        break;
    case MQTT_EVENT_DISCONNECTED:
        reset_report();
        ESP_LOGW(TAG, PP_TEXT("拓竹云断开,自动重连", "Bambu Cloud disconnected. Reconnecting."));
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            for (int i = 0; i < s_mcount; i++) s_state[i].cloud = BAMBU_CLOUD_CONNECTING;
            xSemaphoreGive(s_lock);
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
    s_lock = xSemaphoreCreateMutex();
    for (int i = 0; i < BAMBU_MACHINE_MAX; i++) {
        state_reset_online_part(&s_state[i]);
        s_state[i].cloud = BAMBU_CLOUD_OFF;
    }

    // 凭据解析:NVS 优先,空则回落 secrets.h(老机器兼容)。
    device_config_t cfgc;
    config_load_printers(&cfgc);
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

    // 旧配置可能有空槽。按原顺序收集有效设备，以序列号匹配状态与摄像头。
    s_mcount = 0;
    memset(s_sn, 0, sizeof(s_sn));
    memset(s_name, 0, sizeof(s_name));
    for (int i = 0; i < CFG_MACHINE_MAX; i++) {
        if (!cfgc.bambu_sn[i][0]) continue;
        strlcpy(s_sn[s_mcount], cfgc.bambu_sn[i], sizeof(s_sn[0]));
        strlcpy(s_name[s_mcount], cfgc.bambu_name[i], sizeof(s_name[0]));
        s_mcount++;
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

    char cid[24];
    make_client_id(cid, sizeof(cid));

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
    esp_mqtt_client_register_event(s_cli, MQTT_EVENT_ANY, on_mqtt, NULL);
    esp_mqtt_client_start(s_cli);

    if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE) {
        for (int i = 0; i < s_mcount; i++) s_state[i].cloud = BAMBU_CLOUD_CONNECTING;
        xSemaphoreGive(s_lock);
    }

    const esp_timer_create_args_t t = { .name = "bambu_push", .callback = push_timer_cb };
    esp_timer_create(&t, &s_push_timer);
    esp_timer_start_periodic(s_push_timer, PUSH_PERIOD_US);
    ESP_LOGI(TAG, PP_TEXT("MQTT 启动:%s user=%s 机器=%d 台", "MQTT start: %s user=%s printers=%d"), broker, s_uid, s_mcount);
}

int app_mqtt_machine_count(void)
{
    return s_mcount;
}

void app_mqtt_stop(void)
{
    if (s_push_timer) esp_timer_stop(s_push_timer);
    if (s_cli) {
        esp_err_t err = esp_mqtt_client_stop(s_cli);
        if (err != ESP_OK) ESP_LOGW(TAG, "MQTT stop: %s", esp_err_to_name(err));
        else reset_report();
    }
}

void app_mqtt_request_now(int idx)
{
    push_pushall(idx);
}

uint32_t app_mqtt_print_transition_sequence(void)
{
    return atomic_load_explicit(&s_print_transition_sequence, memory_order_relaxed);
}

bool app_mqtt_has_active_job(void)
{
    if (!s_lock) return false;
    bool active = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_mcount; i++) {
        const char *state = s_state[i].gcode_state;
        if (!strcmp(state, "RUNNING") || !strcmp(state, "PAUSE") || !strcmp(state, "PREPARE")) {
            active = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    return active;
}

bool app_mqtt_confirmed_idle(void)
{
    if (!s_lock || xSemaphoreTake(s_lock, pdMS_TO_TICKS(10)) != pdTRUE) return false;
    const int64_t now = esp_timer_get_time();
    bool idle = s_mcount > 0;
    for (int i = 0; i < s_mcount && idle; i++) {
        const char *state = s_state[i].gcode_state;
        int64_t last_report = s_gcode_reported_us[i];
        idle = s_state[i].cloud == BAMBU_CLOUD_ONLINE && last_report > 0 &&
               now - last_report <= 120 * INT64_C(1000000) &&
               (!strcmp(state, "IDLE") || !strcmp(state, "FINISH") || !strcmp(state, "FAILED"));
    }
    xSemaphoreGive(s_lock);
    return idle;
}

void app_mqtt_snapshot(int idx, bambu_state_t *out)
{
    if (!out) return;
    if (!s_lock || idx < 0 || idx >= BAMBU_MACHINE_MAX) {
        memset(out, 0, sizeof(*out));
        out->cloud = BAMBU_CLOUD_OFF;
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_state[idx];
    xSemaphoreGive(s_lock);
}

int app_mqtt_uptime_sec(void)
{
    if (s_conn_since == 0) return 0;
    return (int)((esp_timer_get_time() - s_conn_since) / 1000000LL);
}

const char *app_mqtt_sn(int idx)
{
    return (idx >= 0 && idx < BAMBU_MACHINE_MAX) ? s_sn[idx] : "";
}

const char *app_mqtt_name(int idx)
{
    if (idx < 0 || idx >= BAMBU_MACHINE_MAX) return NULL;
    return s_name[idx][0] ? s_name[idx] : NULL;
}

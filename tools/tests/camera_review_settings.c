#include "camera_review_common.h"
#include "app_config.h"
#include "app_camera_config.h"
#include "app_camera.h"
#include "camera_geometry.h"
#define STRINGIFY_NUM(n) STRINGIFY_NUM_IMPL(n)
#define STRINGIFY_NUM_IMPL(n) #n
#define JSON_LIMIT 1024
typedef void esp_tls_t;
typedef struct { int unused; } mbedtls_md5_context;
/* @READER@ */
typedef struct { size_t len; const uint8_t *p; } certificate_bytes_t;
typedef struct certificate_name { certificate_bytes_t oid,val; struct certificate_name *next; } mbedtls_x509_name;
typedef struct { mbedtls_x509_name subject; certificate_bytes_t raw; } mbedtls_x509_crt;
#define MBEDTLS_OID_AT_CN "CN"
#define MBEDTLS_X509_BADCERT_NOT_TRUSTED 1
static int mbedtls_sha256(const uint8_t *input,size_t size,uint8_t *output,int sha224) {
    assert(size==32); memcpy(output,input,32); return 0;
}
/* @VERIFY@ */
static device_config_t nvs_config;
static bool load_ok = true;
static const char *legacy_serial = "TESTLEGACY00001";
#define CFG_BAMBU_SERIAL legacy_serial
bool config_load(device_config_t *out) { *out = nvs_config; return load_ok; }
/* @ROSTER@ */
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define SBUF 1400
static char s_buf[SBUF], saved_serial[34];
static camera_config_t saved_camera;
static camera_config_t loaded_camera;
static bool paired;
static bool camera_load_ok=true, camera_save_ok=true;
static int saves, restarts, config_saves;
typedef struct { int content_len, read; const char *body; size_t written; char response[6500]; } httpd_req_t;
typedef void lv_obj_t;
static lv_obj_t *s_status;
static bool bsp_lvgl_lock(int timeout) { return true; }
static void bsp_lvgl_unlock(void) {}
static void lv_label_set_text(lv_obj_t *object, const char *text) {}
static unsigned lv_color_hex(unsigned hex) { return hex; }
static void lv_obj_set_style_text_color(lv_obj_t *object, unsigned color, unsigned part) {}
static const char *TAG = "provision";
static int httpd_req_recv(httpd_req_t *req, char *out, size_t size) {
    assert(size <= (size_t)(req->content_len - req->read));
    size_t got = size > 31 ? 31 : size;
    memcpy(out, req->body + req->read, got);
    req->read += (int)got;
    return (int)got;
}
static void httpd_resp_set_type(httpd_req_t *req, const char *type) { assert(strstr(type, "application/json")); }
static void httpd_resp_set_hdr(httpd_req_t *req, const char *key, const char *value) {
    assert(!strcmp(key, "Cache-Control") && !strcmp(value, "no-store"));
}
static esp_err_t httpd_resp_send_chunk(httpd_req_t *req, const char *value, size_t size) {
    assert(req->written + size < sizeof(req->response));
    if (value) memcpy(req->response + req->written, value, size);
    else assert(!size);
    req->written += size;
    req->response[req->written] = 0;
    return ESP_OK;
}
static void send_json(httpd_req_t *req, const char *json) { strlcpy(req->response,json,sizeof(req->response)); }
static void schedule_restart(int ms) { restarts++; }
bool config_save_account(const device_config_t *in) { nvs_config = *in; config_saves++; return true; }
void config_mark_provisioned(void) {}
bool camera_config_load(const char *serial, camera_config_t *out) {
    *out=loaded_camera;
    if (!camera_load_ok) { memset(out,0,sizeof(*out)); return false; }
    return true;
}
bool camera_config_save(const char *serial, const camera_config_t *cfg) {
    saves++;
    if (!camera_save_ok) return false;
    strlcpy(saved_serial,serial,sizeof(saved_serial)); saved_camera=*cfg; return true;
}
#define PROV_DEFAULT_REGION BAMBU_REGION_CHINA

/* @HELPERS@ */
/* @GET@ */
/* @POST@ */
/* @GET_CFG@ */
static void clear_discovery(void);
/* @SAVE_CFG@ */
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4200) // C11 flexible array in the production discovery record.
#endif
/* @CLOUD_TYPES@ */
#ifdef _MSC_VER
#pragma warning(pop)
#endif
/* @DISCOVERY@ */

static void verify_eight_manual(void) {
    strlcpy(nvs_config.wifi_ssid[2], "Fixture WiFi", sizeof(nvs_config.wifi_ssid[2]));
    char token[BAMBU_TOKEN_CAP];
    memset(token, 'A', sizeof(token) - 1);
    token[sizeof(token) - 1] = 0;
    char body[3600] = "region=global&uid=11111111111111111111111111111111&token=";
    size_t length = strlen(body);
    for (int i = 0; i < BAMBU_TOKEN_FORM_MAX; i++) {
        memcpy(body + length, "%41", 3);
        length += 3;
    }
    for (int i = 1; i <= CFG_MACHINE_MAX; i++) {
        char row[210];
        int used = snprintf(row, sizeof(row), "&sn%d=", i);
        for (int j = 0; j < 32; j++) {
            memcpy(row + used, j == 31 ? "%31" : "%41", 3);
            used += 3;
        }
        row[used - 1] = (char)('0' + i);
        used += snprintf(row + used, sizeof(row) - used, "&name%d=", i);
        for (int j = 0; j < 16; j++) {
            memcpy(row + used, j % 2 ? "%22" : "%5C", 3);
            used += 3;
        }
        assert(length + (size_t)used < sizeof(body));
        memcpy(body + length, row, (size_t)used);
        length += (size_t)used;
    }
    body[length] = 0;
    assert(strlen(body) > 1900);
    httpd_req_t save = {.body = body, .content_len = (int)strlen(body)};
    assert(save_handler(&save) == ESP_OK && !strcmp(save.response, "{\"ok\":1}"));
    assert(config_saves == 1 && restarts == 1 && config_machine_count(&nvs_config) == CFG_MACHINE_MAX);
    assert(strlen(nvs_config.bambu_sn[7]) == 32 && nvs_config.bambu_sn[7][31] == '8');
    assert(!strcmp(nvs_config.bambu_token, token));
    assert(!strcmp(nvs_config.wifi_ssid[2], "Fixture WiFi"));
    httpd_req_t cfg = {0};
    assert(cfg_handler(&cfg) == ESP_OK && strlen(cfg.response) > 500);
    assert(strstr(cfg.response, "\"limit\":8") && strstr(cfg.response, "\"sn8\":\"") && strstr(cfg.response, "\"name8\":\""));
    assert(strstr(cfg.response, "\"region\":\"global\"") && !strstr(cfg.response, "\"token\""));
    assert(cfg.response[strlen(cfg.response) - 1] == '}');
    const char *invalid[] = {"region=global&uid=1&token=x&sn1=ONE&sn8=ONE", "region=global&uid=1&token=x&sn8=ONE%00",
                             "region=global&uid=1&token=x&forgotten_sn8=ONE", "region=global&uid=1&token=x&sn8=ONE&name8=12345678901234567"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        httpd_req_t bad = {.body = invalid[i], .content_len = (int)strlen(invalid[i])};
        assert(save_handler(&bad) == ESP_OK && strstr(bad.response, "\"err\""));
        assert(config_saves == 1 && restarts == 1 && config_machine_count(&nvs_config) == CFG_MACHINE_MAX);
    }
    const char *wrong_region = "region=china&uid=11111111111111111111111111111111&token=&sn1=ONE";
    httpd_req_t crossed = {.body = wrong_region, .content_len = (int)strlen(wrong_region)};
    assert(save_handler(&crossed) == ESP_OK && strstr(crossed.response, "\"err\""));
    assert(config_saves == 1 && nvs_config.bambu_region == BAMBU_REGION_GLOBAL);
    const char *reduce = "region=china&uid=11&token=keep&sn8=ONLY8&name8=Retained";
    httpd_req_t update = {.body = reduce, .content_len = (int)strlen(reduce)};
    assert(save_handler(&update) == ESP_OK && !strcmp(update.response, "{\"ok\":1}"));
    assert(config_saves == 2 && restarts == 2 && config_machine_count(&nvs_config) == 1);
    assert(!strcmp(nvs_config.bambu_sn[0], "ONLY8") && !nvs_config.bambu_sn[7][0]);
    assert(!strcmp(nvs_config.bambu_name[0], "Retained") && !nvs_config.bambu_name[7][0]);
}

static void verify_eight_camera(void) {
    for (int i = 0; i < CFG_MACHINE_MAX; i++) {
        snprintf(nvs_config.bambu_sn[i], sizeof(nvs_config.bambu_sn[i]), "CAM-%d", i + 1);
        strlcpy(nvs_config.bambu_name[i], "abcdefghijklmnop", sizeof(nvs_config.bambu_name[i]));
    }
    memset(loaded_camera.host, 'x', sizeof(loaded_camera.host) - 1);
    memset(loaded_camera.model, '"', sizeof(loaded_camera.model) - 1);
    strlcpy(loaded_camera.access_code, "TEST1234", sizeof(loaded_camera.access_code));
    httpd_req_t get = {0};
    assert(camera_get_handler(&get) == ESP_OK && get.written > SBUF);
    assert(strstr(get.response, "\"index\":7") && !strstr(get.response, "TEST1234"));
    assert(get.response[get.written - 1] == '}');
    for (int i = 4; i < CFG_MACHINE_MAX; i++) {
        char body[96];
        snprintf(body, sizeof(body), "idx=%d&host=printer.test&code=NEW12345&mode=1&pair=0", i);
        httpd_req_t post = {.body = body, .content_len = (int)strlen(body)};
        assert(camera_save_handler(&post) == ESP_OK && !strcmp(post.response, "{\"ok\":1}"));
        assert(!strcmp(saved_serial, nvs_config.bambu_sn[i]));
    }
}

static void verify_eight_discovery(void) {
    static const int total = 17;
    s_pending_discovery = calloc(1, sizeof(*s_pending_discovery) + total * sizeof(s_pending_discovery->devices[0]));
    assert(s_pending_discovery);
    s_pending_discovery->count = total;
    s_pending_discovery->region = BAMBU_REGION_GLOBAL;
    s_pending_discovery->session = 1984;
    s_pending_discovery->expires = INT64_MAX;
    strlcpy(s_pending_discovery->uid, "100", sizeof(s_pending_discovery->uid));
    strlcpy(s_pending_discovery->token, "TEST-TOKEN", sizeof(s_pending_discovery->token));
    strlcpy(nvs_config.wifi_ssid[1], "Fixture WiFi", sizeof(nvs_config.wifi_ssid[1]));
    for (int i = 0; i < total; i++) {
        cloud_printer_t *device = &s_pending_discovery->devices[i];
        snprintf(device->serial, sizeof(device->serial), "DEVICE-FIXTURE-%02d", i);
        strlcpy(device->name, "\"\\\"1234567890123", sizeof(device->name));
    }
    httpd_req_t cloud = {0};
    assert(send_discovery(&cloud, s_pending_discovery) == ESP_OK);
    assert(strstr(cloud.response, "\"session\":1984") && strstr(cloud.response, "\"index\":16"));
    assert(!strstr(cloud.response, "TEST-TOKEN") && !strstr(cloud.response, "\"uid\""));
    assert(cloud.response[cloud.written - 1] == '}');
    const char *invalid[] = {"session=123&selected=16", "session=1984&selected=0,1,2,3,4,5,6,7,8",
                             "session=1984&selected=16,16", "session=1984&selected=17"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        httpd_req_t bad = {.body = invalid[i], .content_len = (int)strlen(invalid[i])};
        assert(discover_handler(&bad) == ESP_OK && strstr(bad.response, "\"err\""));
        assert(!config_saves && !restarts && s_pending_discovery);
    }
    const char *selection = "session=1984&selected=16%2C15%2C14%2C13%2C12%2C11%2C10%2C9";
    httpd_req_t post = {.body = selection, .content_len = (int)strlen(selection)};
    assert(discover_handler(&post) == ESP_OK && !strcmp(post.response, "{\"ok\":1,\"count\":8}"));
    assert(config_saves == 1 && restarts == 1 && !s_pending_discovery);
    assert(config_machine_count(&nvs_config) == 8 && !strcmp(nvs_config.bambu_token, "TEST-TOKEN"));
    assert(nvs_config.bambu_region == BAMBU_REGION_GLOBAL);
    assert(!strcmp(nvs_config.bambu_sn[0], "DEVICE-FIXTURE-16") && !strcmp(nvs_config.bambu_sn[7], "DEVICE-FIXTURE-09"));
    assert(!strcmp(nvs_config.wifi_ssid[1], "Fixture WiFi"));
}

int main(int argc, char **argv) {
    assert(argc==2); const char *scenario=argv[1];
    if (!strcmp(scenario, "eight-manual")) { verify_eight_manual(); return 0; }
    if (!strcmp(scenario, "eight-camera")) { verify_eight_camera(); return 0; }
    if (!strcmp(scenario, "eight-discover")) { verify_eight_discovery(); return 0; }
    if (!strcmp(scenario, "eight-select")) {
        int indices[CFG_MACHINE_MAX];
        assert(parse_cloud_selection("9,1,2,3,4,5,6,7", 10, indices) == 8);
        assert(indices[0] == 9 && indices[7] == 7);
        assert(!parse_cloud_selection("9,1,2,3,4,5,6,7,8", 10, indices));
        assert(!parse_cloud_selection("9,1,1", 10, indices));
        assert(!parse_cloud_selection("10,1", 10, indices));
        assert(!parse_cloud_selection("1,", 10, indices));
        return 0;
    }
    if (!strncmp(scenario,"pin-",4)) {
        paired=true;
        strlcpy(loaded_camera.host,"printer.test",sizeof(loaded_camera.host));
        strlcpy(loaded_camera.access_code,"TEST1234",sizeof(loaded_camera.access_code));
        loaded_camera.transport=1;
        memset(loaded_camera.certificate_sha256,0x42,32);
        const char *host="printer.test", *code="", *model="", *mode="1", *pair="pair=0";
        if (!strcmp(scenario,"pin-host")) host="192.168.1.99";
        if (!strcmp(scenario,"pin-code")) code="NEW12345";
        if (!strcmp(scenario,"pin-disable")) host="";
        if (!strcmp(scenario,"pin-enable")) loaded_camera.host[0]=0;
        if (!strcmp(scenario,"pin-model")) model="Renamed+Printer";
        if (!strcmp(scenario,"pin-mode")) mode="2";
        bool repair=!strcmp(scenario,"pin-repair") || !strcmp(scenario,"pin-repair-encoded");
        if (!strcmp(scenario,"pin-repair")) pair="pair=1";
        if (!strcmp(scenario,"pin-repair-encoded")) pair="pair=%31";
        if (!strcmp(scenario,"pin-repair-prefix")) pair="notpair=1";
        if (!strcmp(scenario,"pin-repair-suffix")) pair="repair=1";
        if (!strcmp(scenario,"pin-repair-value")) pair="pair=10";
        if (!strcmp(scenario,"pin-repair-nul")) pair="pair=1%00";
        if (!strcmp(scenario,"pin-repair-encoded-nul")) pair="pair=%31%00";
        if (!strcmp(scenario,"pin-omitted")) pair="other=0";
        if (!strcmp(scenario,"pin-empty")) pair="pair=";
        if (!strcmp(scenario,"pin-load-error")) { camera_load_ok=false; code="NEW12345"; }
        if (!strcmp(scenario,"pin-save-error")) camera_save_ok=false;
        char body[256];
        snprintf(body,sizeof(body),"idx=0&host=%s&code=%s&model=%s&mode=%s&%s",host,code,model,mode,pair);
        httpd_req_t req={.content_len=(int)strlen(body),.body=body};
        assert(camera_save_handler(&req)==ESP_OK);
        if (!camera_load_ok || !camera_save_ok) {
            assert(strstr(req.response,"\"err\"") && restarts==0);
            assert(saves==(camera_load_ok?1:0));
            assert(!saved_serial[0]); return 0;
        }
        assert(!strcmp(req.response,"{\"ok\":1}"));
        assert(saves==1 && restarts==1 && !strcmp(saved_serial,legacy_serial));
        uint8_t zero[32]={0};
        assert(!memcmp(saved_camera.certificate_sha256,repair?zero:loaded_camera.certificate_sha256,32));
        assert(!strcmp(saved_camera.host,host) && !strcmp(saved_camera.access_code,code[0]?code:"TEST1234"));
        assert(saved_camera.transport==mode[0]-'0');
        if (model[0]) assert(!strcmp(saved_camera.model,"Renamed Printer"));
        // The saved configuration must still reject a changed leaf with the
        // correct serial; explicit re-pair alone restores first-pair behavior.
        camera_reader_t reader={.config=saved_camera};
        strlcpy(reader.serial,legacy_serial,sizeof(reader.serial));
        uint8_t leaf[32]; memset(leaf,0x42,32);
        mbedtls_x509_crt cert={.subject={.oid={2,(const uint8_t *)"CN"},
            .val={strlen(legacy_serial),(const uint8_t *)legacy_serial}},.raw={32,leaf}};
        uint32_t flags=0;
        assert(verify_certificate(&reader,&cert,0,&flags)==0 && !flags && !reader.identity_failed);
        memset(leaf,0x43,32);
        assert(verify_certificate(&reader,&cert,0,&flags)==0 && reader.identity_failed==!repair);
        assert((flags!=0)==!repair);
        return 0;
    }
    int index=0; const char *expected=legacy_serial;
    if (!strcmp(scenario,"nvs") || !strcmp(scenario,"sparse")) {
        index=!strcmp(scenario,"sparse") ? 2 : 0; expected="TESTNVS00002";
        strlcpy(nvs_config.bambu_sn[index],expected,sizeof(nvs_config.bambu_sn[index]));
        strlcpy(nvs_config.bambu_name[index],"Printer A",sizeof(nvs_config.bambu_name[index]));
    } else if (!strcmp(scenario,"placeholder")) {
        device_config_t effective;
        legacy_serial="00C00AAAA000000"; assert(config_load_printers(&effective));
        assert(config_machine_count(&effective)==0);
        legacy_serial=""; assert(config_load_printers(&effective)); assert(config_machine_count(&effective)==0);
        httpd_req_t req={0}; assert(camera_get_handler(&req)==ESP_OK);
        assert(!strcmp(req.response,"{\"machines\":[]}")); return 0;
    } else if (!strcmp(scenario,"load-error")) load_ok=false;
    device_config_t effective;
    assert(config_load_printers(&effective)==load_ok);
    assert(!strcmp(effective.bambu_sn[index],expected));
    assert(index==0 || !effective.bambu_sn[0][0]);
    httpd_req_t get={0}; assert(camera_get_handler(&get)==ESP_OK);
    char selected[24]; snprintf(selected,sizeof(selected),"\"index\":%d",index);
    assert(strstr(get.response,selected)); assert(!strstr(get.response,"TEST1234"));
    assert(!strstr(get.response,"\"cert\"") && !strstr(get.response,"\"code\""));
    char body[160]; snprintf(body,sizeof(body),"idx=%d&host=printer.test&code=TEST1234&model=Test&mode=1&pair=0",index);
    httpd_req_t post={.content_len=(int)strlen(body),.body=body};
    assert(camera_save_handler(&post)==ESP_OK && !strcmp(post.response,"{\"ok\":1}"));
    assert(saves==1 && restarts==1 && !strcmp(saved_serial,expected));
    assert(!strcmp(saved_camera.access_code,"TEST1234") && !strcmp(saved_camera.host,"printer.test"));
    if (!strcmp(scenario,"legacy")) assert(config_machine_count(&nvs_config)==0); // No account migration/write.
    return 0;
}

#include "camera_review_common.h"
#include "app_config.h"

typedef int esp_err_t;
typedef int nvs_handle_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define NVS_READWRITE 2
#define ESP_LOGE(...) ((void)0)

static nvs_handle_t s_handle;
static bool s_open;
static esp_err_t flash_init_status = ESP_OK;
static unsigned storage_count, commits;
static struct {
    char key[16];
    char value[257];
} storage[32];

static esp_err_t nvs_flash_init(void) { return flash_init_status; }
static esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle) {
    assert(!strcmp(name, CFG_NVS_NS) && mode == NVS_READWRITE);
    *handle = 1;
    return ESP_OK;
}
static const char *esp_err_to_name(esp_err_t e) { return "fixture error"; }
static esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *out, size_t *size) {
    assert(handle == 1);
    for (unsigned i = 0; i < storage_count; i++) {
        if (strcmp(storage[i].key, key)) continue;
        size_t need = strlen(storage[i].value) + 1;
        if (need > *size) return ESP_FAIL;
        memcpy(out, storage[i].value, need);
        *size = need;
        return ESP_OK;
    }
    return ESP_FAIL;
}
static esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value) {
    assert(handle == 1);
    for (unsigned i = 0; i < storage_count; i++) {
        if (strcmp(storage[i].key, key)) continue;
        strlcpy(storage[i].value, value, sizeof(storage[i].value));
        return ESP_OK;
    }
    assert(storage_count < sizeof(storage) / sizeof(storage[0]));
    strlcpy(storage[storage_count].key, key, sizeof(storage[storage_count].key));
    strlcpy(storage[storage_count].value, value, sizeof(storage[storage_count].value));
    storage_count++;
    return ESP_OK;
}
static esp_err_t nvs_commit(nvs_handle_t handle) {
    assert(handle == 1);
    commits++;
    return ESP_OK;
}

/* @NVS_ROSTER@ */

int main(void) {
    device_config_t cfg;
    flash_init_status = ESP_FAIL;
    assert(!config_load(&cfg) && !storage_count && !commits);
    flash_init_status = ESP_OK;
    assert(nvs_set_str(1, "wifi_ssid", "Saved WiFi") == ESP_OK);
    assert(nvs_set_str(1, "wifi_pass", "Fixture pass") == ESP_OK);
    assert(nvs_set_str(1, "bambu_sn", "LEGACY-MACHINE") == ESP_OK);
    assert(config_load(&cfg) && !strcmp(cfg.bambu_sn[0], "LEGACY-MACHINE"));
    assert(config_wifi_count(&cfg) == 1 && config_machine_count(&cfg) == 1 && !commits);

    assert(nvs_set_str(1, "sn0", "FIRST-SLOT") == ESP_OK);
    assert(nvs_set_str(1, "sn1", "SECOND-SLOT") == ESP_OK);
    assert(nvs_set_str(1, "sn2", "THIRD-SLOT") == ESP_OK);
    assert(nvs_set_str(1, "sn3", "FOURTH-SLOT") == ESP_OK);
    assert(nvs_set_str(1, "nm3", "Old fourth") == ESP_OK);
    assert(config_load(&cfg) && config_machine_count(&cfg) == 4 && !cfg.bambu_sn[7][0]);
    assert(!strcmp(cfg.bambu_name[3], "Old fourth") && !commits);

    assert(nvs_set_str(1, "sn0", "") == ESP_OK);
    assert(nvs_set_str(1, "sn7", "SPARSE-LAST") == ESP_OK);
    assert(config_load(&cfg) && !cfg.bambu_sn[0][0] && !strcmp(cfg.bambu_sn[7], "SPARSE-LAST"));
    for (int i = 0; i < CFG_MACHINE_MAX; i++) {
        snprintf(cfg.bambu_sn[i], sizeof(cfg.bambu_sn[i]), "FIXTURE-%d", i + 1);
        snprintf(cfg.bambu_name[i], sizeof(cfg.bambu_name[i]), "Printer %d", i + 1);
    }
    assert(config_save(&cfg) && commits == 1);
    memset(&cfg, 0, sizeof(cfg));
    assert(config_load(&cfg) && config_machine_count(&cfg) == CFG_MACHINE_MAX);
    assert(!strcmp(cfg.bambu_sn[7], "FIXTURE-8") && !strcmp(cfg.bambu_name[7], "Printer 8"));
    assert(!strcmp(cfg.wifi_ssid[0], "Saved WiFi") && !strcmp(cfg.wifi_pass[0], "Fixture pass"));

    memset(cfg.bambu_sn + 1, 0, sizeof(cfg.bambu_sn) - sizeof(cfg.bambu_sn[0]));
    memset(cfg.bambu_name + 1, 0, sizeof(cfg.bambu_name) - sizeof(cfg.bambu_name[0]));
    assert(config_save(&cfg) && commits == 2);
    assert(config_load(&cfg) && config_machine_count(&cfg) == 1);
    assert(!cfg.bambu_sn[3][0] && !cfg.bambu_sn[7][0] && !cfg.bambu_name[7][0]);
    char legacy[33];
    size_t size = sizeof(legacy);
    assert(nvs_get_str(s_handle, "bambu_sn", legacy, &size) == ESP_OK && !strcmp(legacy, "FIXTURE-1"));
    return 0;
}

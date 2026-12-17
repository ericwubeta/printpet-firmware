#include "bambu_cloud.h"

#include <stdio.h>
#include <string.h>

static const bambu_cloud_region_config_t china = {
    .name = "china",
    .api_base = "https://api.bambulab.cn/v1",
    .api_host = "api.bambulab.cn",
    .mqtt_host = "cn.mqtt.bambulab.com",
    .code_field = "phone",
    .code_path = "/user-service/user/sendsmscode",
};

static const bambu_cloud_region_config_t global = {
    .name = "global",
    .api_base = "https://api.bambulab.com/v1",
    .api_host = "api.bambulab.com",
    .mqtt_host = "us.mqtt.bambulab.com",
    .code_field = "email",
    .code_path = "/user-service/user/sendemail/code",
};

const bambu_cloud_region_config_t *bambu_cloud_for_region(bambu_region_t region)
{
    switch (region) {
    case BAMBU_REGION_CHINA: return &china;
    case BAMBU_REGION_GLOBAL: return &global;
    default: return NULL;
    }
}

bambu_region_t bambu_region_parse(const char *name)
{
    if (!strcmp(name, china.name)) return BAMBU_REGION_CHINA;
    if (!strcmp(name, global.name)) return BAMBU_REGION_GLOBAL;
    return BAMBU_REGION_UNSET;
}

bambu_region_t bambu_region_effective(uint8_t stored_region, bool has_account,
                                      bambu_region_t first_setup_default)
{
    if (bambu_cloud_for_region(stored_region)) return stored_region;
    if (has_account) return BAMBU_REGION_CHINA;
    return first_setup_default;
}

static bool digits(const char *text, size_t length)
{
    return strspn(text, "0123456789") == length;
}

bool bambu_cloud_account_valid(bambu_region_t region, const char *account)
{
    size_t len = strlen(account);
    if (region == BAMBU_REGION_CHINA) return len >= 6 && len <= 15 && digits(account, len);
    if (region != BAMBU_REGION_GLOBAL || len >= BAMBU_ACCOUNT_CAP) return false;

    const char *at = strchr(account, '@');
    if (!at || at == account || strchr(at + 1, '@')) return false;
    const char *domain = at + 1;
    const char *dot = strchr(domain, '.');
    if (!dot || dot == domain || account[len - 1] == '.') return false;
    const char *local_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.!#$%&'*+-/=?^_{}|~";
    const char *domain_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-";
    return strspn(account, local_chars) == (size_t)(at - account) &&
           domain[strspn(domain, domain_chars)] == '\0';
}

bool bambu_cloud_token_valid(const char *token)
{
    size_t len = strlen(token);
    if (!len || len >= BAMBU_TOKEN_CAP) return false;
    for (const unsigned char *p = (const unsigned char *)token; *p; p++) {
        if (*p < 0x21 || *p > 0x7e) return false;
    }
    return true;
}

int bambu_cloud_send_code(bambu_cloud_http_fn request, bambu_region_t region,
                          const char *account, char *response, int capacity)
{
    if (!bambu_cloud_account_valid(region, account)) return -1;
    const bambu_cloud_region_config_t *cloud = bambu_cloud_for_region(region);
    char body[BAMBU_ACCOUNT_CAP + 48];
    snprintf(body, sizeof(body), "{\"%s\":\"%s\",\"type\":\"codeLogin\"}", cloud->code_field, account);
    return request(region, cloud->code_path, body, NULL, response, capacity);
}

int bambu_cloud_login(bambu_cloud_http_fn request, bambu_region_t region,
                      const char *account, const char *code, char *response, int capacity)
{
    if (!bambu_cloud_account_valid(region, account) || strlen(code) != 6 || !digits(code, 6)) return -1;
    char body[BAMBU_ACCOUNT_CAP + 48];
    snprintf(body, sizeof(body), "{\"account\":\"%s\",\"code\":\"%s\"}", account, code);
    return request(region, "/user-service/user/login", body, NULL, response, capacity);
}

int bambu_cloud_read_printers(bambu_cloud_http_fn request, bambu_region_t region,
                              const char *token, char *response, int capacity)
{
    if (!bambu_cloud_for_region(region) || !bambu_cloud_token_valid(token)) return -1;
    return request(region, BAMBU_CLOUD_BIND_PATH, NULL, token, response, capacity);
}

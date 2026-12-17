#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    BAMBU_REGION_UNSET = 0,
    BAMBU_REGION_CHINA = 1,
    BAMBU_REGION_GLOBAL = 2,
} bambu_region_t;

#define BAMBU_CLOUD_BIND_PATH "/iot-service/api/user/bind"
#define BAMBU_ACCOUNT_CAP 161
#define BAMBU_TOKEN_FORM_MAX 512
#define BAMBU_TOKEN_CAP (BAMBU_TOKEN_FORM_MAX + 1)

typedef struct {
    const char *name;
    const char *api_base;
    const char *api_host;
    const char *mqtt_host;
    const char *code_field;
    const char *code_path;
} bambu_cloud_region_config_t;

const bambu_cloud_region_config_t *bambu_cloud_for_region(bambu_region_t region);
bambu_region_t bambu_region_parse(const char *name);
bambu_region_t bambu_region_effective(uint8_t stored_region, bool has_account,
                                      bambu_region_t first_setup_default);
bool bambu_cloud_account_valid(bambu_region_t region, const char *account);
bool bambu_cloud_token_valid(const char *token);

typedef int (*bambu_cloud_http_fn)(bambu_region_t region, const char *path,
                                   const char *body, const char *token,
                                   char *response, int capacity);
int bambu_cloud_send_code(bambu_cloud_http_fn request, bambu_region_t region,
                          const char *account, char *response, int capacity);
int bambu_cloud_login(bambu_cloud_http_fn request, bambu_region_t region,
                      const char *account, const char *code, char *response, int capacity);
int bambu_cloud_read_printers(bambu_cloud_http_fn request, bambu_region_t region,
                              const char *token, char *response, int capacity);

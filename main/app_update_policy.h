#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define APP_UPDATE_VERSION_LEN 16
#define APP_UPDATE_MAX_RESPONSE 512
#define APP_UPDATE_INTERVAL_SEC INT64_C(86400)

uint32_t app_update_parse_version(const char *text);
void app_update_format_version(uint32_t version, char text[APP_UPDATE_VERSION_LEN]);
uint32_t app_update_manifest_version(const char *body, size_t size);
bool app_update_due(int64_t now, int64_t last_attempt);

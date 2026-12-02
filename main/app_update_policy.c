#include "app_update_policy.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>

uint32_t app_update_parse_version(const char *text)
{
    uint32_t version = 0;
    for (int i = 0; i < 3; i++) {
        unsigned part = 0;
        unsigned digits = 0;
        while (*text >= '0' && *text <= '9') {
            if (++digits > 3) return 0;
            part = part * 10 + (unsigned)(*text++ - '0');
        }
        if (!digits || (i == 2 ? *text != '\0' : *text++ != '.')) return 0;
        version = version * 1000 + part;
    }
    return version;
}

void app_update_format_version(uint32_t version, char text[APP_UPDATE_VERSION_LEN])
{
    snprintf(text, APP_UPDATE_VERSION_LEN, "%u.%u.%u", (unsigned)(version / 1000000),
             (unsigned)(version / 1000 % 1000), (unsigned)(version % 1000));
}

uint32_t app_update_manifest_version(const char *body, size_t size)
{
    if (!body || !size || size > APP_UPDATE_MAX_RESPONSE || memchr(body, '\0', size)) return 0;
    const char *end = NULL;
    cJSON *root = cJSON_ParseWithLengthOpts(body, size, &end, false);
    uint32_t version = 0;
    if (cJSON_IsObject(root)) {
        while (end < body + size && strchr(" \t\r\n", *end)) end++;
        const cJSON *schema = cJSON_GetObjectItemCaseSensitive(root, "schema");
        const cJSON *product = cJSON_GetObjectItemCaseSensitive(root, "product");
        const cJSON *release = cJSON_GetObjectItemCaseSensitive(root, "version");
        if (end == body + size && cJSON_IsNumber(schema) && schema->valuedouble == 1 &&
            cJSON_IsString(product) && !strcmp(product->valuestring, "printpet-core") &&
            cJSON_IsString(release)) {
            version = app_update_parse_version(release->valuestring);
        }
    }
    cJSON_Delete(root);
    // A Spirit release or a preview must never be suggested on Core.
    return version / 1000000 == 1 ? version : 0;
}

bool app_update_due(int64_t now, int64_t last_attempt)
{
    return now > 0 && (last_attempt <= 0 || now < last_attempt ||
                       now - last_attempt >= APP_UPDATE_INTERVAL_SEC);
}

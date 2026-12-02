#include "app_update_policy.h"
#include <assert.h>
#include <string.h>

int main(void)
{
    const char core[] = "{\"schema\":1,\"product\":\"printpet-core\",\"version\":\"1.6.10\"}\r\n";
    assert(app_update_manifest_version(core, strlen(core)) == 1006010);
    assert(app_update_manifest_version(core, strlen(core)) > app_update_parse_version("1.6.9"));
    char rendered[APP_UPDATE_VERSION_LEN];
    app_update_format_version(1006010, rendered);
    assert(!strcmp(rendered, "1.6.10"));
    const char wrong_channel[] = "{\"schema\":1,\"product\":\"printpet-spirit\",\"version\":\"2.0.3\"}";
    const char preview[] = "{\"schema\":1,\"product\":\"printpet-core\",\"version\":\"1.6.3-rc.1\"}";
    const char extra[] = "{\"schema\":1,\"product\":\"printpet-core\",\"version\":\"1.6.4\"} extra";
    assert(!app_update_manifest_version(wrong_channel, strlen(wrong_channel)));
    assert(!app_update_manifest_version(preview, strlen(preview)));
    assert(!app_update_manifest_version(extra, strlen(extra)));
    assert(!app_update_manifest_version(core, sizeof(core) - 4));
    assert(!app_update_due(0, 0));
    assert(app_update_due(1800000000, 0));
    assert(!app_update_due(1800086399, 1800000000));
    assert(app_update_due(1800086400, 1800000000));
    assert(app_update_due(1799999999, 1800000000));
    return 0;
}

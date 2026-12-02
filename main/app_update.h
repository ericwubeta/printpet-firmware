#pragma once

#include "app_update_policy.h"

#define APP_UPDATE_SITE "printpet.684159.xyz"
#define APP_UPDATE_FEED "https://" APP_UPDATE_SITE "/core-update.json"

typedef enum {
    APP_UPDATE_MANUAL_READY,
    APP_UPDATE_MANUAL_CHECKING,
    APP_UPDATE_MANUAL_OFFLINE,
    APP_UPDATE_MANUAL_CLOCK,
    APP_UPDATE_MANUAL_FAILED,
    APP_UPDATE_MANUAL_COMPLETE,
} app_update_manual_state_t;

typedef struct {
    app_update_manual_state_t state;
    uint32_t latest;
} app_update_manual_result_t;

void app_update_init(void);
void app_update_set_idle_window(bool idle_window);
void app_update_poll(void);
void app_update_request_manual(void);
app_update_manual_result_t app_update_manual_result(void);
bool app_update_available(char version[APP_UPDATE_VERSION_LEN]);
bool app_update_claim_notice(char version[APP_UPDATE_VERSION_LEN]);

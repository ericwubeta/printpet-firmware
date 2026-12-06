#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    APP_RESET_DIAG_BOOT_READY = 1,
    APP_RESET_DIAG_SCREEN_OFF,
    APP_RESET_DIAG_KEY_WAKE,
    APP_RESET_DIAG_SCREEN_ON,
    APP_RESET_DIAG_DEEP_SLEEP_PREP,
    APP_RESET_DIAG_DEEP_SLEEP,
    APP_RESET_DIAG_RESTART,
    APP_RESET_DIAG_SHUTDOWN_ERROR,
} app_reset_diag_stage_t;

// Call once on boot after the settings partition has been opened.
void app_reset_diag_init(void);

// Cached battery readings only. A negative reading preserves the last sample.
// The USB flag is the detected USB host connection, not a charge measurement.
void app_reset_diag_note(app_reset_diag_stage_t stage, bool usb_detected, int battery_mv, int battery_soc);

// ASCII report contains reset metadata only and may be photographed or logged.
void app_reset_diag_format(char *out, size_t capacity);

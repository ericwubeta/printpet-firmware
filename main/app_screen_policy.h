#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SCREEN_IDLE_TIMEOUT_US (30LL * 1000 * 1000)
#define SCREEN_POWEROFF_TIMEOUT_US (10LL * 60 * 1000 * 1000)

typedef struct {
    bool counting;
    int64_t eligible_since_us;
} screen_poweroff_state_t;
void screen_poweroff_reset(screen_poweroff_state_t *state);
bool screen_poweroff_poll(screen_poweroff_state_t *state, bool screen_off,
                         bool usb_connected, bool active_job, bool wake_pending, int64_t now_us);
